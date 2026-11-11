"""Build and verify portable USB/OTA artifacts; never opens a device or network."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile

import esptool
from esptool.bin_image import LoadFirmwareImage

SCHEMA = 1
FLASH_BYTES = 8 * 1024 * 1024
ESPTOOL_VERSION = "4.12.0"
CONTRACT_MARKER = b"DM_CONTRACT_V1\0"
PERSISTENT = {
    "nvs": "SDK system settings",
    "monitor_id": "stable logical identity",
    "monitor_cfg": "connection and update trust settings",
    "monitor_cal": "camera/panel/mount calibration",
}


class BundleError(ValueError):
    """Artifact is incomplete, unsupported, or internally inconsistent."""


def require(condition, message):
    if not condition:
        raise BundleError(message)


def read_json(path):
    require(path.stat().st_size <= 1024 * 1024, "JSON metadata exceeds 1 MiB")
    return json.loads(path.read_text(encoding="utf-8"))


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def contained(root, name):
    require(isinstance(name, str) and name and "\\" not in name,
            "Invalid artifact path")
    relative = Path(name)
    require(not relative.is_absolute() and ".." not in relative.parts,
            "Artifact path must stay inside its directory")
    path = (root / relative).resolve()
    require(path.is_relative_to(root.resolve()) and path.is_file(),
            "Missing or escaping artifact: " + name)
    require(path.stat().st_size <= FLASH_BYTES, "Artifact exceeds flash capacity")
    return path


def image_info(path, application=False):
    require(esptool.__version__ == ESPTOOL_VERSION,
            "Use esptool==" + ESPTOOL_VERSION)
    raw = path.read_bytes()
    require(24 <= len(raw) <= FLASH_BYTES and raw[0] == 0xE9 and 1 <= raw[1] <= 16,
            "Invalid ESP image header")
    cursor = 24
    for _ in range(raw[1]):
        require(cursor + 8 <= len(raw), "Truncated ESP segment header")
        size = struct.unpack_from("<I", raw, cursor + 4)[0]
        cursor += 8
        require(size <= len(raw) - cursor, "Truncated or oversized ESP segment")
        cursor += size
    image = LoadFirmwareImage("esp32s3", str(path))
    require(image.chip_id == 9, "Image is not for ESP32-S3")
    require(image.append_digest and image.stored_digest == image.calc_digest,
            "Image SHA-256 verification failed")
    require(image.checksum == image.calculate_checksum(), "Image checksum failed")
    if not application:
        return None
    desc = image.segments[0].data
    require(len(desc) >= 256 and struct.unpack_from("<I", desc)[0] == 0xABCD5432,
            "Missing SDK application descriptor")
    require(raw.count(CONTRACT_MARKER) == 1, "Missing or duplicate build contract")
    start = raw.index(CONTRACT_MARKER) + len(CONTRACT_MARKER)
    end = raw.find(b"\0", start, start + 1024)
    require(end > start, "Unbounded build contract")
    contract = json.loads(raw[start:end])
    version = desc[16:48].split(b"\0")[0].decode("ascii")
    require(contract["version"] == version, "Application/contract version mismatch")
    require(contract["rollback_bootloader"] is True, "Rollback capability required")
    require(type(contract["storage_abi"]) is int and contract["storage_abi"] > 0,
            "Invalid storage ABI")
    return {
        "project": desc[48:80].split(b"\0")[0].decode("ascii"),
        "version": version,
        "idf": desc[112:144].split(b"\0")[0].decode("ascii"),
        "elf_sha256": desc[144:176].hex(),
        "application_sha256": digest(raw),
        "contract": contract,
    }


def partitions_from_binary(raw, table_offset, monitor_layout=True):
    require(0 < len(raw) <= 0x1000 and len(raw) % 32 == 0,
            "Invalid partition-table size")
    partitions = []
    checksum_seen = False
    for index in range(0, len(raw), 32):
        entry = raw[index:index + 32]
        if entry == b"\xff" * 32:
            require(raw[index:] == b"\xff" * (len(raw) - index),
                    "Unexpected data after partition table")
            break
        magic = struct.unpack_from("<H", entry)[0]
        if magic == 0xEBEB:
            require(not checksum_seen and entry[16:] == hashlib.md5(raw[:index]).digest(),
                    "Partition-table MD5 mismatch")
            checksum_seen = True
            continue
        require(magic == 0x50AA and not checksum_seen, "Malformed partition table")
        _, kind, subtype, offset, size, label, flags = struct.unpack("<HBBII16sI", entry)
        label = label.split(b"\0")[0].decode("ascii")
        require(label and kind in (0, 1) and flags == 0,
                "Unsupported partition type, name, or flags")
        require(offset >= table_offset + 0x1000 and offset % 0x1000 == 0 and
                size > 0 and size % 0x1000 == 0 and offset + size <= FLASH_BYTES,
                "Unaligned or out-of-range partition")
        require(kind != 0 or offset % 0x10000 == 0, "Unaligned application partition")
        partitions.append(dict(label=label, type=kind, subtype=subtype,
                               offset=offset, size=size))
    require(checksum_seen, "Partition table has no verified MD5")
    require(len({p["label"] for p in partitions}) == len(partitions),
            "Duplicate partition name")
    ordered = sorted(partitions, key=lambda p: p["offset"])
    require(all(a["offset"] + a["size"] <= b["offset"]
                for a, b in zip(ordered, ordered[1:])), "Overlapping partitions")
    if not monitor_layout:
        return partitions
    by_name = {p["label"]: p for p in partitions}
    require(set(by_name) == set(PERSISTENT) | {"phy_init", "otadata", "ota_0", "ota_1"},
            "Unexpected partition layout")
    for name in PERSISTENT:
        require(by_name[name]["type"] == 1 and by_name[name]["subtype"] == 2 and
                by_name[name]["size"] >= 0x3000, "Invalid persistent NVS region")
    require(by_name["otadata"]["type"] == 1 and by_name["otadata"]["subtype"] == 0 and
            by_name["otadata"]["size"] == 0x2000, "Invalid OTA metadata partition")
    require(by_name["phy_init"]["type"] == 1 and by_name["phy_init"]["subtype"] == 1,
            "Invalid PHY partition")
    for name, subtype in (("ota_0", 16), ("ota_1", 17)):
        require(by_name[name]["type"] == 0 and by_name[name]["subtype"] == subtype,
                "Missing OTA application slot")
    require(by_name["ota_0"]["size"] == by_name["ota_1"]["size"], "Unequal OTA slots")
    return partitions


def image_record(path, file, role, offset=None):
    data = path.read_bytes()
    record = dict(role=role, file=file, size=len(data), sha256=digest(data))
    if offset is not None:
        record["offset"] = offset
    return record


def flash_arguments(manifest):
    settings = manifest["flash_settings"]
    args = ["--flash_mode", settings["flash_mode"], "--flash_size", "8MB",
            "--flash_freq", settings["flash_freq"]]
    for image in manifest["usb"]["images"]:
        args.extend([hex(image["offset"]), image["file"]])
    return " ".join(args) + "\n"


def validate_manifest(root, manifest):
    require(manifest["schema"] == SCHEMA and manifest["flash_bytes"] == FLASH_BYTES,
            "Unsupported bundle schema or flash capacity")
    require(manifest["tooling"] == {"python": "3.12", "esptool": ESPTOOL_VERSION,
                                    "pyserial": "3.5"}, "Unsupported tooling")
    require(manifest["flash_settings"] == {"flash_mode": "dio", "flash_size": "8MB",
                                           "flash_freq": "80m"}, "Unsupported flash settings")
    records = manifest["usb"]["images"]
    require(manifest["usb"]["purpose"] == "initial-install-only" and len(records) == 4,
            "Expected four separate initial-install images")
    require({r["role"] for r in records} == {"bootloader", "partition-table", "otadata", "app"},
            "Missing or duplicate image role")
    require(len({r["file"] for r in records}) == 4, "Duplicate image path")
    by_role = {r["role"]: r for r in records}
    for record in records + [manifest["ota"]["image"]]:
        data = contained(root, record["file"]).read_bytes()
        require(type(record["size"]) is int and record["size"] == len(data) and len(data) > 0 and
                record["sha256"] == digest(data), "Artifact size or SHA-256 mismatch")
    table = by_role["partition-table"]
    require(type(table["offset"]) is int and table["offset"] == 0x8000,
            "Unsupported partition-table address")
    partitions = partitions_from_binary(contained(root, table["file"]).read_bytes(), table["offset"])
    require(manifest["partitions"] == partitions, "Partition metadata/binary mismatch")
    by_name = {p["label"]: p for p in partitions}
    expected_regions = [dict(by_name[name], purpose=purpose) for name, purpose in PERSISTENT.items()]
    require(manifest["persistent_regions"] == expected_regions, "Persistent-region mismatch")
    ordered = sorted(records, key=lambda r: r["offset"])
    for record in ordered:
        offset, size = record["offset"], record["size"]
        require(type(offset) is int and offset >= 0 and offset % 0x1000 == 0 and
                offset + size <= FLASH_BYTES, "Invalid flash write range")
        # esptool erases complete sectors, including after a short image.
        erase_end = offset + ((size + 0xFFF) & ~0xFFF)
        for region in expected_regions + [by_name["phy_init"], by_name["ota_1"]]:
            require(erase_end <= region["offset"] or offset >= region["offset"] + region["size"],
                    "Image erase/write overlaps a protected region")
    require(all(a["offset"] + ((a["size"] + 0xFFF) & ~0xFFF) <= b["offset"]
                for a, b in zip(ordered, ordered[1:])), "Overlapping flash images")
    require(by_role["bootloader"]["offset"] == 0 and
            by_role["bootloader"]["size"] <= table["offset"], "Invalid bootloader range")
    for role, name in (("otadata", "otadata"), ("app", "ota_0")):
        require(by_role[role]["offset"] == by_name[name]["offset"] and
                by_role[role]["size"] <= by_name[name]["size"], "Image/partition mismatch")
    require(by_role["otadata"]["size"] == by_name["otadata"]["size"] and
            contained(root, by_role["otadata"]["file"]).read_bytes() == b"\xff" * 0x2000,
            "Initial OTA metadata must be erased")
    image_info(contained(root, by_role["bootloader"]["file"]))
    build = image_info(contained(root, by_role["app"]["file"]), application=True)
    require(build == manifest["build"] and build["project"] == "defender_monitor",
            "Application/build metadata mismatch")
    require(manifest["bootloader"] == {"rollback_enabled": True, "idf": build["idf"]},
            "Rollback-capable matching bootloader required")
    ota = manifest["ota"]
    require(ota["image"]["role"] == "app" and "offset" not in ota["image"] and
            ota["image"]["file"] == "ota/application.bin" and
            ota["image"]["sha256"] == build["application_sha256"] and
            ota["image"]["size"] <= by_name["ota_1"]["size"], "Invalid OTA application payload")
    require(ota["contract"] == build["contract"] and ota["build"] == build and
            ota["partition_table_sha256"] == table["sha256"], "OTA compatibility mismatch")
    require(contained(root, "usb/flash_args").read_text(encoding="utf-8") == flash_arguments(manifest),
            "Flash arguments disagree with manifest")
    require(read_json(contained(root, "ota/manifest.json")) == dict(schema=SCHEMA, **ota),
            "OTA manifest disagrees with bundle")
    return manifest


def verify_bundle(root):
    root = Path(root)
    return validate_manifest(root, read_json(contained(root, "manifest.json")))


def create_bundle(build_directory, output):
    build_directory, output = Path(build_directory).resolve(), Path(output).resolve()
    require(not output.exists(), "Output already exists; choose a new bundle directory")
    description = read_json(build_directory / "project_description.json")
    config = read_json(build_directory / "config/sdkconfig.json")
    boot_config = read_json(build_directory / "bootloader/config/sdkconfig.json")
    require(config["BOOTLOADER_APP_ROLLBACK_ENABLE"] is True and
            boot_config["BOOTLOADER_APP_ROLLBACK_ENABLE"] is True,
            "Build both application and bootloader with rollback enabled")
    require(description["target"] == "esp32s3" and config["ESPTOOLPY_FLASHSIZE"] == "8MB",
            "Wrong target or flash capacity")
    flasher = read_json(build_directory / "flasher_args.json")
    sources = {}
    for role in ("bootloader", "partition-table", "app"):
        item = flasher[role]
        sources[role] = (int(item["offset"], 0), item["file"])
    table_offset, table_file = sources["partition-table"]
    partitions = partitions_from_binary(contained(build_directory, table_file).read_bytes(), table_offset)
    by_name = {p["label"]: p for p in partitions}
    files = {int(offset, 0): name for offset, name in flasher["flash_files"].items()}
    require(by_name["otadata"]["offset"] in files, "SDK did not produce initial OTA metadata")
    sources["otadata"] = (by_name["otadata"]["offset"], files[by_name["otadata"]["offset"]])
    require(dict(sources.values()) == files, "Unexpected or inconsistent SDK flash images")
    build = image_info(contained(build_directory, sources["app"][1]), application=True)
    if build["contract"].get("boot_health") == 1:
        require(config.get("BOOTLOADER_WDT_DISABLE_IN_USER_CODE") is True and
                boot_config.get("BOOTLOADER_WDT_ENABLE") is True and
                config.get("BOOTLOADER_WDT_TIME_MS") == boot_config.get("BOOTLOADER_WDT_TIME_MS") == 60000,
                "Startup health requires the retained 60-second boot watchdog")
    require(description["project_name"] == build["project"] and
            description["project_version"] == build["version"], "Build output identity mismatch")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="bundle-", dir=output.parent) as temporary:
        root = Path(temporary)
        (root / "usb").mkdir()
        (root / "ota").mkdir()
        records = []
        for role, (offset, file) in sorted(sources.items(), key=lambda item: item[1][0]):
            source = contained(build_directory, file)
            destination = "usb/" + role + ".bin"
            shutil.copyfile(source, root / destination)
            records.append(image_record(source, destination, role, offset))
        app = contained(build_directory, sources["app"][1])
        shutil.copyfile(app, root / "ota/application.bin")
        table_record = next(r for r in records if r["role"] == "partition-table")
        ota = dict(image=image_record(app, "ota/application.bin", "app"),
                   build=build, contract=build["contract"], partition_table_sha256=table_record["sha256"])
        manifest = dict(schema=SCHEMA, flash_bytes=FLASH_BYTES, build=build,
                        tooling=dict(python="3.12", esptool=ESPTOOL_VERSION, pyserial="3.5"),
                        bootloader=dict(rollback_enabled=True, idf=build["idf"]),
                        flash_settings=flasher["flash_settings"], partitions=partitions,
                        persistent_regions=[dict(by_name[n], purpose=p) for n, p in PERSISTENT.items()],
                        usb=dict(purpose="initial-install-only", images=records), ota=ota)
        write_json(root / "manifest.json", manifest)
        write_json(root / "ota/manifest.json", dict(schema=SCHEMA, **ota))
        (root / "usb/flash_args").write_text(flash_arguments(manifest), encoding="utf-8")
        shutil.copyfile(__file__, root / "bundle_tool.py")
        shutil.copyfile(Path(__file__).with_name("monitor_usb.py"), root / "monitor_usb.py")
        shutil.copyfile(Path(__file__).with_name("monitor_network.py"), root / "monitor_network.py")
        shutil.copyfile(Path(__file__).with_name("install_firmware.py"), root / "install_firmware.py")
        shutil.copyfile(Path(__file__).with_name("setup_monitor.py"), root / "setup_monitor.py")
        shutil.copyfile(Path(__file__).with_name("calibrate_monitor.py"), root / "calibrate_monitor.py")
        shutil.copyfile(Path(__file__).with_name("calibration_editor.py"), root / "calibration_editor.py")
        (root / "editor").mkdir()
        for asset in ("index.html", "editor.js", "model.mjs", "editor.css"):
            shutil.copyfile(Path(__file__).with_name("editor") / asset, root / "editor" / asset)
        shutil.copyfile(Path(__file__).with_name("stage_firmware.py"), root / "stage_firmware.py")
        shutil.copyfile(Path(__file__).with_name("update_firmware.py"), root / "update_firmware.py")
        shutil.copyfile(Path(__file__).with_name("requirements.txt"), root / "requirements.txt")
        (root / "README.txt").write_text(
            "USB AND OTA FIRMWARE BUNDLE. Confirm the actual board/profile and port.\n"
            "Raw USB images are for initial installation; the installer also plans compatible updates.\n"
            "Use Python 3.12 in a virtual environment; pip install -r requirements.txt\n"
            "From this directory: python bundle_tool.py verify --bundle .\n"
            "After confirming the actual board/profile, replace PORT below:\n"
            "python install_firmware.py --bundle . --port PORT --profile "
            + build["contract"]["hardware_profile"] + " --mode initial plan\n"
            "Use the same arguments with install instead of plan to write and confirm startup.\n"
            "For compatible application-only updates select --mode compatible-update.\n"
            "Planning probes/restarts the target but does not change flash.\n"
            "The raw SDK usb/flash_args remains available for advanced service.\n"
            "Chip detection alone does not prove complete board identity.\n"
            "Offline Wi-Fi/access setup: python setup_monitor.py --help\n"
            "Paired Wi-Fi calibration: python calibrate_monitor.py --help\n"
            "Local browser calibration: python calibration_editor.py --help\n"
            "Authenticated OTA staging: python stage_firmware.py --help\n"
            "OTA activation and read-only recovery checks: python update_firmware.py --help\n"
            "Keep settings and owner trust files in an explicit private local directory.\n"
            "OTA contains only the application; staging does not activate or restart it.\n"
            "Checksums establish integrity, not publisher trust. Use a trusted artifact source.\n",
            encoding="utf-8")
        verify_bundle(root)
        # Move only this newly created, validated directory; never replace existing output.
        root.rename(output)
    return manifest


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    create = commands.add_parser("create")
    create.add_argument("--build", type=Path, required=True)
    create.add_argument("--output", type=Path, required=True)
    verify = commands.add_parser("verify")
    verify.add_argument("--bundle", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        manifest = (create_bundle(args.build, args.output) if args.command == "create"
                    else verify_bundle(args.bundle))
        print(json.dumps(dict(version=manifest["build"]["version"],
                              elf_sha256=manifest["build"]["elf_sha256"], verified=True)))
        return 0
    except (OSError, ValueError, KeyError, IndexError, TypeError, struct.error,
            esptool.FatalError) as error:
        print("Bundle rejected: " + str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
