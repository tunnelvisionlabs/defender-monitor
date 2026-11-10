"""Production Windows setup/client behavior at serial and private-file boundaries."""
import json
import contextlib
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import monitor_usb as usb
import setup_monitor as setup
from test_monitor_usb import SerialPeer


class SetupPeer(SerialPeer):
    def __init__(self, behavior="normal"):
        super().__init__(behavior=behavior)
        self.state = dict(logical_id="11" * 16, identity_error=0,
                          **{key: dict(revision=0, configured=False, error=0)
                             for key in ("wifi", "broker", "pairing")})
        self.upload = bytearray()
        self.saved = []

    def __enter__(self):
        return self

    def __exit__(self, *_):
        pass

    def write(self, data):
        for request in self.reader.feed(data):
            self.requests.append(request)
            payload = b""
            if request.operation == usb.INFO:
                payload = json.dumps(self.info).encode()
            elif request.operation in (3, 4):
                payload = json.dumps(self.state).encode()
            elif request.operation == 5:
                self.kind, self.size, self.crc = struct.unpack("<BII", request.payload)
                self.upload.clear()
            elif request.operation == 6:
                offset = struct.unpack_from("<I", request.payload)[0]
                assert offset == len(self.upload)
                assert len(request.payload) <= 1028
                self.upload.extend(request.payload[4:])
            elif request.operation == 7:
                assert len(self.upload) == self.size and zlib.crc32(self.upload) == self.crc
                record = json.loads(self.upload)
                name = {1: "wifi", 2: "broker", 3: "pairing"}[self.kind]
                assert record["expected_revision"] == self.state[name]["revision"]
                success = self.behavior != "rejected"
                revision = self.state[name]["revision"] + int(success)
                payload = json.dumps(dict(accepted=success, saved=success, applied=False, revision=revision)).encode()
                if self.behavior == "lost_commit_reply":
                    continue
                if success:
                    self.saved.append((self.kind, record["value"]))
                    self.state[name] = dict(revision=revision, configured=record["value"] is not None, error=0)
                    if name == "pairing":
                        value = record["value"]
                        cert = x509.load_pem_x509_certificate(value["certificate"].encode())
                        self.state[name].update(server_name=value["server_name"],
                                                certificate_sha256=cert.fingerprint(hashes.SHA256()).hex())
                        if self.behavior == "wrong_trust":
                            self.state[name]["certificate_sha256"] = "f" * 64
            elif request.operation == 8:
                pass
            else:
                raise AssertionError("unexpected operation")
            self.enqueue(request, usb.RESPONSE, payload)
        return len(data)


