"""Prepare offline USB recovery artifacts; never connects to a device."""

import argparse
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile

import esptool
from esptool.bin_image import LoadFirmwareImage

import firmware_bundle as bundle


FIXTURE_PROJECT = "defender_recovery_fixture"
FIXTURE_VERSION = "console-unavailable-v1"


def fixture_info(path, expected_idf, slots):
    """Validate a separate SDK-built fault app, without accepting a release contract."""
    bundle.image_info(path)
    raw = path.read_bytes()
    image = LoadFirmwareImage("esp32s3", str(path))
    desc = image.segments[0].data
    bundle.require(len(desc) >= 256 and struct.unpack_from("<I", desc)[0] == 0xABCD5432,
                   "Missing fixture application descriptor")
    def field(start, end):
        return desc[start:end].split(b"\0")[0].decode("ascii")
    bundle.require(field(48, 80) == FIXTURE_PROJECT and field(16, 48) == FIXTURE_VERSION,
                   "Not the dedicated console-unavailable fixture")
    bundle.require(field(112, 144) == expected_idf, "Fixture/recovery SDK mismatch")
    bundle.require(bundle.CONTRACT_MARKER not in raw, "Fault fixture must not claim a release contract")
    bundle.require(all(len(raw) <= slot["size"] for slot in slots), "Fixture exceeds an application slot")
    return dict(project=FIXTURE_PROJECT, version=FIXTURE_VERSION, idf=expected_idf,
                elf_sha256=desc[144:176].hex(), size=len(raw), sha256=bundle.digest(raw))


def prepare(build, fixture_build, output):
    """Create a new kit atomically from real build outputs, with no private inputs."""
    output = Path(output).resolve()
    bundle.require(not output.exists(), "Recovery output already exists")
    fixture_build = Path(fixture_build).resolve()
    description = bundle.read_json(fixture_build / "project_description.json")
    bundle.require(description["project_name"] == FIXTURE_PROJECT and
                   description["project_version"] == FIXTURE_VERSION,
                   "Build is not the dedicated recovery fixture")
    source = bundle.contained(fixture_build, description["app_bin"])
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="recovery-", dir=output.parent) as temporary:
        root = Path(temporary)
        healthy = bundle.create_bundle(Path(build).resolve(), root / "healthy")
        slots = [p for p in healthy["partitions"] if p["type"] == 0]
        fault = fixture_info(source, healthy["build"]["idf"], slots)
        (root / "faults").mkdir()
        fault["file"] = "faults/console-unavailable.bin"
        shutil.copyfile(source, root / fault["file"])
        # Only the app is retained; the fixture's default table/bootloader must never be flashed.
        manifest = dict(schema=1, purpose="USB recovery bench tests; not a release bundle",
                        healthy_build=healthy["build"], fault=fault,
                        application_slots=slots, protected_regions=healthy["persistent_regions"],
                        tooling=healthy["tooling"])
        bundle.write_json(root / "manifest.json", manifest)
        cases = ("access_and_baseline", "compatible_update", "console_unavailable_recovery",
                 "interrupted_update_recovery", "cold_start_and_existing_trust")
        bundle.write_json(root / "evidence-template.json", dict(
            schema=1, healthy_build=healthy["build"], fault=fault,
            hardware=None, tools=None, selected_ports=None, baseline=None,
            cases={name: dict(status="not_run", observations=None, evidence_files=[])
                   for name in cases}))
        shutil.copyfile(Path(__file__).resolve().parents[1] / "docs/firmware-recovery.md",
                        root / "PROCEDURE.md")
        verify(root)
        root.rename(output)
    return manifest


def verify(root):
    """Recheck the healthy bundle and distinct fault app before a later bench trial."""
    root = Path(root).resolve()
    manifest = bundle.read_json(root / "manifest.json")
    bundle.require(manifest["schema"] == 1, "Unsupported recovery kit schema")
    healthy = bundle.verify_bundle(root / "healthy")
    bundle.require(manifest["healthy_build"] == healthy["build"] and
                   manifest["protected_regions"] == healthy["persistent_regions"] and
                   manifest["application_slots"] == [p for p in healthy["partitions"] if p["type"] == 0] and
                   manifest["tooling"] == healthy["tooling"], "Recovery metadata mismatch")
    fault = manifest["fault"]
    actual = fixture_info(bundle.contained(root, fault["file"]), healthy["build"]["idf"],
                          manifest["application_slots"])
    bundle.require(fault == dict(actual, file="faults/console-unavailable.bin"),
                   "Fault image metadata mismatch")
    return manifest


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    create = commands.add_parser("create")
    create.add_argument("--build", type=Path, required=True)
    create.add_argument("--fixture-build", type=Path, required=True)
    create.add_argument("--output", type=Path, required=True)
    check = commands.add_parser("verify")
    check.add_argument("--kit", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        manifest = (prepare(args.build, args.fixture_build, args.output)
                    if args.command == "create" else verify(args.kit))
        print(json.dumps(dict(verified=True, physical_acceptance="not_run",
                              healthy_elf_sha256=manifest["healthy_build"]["elf_sha256"],
                              fault_sha256=manifest["fault"]["sha256"])))
        return 0
    except (OSError, ValueError, KeyError, IndexError, TypeError, struct.error, esptool.FatalError) as error:
        print("Recovery kit rejected: " + str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
