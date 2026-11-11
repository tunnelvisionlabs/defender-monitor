"""Plan, install, verify, and confirm a bundle on an explicitly selected USB target."""

import argparse
import contextlib
from dataclasses import dataclass
import hashlib
import io
import json
from pathlib import Path
import sys
import time
from types import SimpleNamespace

import esptool
from esptool import cmds
from serial.tools.list_ports import comports

try:
    import firmware_bundle as bundle
except ModuleNotFoundError:
    import bundle_tool as bundle
import monitor_usb as usb


class InstallError(ValueError):
    pass


@dataclass(frozen=True)
class Write:
    role: str
    offset: int
    data: bytes

    @property
    def erase_end(self):
        return self.offset + ((len(self.data) + 0xFFF) & ~0xFFF)


class DiscardOutput(io.TextIOBase):
    def write(self, text):
        return len(text)


class EspBackend:
    """Pinned esptool connection boundary, held across probe/write/verification.

    No port scanning, security overrides, full erase, or write reconnect/retry.
    The vendor stub is loaded into RAM only after chip/security/capacity checks.
    All flash writes are supplied immutable, validated image bytes.
    """

    def __init__(self, port):
        self.port = port
        self.loader = None

    def __enter__(self):
        if esptool.__version__ != bundle.ESPTOOL_VERSION:
            raise InstallError("Use esptool==" + bundle.ESPTOOL_VERSION)
        try:
            with contextlib.redirect_stdout(DiscardOutput()):
                self.loader = esptool.get_default_connected_device(
                    [self.port], self.port, 2, 115200, chip="esp32s3")
                self.loader.flash_spi_attach(0)
                capacity = cmds.flash_size_bytes(cmds.detect_flash_size(self.loader))
                secure = (self.loader.secure_download_mode or
                          self.loader.get_secure_boot_enabled() or
                          self.loader.get_flash_encryption_enabled())
                if self.loader.CHIP_NAME != "ESP32-S3" or capacity != bundle.FLASH_BYTES:
                    raise InstallError("Target is not the supported ESP32-S3 / 8 MiB flash profile")
                if secure:
                    raise InstallError("Secure Boot/encrypted-download targets require a separate workflow")
                self.facts = dict(chip="esp32s3", flash_bytes=capacity,
                                  revision=self.loader.get_chip_revision())
                self.loader = self.loader.run_stub()
                self.loader.WRITE_FLASH_ATTEMPTS = 1
            return self
        except BaseException:
            self.close()
            raise

    def read(self, offset, length):
        with contextlib.redirect_stdout(DiscardOutput()):
            result = self.loader.read_flash(offset, length)
        if len(result) != length:
            raise InstallError("Incomplete target flash read")
        return result

    def write(self, images):
        streams = []
        try:
            for item in images:
                stream = io.BytesIO(item.data)
                stream.name = item.role + ".bin"
                streams.append((item.offset, stream))
            args = SimpleNamespace(addr_filename=streams, chip="esp32s3",
                                   flash_mode="keep", flash_freq="keep", flash_size="keep",
                                   erase_all=False, force=False, compress=True, no_compress=False,
                                   no_stub=False, encrypt=False, encrypt_files=None,
                                   ignore_flash_encryption_efuse_setting=False)
            with contextlib.redirect_stdout(DiscardOutput()):
                cmds.write_flash(self.loader, args)
        finally:
            for _, stream in streams:
                stream.close()

    def verify(self, images):
        for item in images:
            actual = self.read(item.offset, len(item.data))
            if hashlib.sha256(actual).digest() != hashlib.sha256(item.data).digest():
                raise InstallError("Flash verification failed for " + item.role)

    def restart(self):
        with contextlib.redirect_stdout(DiscardOutput()):
            self.loader.hard_reset()

    def close(self):
        if self.loader is not None:
            self.loader._port.close()

    def __exit__(self, *_):
        self.close()


def validate_port(port, enumerate_ports):
    matches = [p for p in enumerate_ports() if p.device.casefold() == port.casefold()]
    if len(matches) != 1:
        raise InstallError("Selected port is unavailable or ambiguous; select the actual XIAO explicitly")
    if (matches[0].vid, matches[0].pid) != (0x303A, 0x1001):
        raise InstallError("Selected port is not the supported native USB Serial/JTAG interface")


def overlaps(image, region):
    return image.offset < region["offset"] + region["size"] and image.erase_end > region["offset"]


def snapshot_images(root, manifest):
    images = {}
    for record in manifest["usb"]["images"]:
        raw = bundle.contained(root, record["file"]).read_bytes()
        if len(raw) != record["size"] or bundle.digest(raw) != record["sha256"]:
            raise InstallError("Bundle changed during validation")
        images[record["role"]] = Write(record["role"], record["offset"], raw)
    return images