class SetupTests(unittest.TestCase):
    def client(self, behavior="normal"):
        peer = SetupPeer(behavior)
        return usb.Client(peer, usb.PROFILE, clock=peer.clock), peer

    def test_wifi_only_setup_keeps_mqtt_unconfigured_and_reports_saved_not_applied(self):
        client, peer = self.client()
        result, state = setup.configure(client, 1, dict(ssid="FictionalLab", password="fictional-password"))
        self.assertTrue(result["saved"])
        self.assertFalse(result["applied"])
        self.assertFalse(state["broker"]["configured"])
        self.assertEqual(len(peer.saved), 1)

    def test_large_record_uses_bounded_ordered_chunks_and_final_crc(self):
        client, peer = self.client()
        value = {"fictional": "x" * 6000}
        setup.configure(client, 2, value)
        self.assertEqual(peer.saved, [(2, value)])
        self.assertGreater(len([r for r in peer.requests if r.operation == 6]), 1)

    def test_oversized_record_never_begins_transfer(self):
        client, peer = self.client()
        with self.assertRaises(usb.InspectionError):
            client.save_settings(1, 0, {"too_large": "x" * 8192})
        self.assertEqual(peer.requests, [])

    def test_generated_certificate_matches_identity_key_and_public_trust(self):
        device, owner = setup.make_pairing("11" * 16, usb.PROFILE)
        cert = x509.load_pem_x509_certificate(device["certificate"].encode())
        key = serialization.load_pem_private_key(device["private_key"].encode(), None)
        self.assertEqual(cert.public_key().public_numbers(), key.public_key().public_numbers())
        cert.public_key().verify(cert.signature, cert.tbs_certificate_bytes, ec.ECDSA(cert.signature_hash_algorithm))
        self.assertIn(owner["server_name"], cert.extensions.get_extension_for_class(
            x509.SubjectAlternativeName).value.get_values_for_type(x509.DNSName))
        self.assertEqual(owner["certificate_sha256"], cert.fingerprint(hashes.SHA256()).hex())
        self.assertNotIn("private_key", owner)
        self.assertEqual(len(owner["access_token"]), 64)

    def test_pairing_saves_owner_access_before_commit_and_confirms_public_metadata(self):
        client, peer = self.client()
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "trust.json"
            result = setup.pair(client, path)
            owner = json.loads(path.read_text())
            self.assertEqual(owner["state"], "confirmed")
            self.assertTrue(result["owner_trust_saved"])
            self.assertEqual(owner["access_token"], peer.saved[0][1]["access_token"])

    def test_failed_or_mismatched_pairing_retains_pending_owner_file(self):
        for behavior in ("lost_commit_reply", "wrong_trust", "rejected"):
            client, _ = self.client(behavior)
            with tempfile.TemporaryDirectory() as temporary:
                path = Path(temporary) / "trust.json"
                with self.assertRaises(usb.InspectionError):
                    setup.pair(client, path)
                self.assertEqual(json.loads(path.read_text())["state"], "pending")

    def test_existing_owner_file_is_never_overwritten_or_re_paired(self):
        client, peer = self.client()
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "trust.json"
            path.write_text("existing")
            with self.assertRaises(FileExistsError):
                setup.pair(client, path)
            self.assertEqual(path.read_text(), "existing")
            self.assertEqual(peer.saved, [])

    def test_private_file_paths_cannot_escape_explicit_root(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "local"
            self.assertEqual(setup.private_path(root / "wifi.json", root), root / "wifi.json")
            with self.assertRaises(ValueError):
                setup.private_path(root / ".." / "public.json", root)

    def test_ambiguous_private_settings_file_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "wifi.json"
            path.write_text('{"ssid":"FictionalLab","ssid":"other"}')
            with self.assertRaises(ValueError):
                setup.read_settings(path, temporary)

    def test_rejected_save_is_not_reported_as_successful(self):
        client, peer = self.client("rejected")
        with self.assertRaises(usb.InspectionError):
            setup.configure(client, 1, None)
        self.assertEqual(peer.saved, [])

    def test_private_recovery_file_is_explicit_and_cli_output_redacts_credentials(self):
        _, peer = self.client()
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            value = dict(ssid="FictionalLab", password="fictional-password")
            source, backup = root / "input.json", root / "backup.json"
            source.write_text(json.dumps(value))
            output = io.StringIO()
            with patch.object(usb, "open_port", return_value=peer), contextlib.redirect_stdout(output):
                result = setup.main(["--port", "COM_TEST", "--profile", usb.PROFILE,
                                     "--private-root", str(root), "--settings-file", str(source),
                                     "--save-settings-file", str(backup), "wifi"])
            self.assertEqual(result, 0)
            self.assertEqual(json.loads(backup.read_text()), value)
            self.assertNotIn("FictionalLab", output.getvalue())
            self.assertNotIn("fictional-password", output.getvalue())

    def test_offline_reconnect_requests_recovery_without_writing_settings(self):
        _, peer = self.client()
        output = io.StringIO()
        with patch.object(usb, "open_port", return_value=peer), contextlib.redirect_stdout(output):
            result = setup.main(["--port", "COM_TEST", "--profile", usb.PROFILE, "reconnect"])
        self.assertEqual(result, 0)
        self.assertEqual(peer.saved, [])
        self.assertFalse(json.loads(output.getvalue())["saved_settings_changed"])
        self.assertEqual([p.operation for p in peer.requests], [usb.INFO, 8])


if __name__ == "__main__":
    unittest.main()
