"""Offline recovery artifacts use actual healthy and isolated fault SDK builds."""

import copy
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import firmware_bundle as bundle
import prepare_recovery as recovery


class RecoveryKitTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.build = Path(os.environ.get("MONITOR_TEST_BUILD", "firmware/build")).resolve()
        cls.fixture = Path(os.environ.get("MONITOR_TEST_RECOVERY_BUILD",
                                         "tests/firmware/recovery_fixture/build")).resolve()
        cls.original = Path(cls.temporary.name) / "kit"
        cls.manifest = recovery.prepare(cls.build, cls.fixture, cls.original)

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name) / "kit"
        shutil.copytree(self.original, self.root)
        self.manifest = copy.deepcopy(type(self).manifest)

    def test_kit_separates_verified_release_and_slot_sized_fault_application(self):
        actual = recovery.verify(self.root)
        healthy = bundle.verify_bundle(self.root / "healthy")
        self.assertEqual(actual["healthy_build"], healthy["build"])
        self.assertEqual(actual["protected_regions"], healthy["persistent_regions"])
        self.assertNotEqual(actual["fault"]["elf_sha256"], healthy["build"]["elf_sha256"])
        for slot in actual["application_slots"]:
            self.assertLessEqual(actual["fault"]["size"], slot["size"])
        self.assertEqual([p.name for p in (self.root / "faults").iterdir()],
                         ["console-unavailable.bin"])

    def test_fault_cannot_be_accepted_as_a_monitor_release(self):
        with self.assertRaisesRegex(bundle.BundleError, "build contract"):
            bundle.image_info(self.root / self.manifest["fault"]["file"], application=True)

    def test_production_app_cannot_be_used_as_the_console_failure_fixture(self):
        healthy = bundle.verify_bundle(self.root / "healthy")
        with self.assertRaisesRegex(bundle.BundleError, "dedicated"):
            recovery.fixture_info(self.root / "healthy/ota/application.bin",
                                  healthy["build"]["idf"], self.manifest["application_slots"])

    def test_corrupted_fault_is_rejected_before_a_bench_trial(self):
        path = self.root / self.manifest["fault"]["file"]
        raw = bytearray(path.read_bytes())
        raw[300] ^= 1
        path.write_bytes(raw)
        with self.assertRaises((bundle.BundleError, ValueError)):
            recovery.verify(self.root)

    def test_modified_restore_image_is_rejected_even_when_fault_is_intact(self):
        path = self.root / "healthy/ota/application.bin"
        raw = bytearray(path.read_bytes())
        raw[-1] ^= 1
        path.write_bytes(raw)
        with self.assertRaises(bundle.BundleError):
            recovery.verify(self.root)

    def test_mismatched_sdk_or_small_slot_rejects_fixture(self):
        path = self.root / self.manifest["fault"]["file"]
        with self.assertRaisesRegex(bundle.BundleError, "SDK mismatch"):
            recovery.fixture_info(path, "v0.0.0", self.manifest["application_slots"])
        with self.assertRaisesRegex(bundle.BundleError, "exceeds"):
            recovery.fixture_info(path, self.manifest["healthy_build"]["idf"], [{"size": 1}])

    def test_tampered_protected_addresses_do_not_change_recovery_metadata(self):
        self.manifest["protected_regions"][0]["offset"] += 4096
        bundle.write_json(self.root / "manifest.json", self.manifest)
        with self.assertRaisesRegex(bundle.BundleError, "metadata mismatch"):
            recovery.verify(self.root)

    def test_repeated_preparation_does_not_replace_existing_kit_or_owner_files(self):
        owner = self.root / "owner-marker.txt"
        owner.write_text("fictional existing evidence", encoding="utf-8")
        with self.assertRaisesRegex(bundle.BundleError, "already exists"):
            recovery.prepare(self.build, self.fixture, self.root)
        self.assertEqual(owner.read_text(encoding="utf-8"), "fictional existing evidence")
        recovery.verify(self.root)

    def test_healthy_build_cannot_be_mistaken_for_fixture_build(self):
        output = Path(self.temporary.name) / "rejected"
        with self.assertRaisesRegex(bundle.BundleError, "dedicated"):
            recovery.prepare(self.build, self.build, output)
        self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