def make_plan(manifest, images, facts, installed_table, bootloader, otadata, before, mode):
    """Pure flash plan: no writes, resets, file/device I/O, or saved-data migration."""
    if facts.get("chip") != "esp32s3" or facts.get("flash_bytes") != bundle.FLASH_BYTES:
        raise InstallError("Observable chip/flash facts do not match the bundle")
    revision = facts.get("revision")
    if type(revision) is not int or revision < 0:
        raise InstallError("Target chip revision is unavailable")
    for role in ("app", "bootloader"):
        image = esptool.bin_image.LoadFirmwareImage("esp32s3", io.BytesIO(images[role].data))
        # Match the pinned esptool revision rules before constructing any write.
        full = image.max_rev_full != 0 and not (image.max_rev_full == 65535 and
                                                image.min_rev_full == 0 and image.min_rev != 0)
        if ((full and not image.min_rev_full <= revision <= image.max_rev_full) or
                (not full and revision // 100 < image.min_rev)):
            raise InstallError("Target revision is incompatible with " + role)
    if before is not None:
        for key in ("hardware_profile", "layout_id", "storage_abi", "rollback_bootloader"):
            if before["contract"].get(key) != manifest["build"]["contract"][key]:
                raise InstallError("Incompatible installed layout/storage/profile; no migration or erase performed")
    table = images["partition-table"]
    previous = []
    if installed_table != b"\xff" * len(installed_table):
        previous = bundle.partitions_from_binary(installed_table, table.offset, monitor_layout=False)
    protected = list(manifest["persistent_regions"])
    protected.extend(p for p in manifest["partitions"] if p["label"] == "phy_init")
    protected.extend(p for p in previous if p["type"] == 1 and p["subtype"] != 0)
    if mode == "initial":
        plan = sorted(images.values(), key=lambda item: item.offset)
    elif mode == "compatible-update":
        if before is None:
            raise InstallError("Compatible update needs running application inspection; use documented USB rescue if unavailable")
        if installed_table != table.data:
            raise InstallError("Installed partition table differs from the bundle")
        if bootloader != images["bootloader"].data:
            raise InstallError("Installed bootloader is not the bundle's known rollback-capable image; service installation is required")
        selection = before.get("boot_selection", {})
        running = before["running_partition"]
        if (selection.get("stable") is not True or selection.get("offset") != running["offset"] or
                selection.get("otadata_sha256") != bundle.digest(otadata)):
            raise InstallError("Boot selection changed or is unconfirmed; no flash write started")
        state = selection.get("ota_state")
        erased = otadata == b"\xff" * len(otadata)
        if state not in ("valid", "undefined") and not (state == "unavailable" and erased):
            raise InstallError("Running OTA image is not confirmed; resolve boot health before USB update")
        slots = [p for p in manifest["partitions"] if p["type"] == 0]
        matches = [p for p in slots if p["label"] == running["label"] and
                   p["offset"] == running["offset"] and p["size"] == running["size"]]
        if len(matches) != 1 or (erased and matches[0]["label"] != "ota_0"):
            raise InstallError("Running application slot is inconsistent with the installed layout")
        plan = [Write("app", running["offset"], images["app"].data)]
        protected.extend(p for p in manifest["partitions"] if p["label"] != running["label"])
        protected.extend([dict(offset=0, size=table.offset), dict(offset=table.offset, size=0x1000)])
    else:
        raise InstallError("Select initial or compatible-update explicitly")
    for image in plan:
        if image.offset < 0 or image.offset % 0x1000 or image.erase_end > bundle.FLASH_BYTES:
            raise InstallError("Unaligned or out-of-flash write plan")
        if any(overlaps(image, region) for region in protected):
            raise InstallError("Write/sector erase would overlap protected saved data or boot regions")
    if any(a.erase_end > b.offset for a, b in zip(plan, plan[1:])):
        raise InstallError("Overlapping write plan")
    return plan


class Installer:
    """Production orchestration with fakes only at USB, flash, and clock boundaries."""

    def __init__(self, backend_factory=EspBackend, enumerate_ports=comports,
                 serial_factory=usb.open_port, clock=time.monotonic, sleep=time.sleep,
                 progress=None):
        self.backend_factory, self.enumerate_ports = backend_factory, enumerate_ports
        self.serial_factory, self.clock, self.sleep = serial_factory, clock, sleep
        self.stage = "not_started"
        self.write_started = False
        self.progress = progress

    def report(self, stage):
        """Emit a stage before its work; transfer entry does not prove bytes were written."""
        self.stage = stage
        if self.progress is not None:
            self.progress(dict(stage=stage, write_started=self.write_started))

    def inspect(self, port, profile, expected=None, timeout=3):
        with self.serial_factory(port) as connection:
            return usb.Client(connection, profile, expected, self.clock, timeout_s=timeout).inspect()

    def confirm(self, port, profile, expected, previous_boot, timeout=20):
        deadline = self.clock() + timeout
        baseline = None
        last_error = "application inspection unavailable"
        while self.clock() < deadline:
            try:
                remaining = deadline - self.clock()
                if remaining <= 0:
                    break
                info = self.inspect(port, profile, expected, min(3, remaining))
                if previous_boot is not None and info["boot_id"] == previous_boot:
                    raise InstallError("Expected a restarted application session")
                if not info["capture"]["ready"] or not info["preview"]["ready"]:
                    raise InstallError("Expected local camera/display startup readiness")
                if (baseline is not None and info["boot_id"] == baseline["boot_id"] and
                        info["capture"]["frames"] > baseline["capture"]["frames"] and
                        info["preview"]["rendered"] > baseline["preview"]["rendered"]):
                    return info
                baseline = info
                last_error = "camera/display progress has not advanced across inspections"
            except (OSError, ValueError, KeyError, TypeError) as error:
                last_error = str(error)
            self.sleep(0.2)
        raise InstallError("Application startup unconfirmed: " + last_error)

    def run(self, root, port, profile, mode, command="install"):
        self.stage, self.write_started = "validating_bundle", False
        root = Path(root)
        manifest = bundle.verify_bundle(root)
        if profile != usb.PROFILE or manifest["build"]["contract"]["hardware_profile"] != profile:
            raise InstallError("Selected hardware profile does not match the bundle")
        images = snapshot_images(root, manifest)
        self.stage = "selecting_target"
        validate_port(port, self.enumerate_ports)
        self.stage = "inspecting_application"
        try:
            before = self.inspect(port, profile, timeout=2)
        except usb.PeerMismatch:
            raise
        except (OSError, ValueError):
            if mode == "compatible-update":
                raise InstallError("Compatible update requires application inspection; no flash write started")
            before = None
        self.stage = "probing_target"
        with self.backend_factory(port) as target:
            table = images["partition-table"]
            installed_table = target.read(table.offset, len(table.data))
            bootloader = target.read(0, len(images["bootloader"].data))
            data_region = next(p for p in manifest["partitions"] if p["label"] == "otadata")
            otadata = target.read(data_region["offset"], data_region["size"])
            plan = make_plan(manifest, images, target.facts, installed_table, bootloader, otadata, before, mode)
            result = dict(mode=mode, profile=profile, selected_port=port,
                          selected_board_identity="owner_selected; chip/flash facts checked",
                          intended_elf_sha256=manifest["build"]["elf_sha256"],
                          writes=[dict(role=p.role, offset=p.offset, bytes=len(p.data),
                                       erase_end=p.erase_end) for p in plan])
            if command == "plan":
                target.restart()
                self.stage = "planned"
                return dict(result, outcome="planned; flash unchanged; restart requested")
            if command != "install":
                raise InstallError("Unsupported installer operation")
            self.write_started = True
            self.report("transferring")
            target.write(plan)
            self.report("verifying_flash")
            target.verify(plan)
            self.stage = "restarting"
            target.restart()
        self.stage = "confirming_application"
        info = self.confirm(port, profile, manifest["build"]["elf_sha256"],
                            None if before is None else before["boot_id"])
        self.stage = "confirmed"
        return dict(result, outcome="confirmed", flash_verified=True, application_restarted=True,
                    local_readiness="camera_and_preview_progress",
                    configuration_state=(info.get("network", {}).get("state", "unknown")
                                         if isinstance(info.get("network"), dict)
                                         else info.get("network", "unknown")))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bundle", type=Path, required=True)
    parser.add_argument("--port", required=True)
    parser.add_argument("--profile", choices=[usb.PROFILE], required=True)
    parser.add_argument("--mode", choices=["initial", "compatible-update"], required=True)
    parser.add_argument("--progress", action="store_true", help="Print transfer stage events to stderr")
    parser.add_argument("command", choices=["plan", "install"])
    args = parser.parse_args(argv)
    installer = Installer(progress=(lambda event: print(json.dumps(event), file=sys.stderr, flush=True))
                          if args.progress else None)
    try:
        print(json.dumps(installer.run(args.bundle, args.port, args.profile, args.mode, args.command), indent=2))
        return 0
    except (OSError, ValueError, KeyError, TypeError, esptool.FatalError) as error:
        print(json.dumps(dict(outcome="failed", stage=installer.stage, write_started=installer.write_started,
                              reason=str(error), recovery="Inspect the selected port and retry a validated bundle; "
                              "an interrupted write/startup failure may require the documented USB/ROM rescue.")),
              file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
