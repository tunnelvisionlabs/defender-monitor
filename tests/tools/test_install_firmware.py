"""Production installer with real bundles and shared flash/serial/clock fakes."""

import copy
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import firmware_bundle as bundle
import install_firmware as install
import monitor_usb as usb


class Device:
    """Fake only the external chip, serial port, flash, and elapsed time."""

    def __init__(self, root, manifest):
        self.manifest = manifest
        self.images = install.snapshot_images(root, manifest)
        self.flash = bytearray(b"\xff" * bundle.FLASH_BYTES)
        for image in self.images.values():
            self.flash[image.offset:image.offset + len(image.data)] = image.data
        for region in manifest["persistent_regions"]:
            start, size = region["offset"], region["size"]
            self.flash[start:start + size] = bytes(range(256)) * (size // 256)
        self.facts = dict(chip="esp32s3", flash_bytes=bundle.FLASH_BYTES, revision=2)
        self.connected = 0
        self.writes = []
        self.restarts = 0
        self.boot = "11" * 16
        self.clock_value = 0
        self.frames = 1
        self.failure = None
        self.ota_state = "unavailable"
        self.contract = copy.deepcopy(manifest["build"]["contract"])
        self.slot = next(p for p in manifest["partitions"] if p["label"] == "ota_0")

    def clock(self):
        self.clock_value += 0.001
        return self.clock_value

    def sleep(self, seconds):
        self.clock_value += seconds

    def info(self):
        if not (self.failure == "frozen" and self.restarts):
            self.frames += 1
        data = next(p for p in self.manifest["partitions"] if p["label"] == "otadata")
        metadata = self.flash[data["offset"]:data["offset"] + data["size"]]
        return dict(protocol=1, project="defender_monitor", version=self.contract["version"],
                    elf_sha256=("b" * 64 if self.failure == "wrong_build" and self.restarts else
                                self.manifest["build"]["elf_sha256"]),
                    contract=self.contract, boot_id=self.boot,
                    running_partition={k: self.slot[k] for k in ("label", "offset", "size")},
                    boot_selection=dict(stable=True, offset=self.slot["offset"],
                                        ota_state=self.ota_state, otadata_sha256=bundle.digest(metadata)),
                    capture=dict(ready=True, frames=self.frames),
                    preview=dict(ready=True, rendered=self.frames), network="setup_needed")

    def serial(self, _):
        device = self

        class Port:
            def __init__(self):
                self.pending = bytearray()
                self.reader = usb.FrameReader()

            def __enter__(self):
                return self

            def __exit__(self, *_):
                pass

            def write(self, data):
                if device.failure == "no_inspection" or (device.failure == "no_inspection_before" and not device.restarts):
                    return len(data)
                for request in self.reader.feed(data):
                    self.pending.extend(b"\0" + usb.encode(usb.Packet(
                        usb.RESPONSE, usb.INFO, 0, request.request_id,
                        json.dumps(device.info()).encode())))
                return len(data)

            def read(self, size):
                if not self.pending:
                    device.clock_value += 0.1
                    return b""
                result = bytes(self.pending[:min(size, 173)])
                del self.pending[:len(result)]
                return result

        return Port()

    def connect(self, _):
        self.connected += 1
        return self

    def __enter__(self):
        return self

    def __exit__(self, *_):
        pass

    def read(self, offset, size):
        return bytes(self.flash[offset:offset + size])

    def write(self, images):
        self.writes.extend(images)
        for image in images:
            self.flash[image.offset:image.erase_end] = b"\xff" * (image.erase_end - image.offset)
            if self.failure == "interrupted":
                raise OSError("fictional interrupted flash transfer")
            self.flash[image.offset:image.offset + len(image.data)] = image.data

    def verify(self, images):
        if self.failure == "verify":
            raise install.InstallError("fictional flash verification failure")
        for image in images:
            assert self.read(image.offset, len(image.data)) == image.data

    def restart(self):
        self.restarts += 1
        self.boot = "22" * 16
        self.frames = 0


class InstallerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.root = Path(cls.temporary.name) / "bundle"
        cls.build = Path(os.environ.get("MONITOR_TEST_BUILD", "firmware/build")).resolve()
        cls.manifest = bundle.create_bundle(cls.build, cls.root)

    def setUp(self):
        self.device = Device(self.root, self.manifest)
        self.ports = [SimpleNamespace(device="COM_TEST", vid=0x303A, pid=0x1001)]
        self.installer = install.Installer(self.device.connect, lambda: self.ports,
                                          self.device.serial, self.device.clock, self.device.sleep)

    def run_install(self, mode="initial", command="install", profile=usb.PROFILE, root=None):
        return self.installer.run(root or self.root, "COM_TEST", profile, mode, command)

    def test_initial_install_verifies_flash_then_confirms_actual_startup_without_network(self):
        before = bytes(self.device.flash)
        result = self.run_install()
        self.assertEqual(result["outcome"], "confirmed")
        self.assertEqual(result["configuration_state"], "setup_needed")
        self.assertEqual(len(self.device.writes), 4)
        self.assertEqual(self.device.restarts, 1)
        for region in self.manifest["persistent_regions"]:
            start, end = region["offset"], region["offset"] + region["size"]
            self.assertEqual(before[start:end], self.device.flash[start:end])

    def test_initial_install_can_start_without_an_application_console(self):
        self.device.failure = "no_inspection_before"
        before = bytes(self.device.flash)
        result = self.run_install()
        self.assertEqual(result["outcome"], "confirmed")
        for region in self.manifest["persistent_regions"]:
            start, end = region["offset"], region["offset"] + region["size"]
            self.assertEqual(before[start:end], self.device.flash[start:end])

    def test_prior_layout_data_is_protected_from_initial_install(self):
        self.device.failure = "no_inspection_before"
        entry = struct.pack("<HBBII16sI", 0x50AA, 1, 2, self.device.slot["offset"],
                            0x6000, b"prior_settings", 0)
        raw = entry + b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(entry).digest()
        table = self.device.images["partition-table"]
        self.device.flash[table.offset:table.offset + len(table.data)] = raw.ljust(len(table.data), b"\xff")
        with self.assertRaisesRegex(install.InstallError, "protected"):
            self.run_install()
        self.assertEqual(self.device.writes, [])

    def test_invalid_bundle_never_opens_serial_or_flash(self):
        with tempfile.TemporaryDirectory() as empty:
            with self.assertRaises((OSError, bundle.BundleError)):
                self.run_install(root=Path(empty))
        self.assertEqual(self.device.connected, 0)
        self.assertEqual(self.device.writes, [])

    def test_wrong_selected_profile_never_connects(self):
        with self.assertRaises(install.InstallError):
            self.run_install(profile="fictional-other-board")
        self.assertEqual(self.device.connected, 0)

    def test_missing_ambiguous_and_wrong_interface_ports_never_connect(self):
        for ports in ([], self.ports * 2, [SimpleNamespace(device="COM_TEST", vid=123, pid=456)]):
            self.ports = ports
            with self.assertRaises(install.InstallError):
                self.run_install()
            self.assertEqual(self.device.connected, 0)

    def test_responding_wrong_profile_is_rejected_even_in_initial_mode(self):
        self.device.contract["hardware_profile"] = "fictional-other-board"
        with self.assertRaises(usb.PeerMismatch):
            self.run_install()
        self.assertEqual(self.device.connected, 0)

    def test_wrong_chip_or_capacity_never_writes(self):
        for facts in (dict(chip="esp32c3", flash_bytes=bundle.FLASH_BYTES, revision=2),
                      dict(chip="esp32s3", flash_bytes=4 * 1024 * 1024, revision=2)):
            self.device.facts = facts
            with self.assertRaises(install.InstallError):
                self.run_install()
            self.assertEqual(self.device.writes, [])

    def test_incompatible_storage_is_not_erased_by_initial_or_update_mode(self):
        self.device.contract["storage_abi"] += 1
        for mode in ("initial", "compatible-update"):
            with self.assertRaisesRegex(install.InstallError, "Incompatible"):
                self.run_install(mode)
        self.assertEqual(self.device.writes, [])

    def test_plan_only_restarts_without_flash_changes(self):
        before = bytes(self.device.flash)
        result = self.run_install(command="plan")
        self.assertEqual(self.installer.stage, "planned")
        self.assertIn("planned", result["outcome"])
        self.assertEqual(self.device.writes, [])
        self.assertEqual(self.device.flash, before)

    def test_compatible_update_writes_only_running_slot_and_preserves_every_other_byte(self):
        before = bytes(self.device.flash)
        result = self.run_install("compatible-update")
        self.assertEqual(result["outcome"], "confirmed")
        self.assertEqual([p.role for p in self.device.writes], ["app"])
        image = self.device.writes[0]
        self.assertEqual(image.offset, self.device.slot["offset"])
        self.assertEqual(before[:image.offset], self.device.flash[:image.offset])
        self.assertEqual(before[image.erase_end:], self.device.flash[image.erase_end:])

    def test_compatible_update_follows_ota_one_without_resetting_boot_selection(self):
        self.device.slot = next(p for p in self.manifest["partitions"] if p["label"] == "ota_1")
        self.device.ota_state = "valid"
        app = self.device.images["app"].data
        offset = self.device.slot["offset"]
        self.device.flash[offset:offset + len(app)] = app
        # Public SDK otadata format: sequence 2 selects ota_1, state 2 is VALID.
        sequence = struct.pack("<I", 2)
        record = sequence + b"\xff" * 20 + struct.pack("<II", 2, zlib.crc32(sequence, 0xFFFFFFFF))
        data = next(p for p in self.manifest["partitions"] if p["label"] == "otadata")
        self.device.flash[data["offset"]:data["offset"] + 32] = record
        before = bytes(self.device.flash)
        self.assertEqual(self.run_install("compatible-update")["outcome"], "confirmed")
        image = self.device.writes[0]
        self.assertEqual(image.offset, offset)
        self.assertEqual(before[:offset], self.device.flash[:offset])
        self.assertEqual(before[image.erase_end:], self.device.flash[image.erase_end:])

    def test_update_missing_inspection_never_connects_to_flash(self):
        self.device.failure = "no_inspection"
        with self.assertRaisesRegex(install.InstallError, "requires application inspection"):
            self.run_install("compatible-update")
        self.assertEqual(self.device.connected, 0)

    def test_update_rejects_unknown_bootloader_without_rewriting_it(self):
        self.device.flash[0] ^= 1
        with self.assertRaisesRegex(install.InstallError, "bootloader"):
            self.run_install("compatible-update")
        self.assertEqual(self.device.writes, [])

    def test_pending_candidate_is_not_overwritten(self):
        self.device.ota_state = "pending_verify"
        with self.assertRaisesRegex(install.InstallError, "not confirmed"):
            self.run_install("compatible-update")
        self.assertEqual(self.device.writes, [])

    def test_changed_boot_selection_between_inspection_and_rom_probe_is_rejected(self):
        original = self.device.connect

        def changed(port):
            data = next(p for p in self.manifest["partitions"] if p["label"] == "otadata")
            self.device.flash[data["offset"]] = 0
            return original(port)

        self.installer.backend_factory = changed
        with self.assertRaisesRegex(install.InstallError, "Boot selection"):
            self.run_install("compatible-update")
        self.assertEqual(self.device.writes, [])

    def test_interrupted_transfer_never_claims_verification_or_startup(self):
        self.device.failure = "interrupted"
        with self.assertRaises(OSError):
            self.run_install()
        self.assertEqual(self.installer.stage, "transferring")
        self.assertEqual(self.device.restarts, 0)

    def test_interrupted_app_update_can_be_rescued_without_erasing_saved_records(self):
        before = bytes(self.device.flash)
        self.device.failure = "interrupted"
        with self.assertRaises(OSError):
            self.run_install("compatible-update")
        self.assertEqual([p.role for p in self.device.writes], ["app"])
        # The boundary erased the app before losing the transfer; its console is unavailable.
        self.device.failure = "no_inspection_before"
        self.assertEqual(self.run_install("initial")["outcome"], "confirmed")
        for region in self.manifest["persistent_regions"]:
            start, end = region["offset"], region["offset"] + region["size"]
            self.assertEqual(before[start:end], self.device.flash[start:end])

    def test_progress_reports_transfer_before_write_and_verification_after_write(self):
        events = []
        self.installer.progress = lambda event: events.append((event, len(self.device.writes)))
        self.run_install("compatible-update")
        self.assertEqual(events, [({"stage": "transferring", "write_started": True}, 0),
                                  ({"stage": "verifying_flash", "write_started": True}, 1)])

    def test_interrupted_write_never_emits_a_verification_progress_event(self):
        events = []
        self.installer.progress = events.append
        self.device.failure = "interrupted"
        with self.assertRaises(OSError):
            self.run_install("compatible-update")
        self.assertEqual(events, [{"stage": "transferring", "write_started": True}])

    def test_failed_verification_does_not_restart_or_confirm(self):
        self.device.failure = "verify"
        with self.assertRaises(install.InstallError):
            self.run_install()
        self.assertEqual(self.installer.stage, "verifying_flash")
        self.assertEqual(self.device.restarts, 0)

    def test_wrong_running_build_does_not_pass_transfer_verification_as_installation(self):
        self.device.failure = "wrong_build"
        with self.assertRaisesRegex(install.InstallError, "startup unconfirmed"):
            self.run_install()
        self.assertEqual(self.installer.stage, "confirming_application")
        self.assertLess(self.device.clock_value, 22)

    def test_frozen_startup_counters_do_not_confirm_readiness(self):
        self.device.failure = "frozen"
        with self.assertRaisesRegex(install.InstallError, "startup unconfirmed"):
            self.run_install()
        self.assertLess(self.device.clock_value, 22)


if __name__ == "__main__":
    unittest.main()
