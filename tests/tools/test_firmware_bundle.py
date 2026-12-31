"""Artifact tests consume a real pinned-SDK build, never a fake firmware image."""

import contextlib
import copy
import io
import json
import os
from pathlib import Path
import runpy
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import firmware_bundle as bundle


class FirmwareBundleTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = Path(os.environ.get("MONITOR_TEST_BUILD", "firmware/build")).resolve()
        cls.temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.original = Path(cls.temporary.name) / "original"
        cls.manifest = bundle.create_bundle(cls.build, cls.original)

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name) / "bundle"
        shutil.copytree(self.original, self.root)
        self.manifest = copy.deepcopy(type(self).manifest)

    def save(self):
        bundle.write_json(self.root / "manifest.json", self.manifest)

    def rejects(self):
        self.save()
        with self.assertRaises(bundle.BundleError):
            bundle.verify_bundle(self.root)

    def record(self, role):
        return next(r for r in self.manifest["usb"]["images"] if r["role"] == role)

    def test_real_build_produces_complete_verified_usb_and_ota_artifacts(self):
        actual = bundle.verify_bundle(self.root)
        self.assertEqual(actual["build"], type(self).manifest["build"])
        self.assertEqual({r["role"] for r in actual["usb"]["images"]},
                         {"bootloader", "partition-table", "otadata", "app"})
        app = self.record("app")
        self.assertEqual((self.root / app["file"]).read_bytes(),
                         (self.root / "ota/application.bin").read_bytes())
        self.assertNotIn("offset", actual["ota"]["image"])
        self.assertEqual(actual["build"]["contract"]["version"], actual["build"]["version"])
        self.assertTrue(actual["bootloader"]["rollback_enabled"])

    def test_flash_ranges_are_taken_from_sdk_outputs(self):
        sdk = json.loads((self.build / "flasher_args.json").read_text())
        expected = {int(offset, 0): (self.build / file).read_bytes()
                    for offset, file in sdk["flash_files"].items()}
        actual = {r["offset"]: (self.root / r["file"]).read_bytes()
                  for r in self.manifest["usb"]["images"]}
        self.assertEqual(expected, actual)

    def test_bundled_calibration_keeps_private_files_beside_bundle(self):
        tool = runpy.run_path(str(self.root / "calibrate_monitor.py"))
        destination = self.root / "local" / "calibration.json"
        args = tool["parser"]().parse_args(["--port", "COM42", "--profile",
            self.manifest["build"]["contract"]["hardware_profile"],
            "template", "--output", str(destination)])
        tool["save_json"](args.output, {"geometry": "fictional-carrier"}, args.private_root)
        self.assertEqual(json.loads(destination.read_text()), {"geometry": "fictional-carrier"})

    def test_measured_application_fits_both_slots_and_data_is_separate(self):
        slots = [p for p in self.manifest["partitions"] if p["type"] == 0]
        self.assertEqual(len(slots), 2)
        for slot in slots:
            self.assertGreaterEqual(slot["size"], self.record("app")["size"])
        self.assertEqual({p["label"] for p in self.manifest["persistent_regions"]},
                         {"nvs", "monitor_id", "monitor_cfg", "monitor_cal"})

    def test_missing_image_is_rejected(self):
        (self.root / self.record("bootloader")["file"]).unlink()
        self.rejects()

    def test_changed_image_bytes_are_rejected(self):
        path = self.root / self.record("app")["file"]
        raw = bytearray(path.read_bytes())
        raw[100] ^= 1
        path.write_bytes(raw)
        self.rejects()

    def test_rehashed_corrupt_esp_image_is_rejected(self):
        record = self.record("bootloader")
        path = self.root / record["file"]
        raw = bytearray(path.read_bytes())
        raw[100] ^= 1
        path.write_bytes(raw)
        record["sha256"] = bundle.digest(raw)
        self.rejects()

    def test_rehashed_image_with_unbounded_segment_is_rejected(self):
        record = self.record("bootloader")
        path = self.root / record["file"]
        raw = bytearray(path.read_bytes())
        raw[28:32] = b"\xff" * 4
        path.write_bytes(raw)
        record["sha256"] = bundle.digest(raw)
        self.rejects()

    def test_overlapping_images_are_rejected(self):
        self.record("app")["offset"] = self.record("partition-table")["offset"]
        self.rejects()

    def test_out_of_flash_range_is_rejected(self):
        self.record("app")["offset"] = bundle.FLASH_BYTES
        self.rejects()

    def test_write_into_persistent_region_is_rejected(self):
        self.record("app")["offset"] = self.manifest["persistent_regions"][0]["offset"]
        self.rejects()

    def test_inconsistent_running_build_identity_is_rejected(self):
        self.manifest["build"]["elf_sha256"] = "0" * 64
        self.rejects()

    def test_partition_metadata_cannot_override_binary_layout(self):
        self.manifest["partitions"][-1]["offset"] += 0x10000
        self.rejects()

    def test_declared_data_protection_cannot_be_removed(self):
        self.manifest["persistent_regions"].pop()
        self.rejects()

    def test_ota_manifest_cannot_disagree_with_bundle(self):
        manifest = self.root / "ota/manifest.json"
        data = json.loads(manifest.read_text())
        data["contract"]["storage_abi"] += 1
        bundle.write_json(manifest, data)
        with self.assertRaises(bundle.BundleError):
            bundle.verify_bundle(self.root)

    def test_flash_arguments_cannot_disagree_with_checked_addresses(self):
        (self.root / "usb/flash_args").write_text("--erase-all\n")
        with self.assertRaises(bundle.BundleError):
            bundle.verify_bundle(self.root)

    def test_escaping_image_path_is_rejected(self):
        self.record("app")["file"] = "../outside.bin"
        self.rejects()

    def test_missing_rollback_capability_is_rejected(self):
        self.manifest["bootloader"]["rollback_enabled"] = False
        self.rejects()

    def test_existing_output_is_preserved(self):
        before = (self.root / "manifest.json").read_bytes()
        with self.assertRaises(bundle.BundleError):
            bundle.create_bundle(self.build, self.root)
        self.assertEqual(before, (self.root / "manifest.json").read_bytes())

    def test_command_reports_rejection_without_opening_a_device(self):
        self.record("app")["size"] += 1
        self.save()
        with contextlib.redirect_stderr(io.StringIO()) as error:
            result = bundle.main(["verify", "--bundle", str(self.root)])
        self.assertEqual(result, 1)
        self.assertIn("Bundle rejected", error.getvalue())


if __name__ == "__main__":
    unittest.main()
