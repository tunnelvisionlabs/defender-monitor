"""Real paired TLS and portable images; external peer models native reboot states."""
import copy
from contextlib import redirect_stdout, redirect_stderr
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
import socket
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import firmware_bundle as bundle
import monitor_network as network
import monitor_usb as usb
import setup_monitor as setup
import update_firmware as update
from esptool.bin_image import LoadFirmwareImage
from test_monitor_network import Peer
from test_stage_firmware import Device


class UpdatingDevice(Device):
    """SDK boundary model: NEW -> pending -> VALID, or previous VALID + INVALID.
    Native tests exercise the actual firmware health/activation controllers.
    """
    def __init__(self, manifest):
        super().__init__(manifest)
        self.state.update(activation_supported=True, boot_state="confirmed", healthy=True,
                          health_reason="local_health_passed", failed_elf_sha256="")
        self.reboot = False
        self.rollback = self.drop_activation = self.frozen = self.offline = False
        self.pending_health = self.wrong_build = self.wrong_failure = False
        self.boots, self.slot, self.frames = 0, 0x30000, 10

    def inspect_info(self):
        if self.reboot:
            self.reboot = False; self.boots += 1
            candidate = self.state["candidate_elf_sha256"]
            if not self.rollback:
                self.state["current_elf_sha256"] = "ff" * 32 if self.wrong_build else candidate
                self.slot = 0x330000 if self.slot == 0x30000 else 0x30000
            self.state.update(boot_id=f"{self.boots + 1:032x}", state="idle", request_id="",
                              candidate_elf_sha256="", generation=0, received=0, size=0,
                              boot_state="rolled_back" if self.rollback else "confirmed", healthy=True,
                              failed_elf_sha256=("ee" * 32 if self.wrong_failure else candidate) if self.rollback else "")
        if not self.frozen:
            self.frames += 1
        self.info.update(boot_id=self.state["boot_id"], elf_sha256=self.state["current_elf_sha256"],
                         uptime_us=self.frames * 100000, running_partition=dict(offset=self.slot),
                         boot_selection=dict(stable=True, offset=self.slot, ota_state="pending_verify" if self.pending_health else "valid"),
                         capture=dict(ready=True, controls_valid=True, frames=self.frames, source_age_us=1000),
                         preview=dict(ready=True, state=1, rendered=self.frames))
        if self.pending_health:
            self.state.update(boot_state="pending_confirmation", healthy=False)
        return copy.deepcopy(self.info)

    def handle(self, operation, payload):
        if operation == usb.OTA_ACTIVATE:
            value = json.loads(payload)
            assert value["candidate_elf_sha256"] == self.state["candidate_elf_sha256"]
            assert value["expected_generation"] == self.state["generation"]
            self.commands.append((operation, value)); self.reboot = True
            self.state.update(state="restarting", generation=self.state["generation"] + 1)
            return None if self.drop_activation else copy.deepcopy(self.state)
        if self.offline and self.boots:
            return None
        if operation in (usb.OTA_STAGE, usb.OTA_STAGE_UPLOAD):
            candidate = json.loads(payload)["candidate"]
            self.info["contract"] = copy.deepcopy(candidate["contract"])
        return super().handle(operation, payload)


class UpdateTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(); cls.addClassCleanup(cls.temporary.cleanup)
        cls.root = Path(cls.temporary.name) / "normal"
        cls.manifest = bundle.create_bundle(Path(os.environ.get("MONITOR_TEST_BUILD", "firmware/build")), cls.root)
        cls.other = Path(cls.temporary.name) / "other"
        shutil.copytree(cls.root, cls.other)
        # A second checksum-valid image derived from the SDK build, with a
        # fictional ELF identity for the external peer's second-slot cycle.
        app = cls.other / "ota/application.bin"
        parsed = LoadFirmwareImage("esp32s3", str(app))
        for segment in parsed.segments:
            segment.name = "fixture"
        data = bytearray(parsed.segments[0].data); data[144:176] = b"\xbb" * 32
        parsed.segments[0].data = bytes(data); parsed.save(str(app))
        raw, info = app.read_bytes(), bundle.image_info(app, application=True)
        manifest = copy.deepcopy(cls.manifest); manifest["build"] = info; manifest["ota"]["build"] = info
        for record in [manifest["ota"]["image"]] + [r for r in manifest["usb"]["images"] if r["role"] == "app"]:
            record.update(size=len(raw), sha256=bundle.digest(raw))
            (cls.other / record["file"]).write_bytes(raw)
        bundle.write_json(cls.other / "manifest.json", manifest)
        bundle.write_json(cls.other / "ota/manifest.json", dict(schema=bundle.SCHEMA, **manifest["ota"]))
        bundle.verify_bundle(cls.other)
        cls.device_access, cls.owner = setup.make_pairing("11" * 16, usb.PROFILE)
        cls.owner.update(state="confirmed", revision=1)

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(); self.addCleanup(self.temporary.cleanup)
        self.private = Path(self.temporary.name)
        self.receipt = self.private / "attempt.json"
        self.device = UpdatingDevice(self.manifest)
        self.peer = Peer(self.device_access, self.owner, ota=self.device); self.addCleanup(self.peer.close)
        self.connection = network.Connection("127.0.0.1", self.owner, self.peer.port); self.addCleanup(self.connection.close)
        self.client = usb.Client(self.connection, usb.PROFILE)
        self.now = 0

    def sleep(self, seconds):
        self.now += seconds

    def test_outbound_upload_then_activation_confirms_both_slots_without_sender_listener(self):
        self.device.supports_upload = True
        for index, root in enumerate((self.root, self.other)):
            with patch.object(socket.socket, "bind", side_effect=AssertionError("Sender listener")):
                update.stage(self.client, root, private_root=self.private)
                result = self.activate(root, self.private / f"upload-{index}.json")
            self.assertEqual(result["outcome"], "confirmed")
        self.assertEqual(self.device.uploads, 2)
        self.assertEqual(self.device.slot, 0x30000)

    def test_outbound_upload_rollback_preserves_existing_confirmation_contract(self):
        self.device.supports_upload = True
        self.device.rollback = True
        update.stage(self.client, self.root, private_root=self.private)
        self.assertEqual(self.activate()["outcome"], "rolled_back")

    def test_default_update_command_uses_upload_without_sender_address_or_listener(self):
        self.device.supports_upload = True
        trust = self.private / "owner.json"
        trust.write_text(json.dumps(self.owner))
        arguments = ["--address", "127.0.0.1", "--https-port", str(self.peer.port), "--profile", usb.PROFILE,
                     "--trust-file", str(trust), "--private-root", str(self.private), "update",
                     "--bundle", str(self.root), "--receipt", str(self.receipt)]
        output = io.StringIO()
        with patch.object(socket.socket, "bind", side_effect=AssertionError("Sender listener")), \
                redirect_stdout(output), redirect_stderr(io.StringIO()):
            code = update.main(arguments)
        self.assertEqual(code, 0, output.getvalue())
        self.assertEqual(json.loads(output.getvalue())["outcome"], "confirmed")
        self.assertEqual([op for op, _ in self.device.commands], [usb.OTA_STAGE_UPLOAD, "upload", usb.OTA_ACTIVATE])

    def stage(self, root=None):
        update.stage(self.client, root or self.root, "127.0.0.1", self.private, sleep=self.sleep)

    def activate(self, root=None, receipt=None):
        return update.activate(self.client, root or self.root, receipt or self.receipt, self.private,
                               clock=lambda: self.now, sleep=self.sleep, timeout=5)

    def test_success_requires_exact_build_and_fresh_post_boot_progress(self):
        self.stage(); result = self.activate()
        self.assertEqual(result["outcome"], "confirmed")
        saved = update.load_receipt(self.receipt, self.private)
        self.assertEqual(result["elf_sha256"], saved["candidate_elf_sha256"])
        self.assertNotEqual(result["boot_id"], saved["source_boot_id"])
        self.assertNotIn("source_token", self.receipt.read_text())
        self.assertEqual([op for op, _ in self.device.commands], [usb.OTA_STAGE, usb.OTA_ACTIVATE])

    def test_lost_activation_reply_is_read_back_without_repeating_mutation(self):
        self.stage(); self.device.drop_activation = True
        self.assertEqual(self.activate()["outcome"], "confirmed")
        self.assertEqual(sum(op == usb.OTA_ACTIVATE for op, _ in self.device.commands), 1)

    def test_rollback_identifies_failed_candidate_and_allows_next_wireless_update(self):
        self.stage(); self.device.rollback = True
        self.assertEqual(self.activate()["outcome"], "rolled_back")
        self.device.rollback = False
        self.stage(); self.assertEqual(self.activate(receipt=self.private / "next.json")["outcome"], "confirmed")

    def test_successive_updates_use_both_slots_and_keep_pairing(self):
        self.stage(); self.assertEqual(self.activate()["outcome"], "confirmed")
        self.assertEqual(self.device.slot, 0x330000)
        self.stage(self.other)
        self.assertEqual(self.activate(self.other, self.private / "second.json")["outcome"], "confirmed")
        self.assertEqual(self.device.slot, 0x30000)
        self.assertEqual(self.client.inspect()["logical_id"], self.owner["logical_id"])

    def test_unreachable_candidate_stays_unconfirmed_and_receipt_can_resume_reads(self):
        self.stage(); self.device.offline = True
        self.assertEqual(self.activate()["outcome"], "unconfirmed")
        count = len(self.device.commands); self.device.offline = False
        result = update.wait(self.client, update.load_receipt(self.receipt, self.private), clock=lambda: self.now, sleep=self.sleep, timeout=5)
        self.assertEqual(result["outcome"], "confirmed"); self.assertEqual(len(self.device.commands), count)

    def test_frozen_counters_or_pending_native_state_never_pass(self):
        self.stage(); self.device.frozen = True
        self.assertEqual(self.activate()["outcome"], "unconfirmed")
        self.device.frozen = False; self.device.pending_health = True
        result = update.wait(self.client, update.load_receipt(self.receipt, self.private), clock=lambda: self.now, sleep=self.sleep, timeout=5)
        self.assertEqual(result["outcome"], "unconfirmed")

    def test_unexpected_running_build_is_not_success(self):
        self.stage(); self.device.wrong_build = True
        with self.assertRaises(usb.PeerMismatch): self.activate()

    def test_other_historical_failed_build_is_not_this_attempts_rollback(self):
        self.stage(); self.device.rollback = self.device.wrong_failure = True
        self.assertEqual(self.activate()["outcome"], "unconfirmed")

    def test_existing_receipt_prevents_activation(self):
        self.stage(); self.receipt.write_text("preserve this evidence")
        with self.assertRaises(FileExistsError): self.activate()
        self.assertEqual(self.receipt.read_text(), "preserve this evidence")
        self.assertEqual([op for op, _ in self.device.commands], [usb.OTA_STAGE])

    def test_receipt_cannot_escape_private_storage(self):
        self.stage()
        with self.assertRaises(ValueError): self.activate(receipt=self.private.parent / "public.json")
        self.assertEqual([op for op, _ in self.device.commands], [usb.OTA_STAGE])

    def test_unstaged_bundle_cannot_activate(self):
        with self.assertRaises(usb.InspectionError): self.activate()
        self.assertEqual(self.device.commands, []); self.assertFalse(self.receipt.exists())
