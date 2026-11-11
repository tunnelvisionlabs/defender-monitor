"""Derive fictional OTA metadata from real pinned-SDK images, never a device."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import firmware_bundle as bundle
from esptool.bin_image import LoadFirmwareImage

build, output = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary) / "bundle"
    manifest = bundle.create_bundle(build, root)
    image = manifest["ota"]["image"]
    bootloader = next(r for r in manifest["usb"]["images"] if r["role"] == "bootloader")
    candidate = dict(contract=manifest["build"]["contract"], elf_sha256=manifest["build"]["elf_sha256"],
                     sha256=image["sha256"], size=image["size"], idf=manifest["build"]["idf"],
                     partition_table_sha256=manifest["ota"]["partition_table_sha256"],
                     bootloader_sha256=bootloader["sha256"], bootloader_size=bootloader["size"])
    request = dict(logical_id="11" * 16, boot_id="22" * 16, expected_generation=0, request_id="33" * 16,
                   url="https://127.0.0.1:8443/application.bin", source_certificate="fictional CA boundary",
                   source_token="44" * 32, utc_s=1794355200, candidate=candidate)
    source = build / "defender_monitor.bin"
    fault = output.with_name("ota-incompatible-contract.bin")
    parsed = LoadFirmwareImage("esp32s3", str(source))
    altered = 0
    for segment in parsed.segments:
        # The serializer also accepts parsed images, whose segments have no ELF names.
        segment.name = "fixture"
        if b'"storage_abi":1' in segment.data:
            segment.data = segment.data.replace(b'"storage_abi":1', b'"storage_abi":2', 1)
            altered += 1
    if altered != 1:
        raise ValueError("Expected one release contract to alter")
    parsed.save(str(fault))
    # Real esptool parsing verifies the rebuilt image checksum and internal hash.
    fault_info = bundle.image_info(fault, application=True)
    if fault_info["contract"]["storage_abi"] != 2:
        raise ValueError("Fault did not retain the incompatible contract")
    values = dict(OTA_TEST_REQUEST=json.dumps(request, separators=(",", ":")),
                  OTA_TEST_CONTRACT=json.dumps(candidate["contract"], separators=(",", ":")),
                  OTA_TEST_IMAGE=source.as_posix(), OTA_TEST_BAD_CONTRACT=fault.as_posix(),
                  OTA_TEST_BAD_SHA=hashlib.sha256(fault.read_bytes()).hexdigest(),
                  OTA_TEST_TABLE_SHA=candidate["partition_table_sha256"],
                  OTA_TEST_BOOTLOADER_SHA=bootloader["sha256"])
    output.write_text("\n".join("#define " + name + " " + json.dumps(value) for name, value in values.items()) + "\n",
                      encoding="utf-8")
