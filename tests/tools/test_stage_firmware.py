"""Real paired TLS, real one-shot HTTPS source, real bundles; fictional monitor."""
import copy
from contextlib import closing
from datetime import datetime, timedelta, timezone
import hashlib
import http.client
import json
import os
from pathlib import Path
import socket
import ssl
import sys
import tempfile
import time
import unittest
from unittest.mock import patch
from urllib.parse import urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import firmware_bundle as bundle
import monitor_network as network
import monitor_usb as usb
import setup_monitor as setup
import stage_firmware as staging
from test_monitor_network import Peer
from test_monitor_usb import INFO


class Device:
    """External protocol/SDK peer; production staging logic is covered by native tests."""
    def __init__(self, manifest):
        self.info = dict(contract=copy.deepcopy(manifest["build"]["contract"]),
                         version=manifest["build"]["version"])
        self.state = dict(protocol=1, accepted=True, reason="status", logical_id="11" * 16,
                          boot_id=INFO["boot_id"], generation=0, state="idle", error="none", request_id="",
                          current_elf_sha256=INFO["elf_sha256"], candidate_elf_sha256="", received=0,
                          size=0, target_offset=0x330000, worker_stack_free_bytes=4096, activation_supported=False)
        self.commands, self.pending, self.image = [], None, None
        self.drop_stage = self.change_boot = self.fail_transfer = False
        self.malformed = False
        self.drop_status = 0
        self.supports_upload = self.drop_upload = self.reject_upload = False
        self.uploads = 0
        self.upload_pending = False
        self.upload_reply = {}

    def handle(self, operation, payload):
        if operation == usb.OTA_STATUS and self.pending is not None and self.drop_status:
            self.drop_status -= 1
            return None
        if operation in (usb.OTA_STAGE, usb.OTA_STAGE_UPLOAD):
            value = json.loads(payload)
            self.commands.append((operation, value))
            self.pending = value
            self.upload_pending = operation == usb.OTA_STAGE_UPLOAD
            self.upload_claimed = False
            self.state.update(state="queued", request_id=value["request_id"], generation=1,
                              candidate_elf_sha256=value["candidate"]["elf_sha256"], size=value["candidate"]["size"])
            if self.drop_stage:
                return None
        elif operation == usb.OTA_CANCEL:
            self.commands.append((operation, json.loads(payload)))
            self.state.update(state="cancelled", generation=self.state["generation"] + 1)
        elif self.pending is not None and not self.upload_pending:
            if self.change_boot:
                return dict(self.state, boot_id="ff" * 16)
            if self.fail_transfer:
                self.state.update(state="failed", error="source_tls_or_http")
            else:
                value = self.pending
                endpoint = urlsplit(value["url"])
                certificate = value["source_certificate"]
                owner = dict(certificate=certificate, server_name="update-" + value["request_id"] + ".local",
                             certificate_sha256=hashlib.sha256(ssl.PEM_cert_to_DER_cert(certificate)).hexdigest())
                with closing(network.VerifiedConnection(endpoint.hostname, endpoint.port, owner)) as connection:
                    connection.request("GET", endpoint.path, headers={"Authorization": "Bearer " + value["source_token"]})
                    response = connection.getresponse()
                    assert response.status == 200 and response.getheader("Content-Type") == "application/octet-stream"
                    self.image = response.read(3 * 1024 * 1024 + 1)
                    assert hashlib.sha256(self.image).hexdigest() == value["candidate"]["sha256"]
                self.state.update(state="staged", received=len(self.image))
            self.pending = None
        if self.malformed:
            return dict(self.state, received=self.state["size"] + 1)
        return copy.deepcopy(self.state)

    def upload(self, request_id, image):
        self.uploads += 1
        self.commands.append(("upload", request_id))
        if self.pending is None or request_id != self.state["request_id"] or self.upload_claimed:
            return dict(self.state, accepted=False, reason="wrong_upload_session")
        self.upload_claimed = True
        self.image = image
        candidate = self.pending["candidate"]
        valid = (not self.reject_upload and len(image) == candidate["size"] and
                 hashlib.sha256(image).hexdigest() == candidate["sha256"])
        self.state.update(state="staged" if valid else "failed", received=len(image),
                          error="none" if valid else "image_length_or_digest")
        self.pending = None
        return None if self.drop_upload else dict(copy.deepcopy(self.state), **self.upload_reply)


class StagingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.root = Path(cls.temporary.name) / "bundle"
        cls.build = Path(os.environ.get("MONITOR_TEST_BUILD", "firmware/build")).resolve()
        cls.manifest = bundle.create_bundle(cls.build, cls.root)
        cls.device_access, cls.owner = setup.make_pairing("11" * 16, usb.PROFILE)
        cls.owner.update(state="confirmed", revision=1)

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.private = Path(self.temporary.name)
        self.device = Device(self.manifest)
        self.peer = Peer(self.device_access, self.owner, ota=self.device)
        self.addCleanup(self.peer.close)
        connection = network.Connection("127.0.0.1", self.owner, self.peer.port)
        self.connection = connection
        self.addCleanup(connection.close)
        self.client = usb.Client(connection, usb.PROFILE)

    def stage(self):
        return staging.stage(self.client, self.root, "127.0.0.1", self.private, sleep=lambda _: None)

    def upload(self, **kwargs):
        self.device.supports_upload = True
        return staging.stage(self.client, self.root, private_root=self.private, **kwargs)

    def test_upload_stages_exact_image_without_bind_listener_or_private_source_keys(self):
        events = []
        # The real TLS peer already exists. The operator must open no listener,
        # including an ephemeral bind that a firewall exception could conceal.
        with patch.object(socket.socket, "bind", side_effect=AssertionError("Sender attempted to bind")):
            result = self.upload(progress=events.append)
        self.assertEqual(result["state"], "staged")
        self.assertEqual(self.device.image, staging.candidate_image(self.root)[1])
        self.assertEqual([op for op, _ in self.device.commands], [usb.OTA_STAGE_UPLOAD, "upload"])
        request = self.device.commands[0][1]
        self.assertEqual(set(request), {"logical_id", "boot_id", "expected_generation", "request_id", "candidate"})
        self.assertEqual(list(self.private.iterdir()), [])
        self.assertEqual(events[-1]["state"], "staged")
        self.assertTrue(any(event["state"] == "uploading" for event in events))

    def test_upload_capability_absent_requires_explicit_bootstrap_without_mutation_or_listener(self):
        with patch.object(socket.socket, "bind", side_effect=AssertionError("Implicit legacy source")):
            with self.assertRaisesRegex(usb.InspectionError, "one-time.*bootstrap"):
                staging.stage(self.client, self.root, private_root=self.private)
        self.assertEqual(self.device.commands, [])

    def test_upload_also_accepts_a_complete_content_length_status_response(self):
        original = self.device.upload
        def content_length(request_id, image):
            self.peer.behavior = "upload_content_length"
            return original(request_id, image)
        self.device.upload = content_length
        self.assertEqual(self.upload()["state"], "staged")

    def test_upload_lost_stage_reply_never_sends_image_or_repeats_stage(self):
        self.device.drop_stage = True
        with self.assertRaises(usb.InspectionError): self.upload()
        self.assertEqual(self.device.uploads, 0)
        self.assertEqual([op for op, _ in self.device.commands], [usb.OTA_STAGE_UPLOAD])

    def test_upload_lost_reply_is_unconfirmed_even_when_monitor_finished(self):
        self.device.drop_upload = True
        with self.assertRaises(usb.InspectionError): self.upload()
        self.assertEqual(self.device.uploads, 1)
        self.assertEqual(self.device.state["state"], "staged")
        self.assertEqual(self.client.ota(usb.OTA_STATUS)["state"], "staged")
        self.assertEqual(len(self.device.commands), 2)

    def test_upload_rejected_image_never_becomes_staged(self):
        self.device.reject_upload = True
        with self.assertRaisesRegex(usb.InspectionError, "unconfirmed"):
            self.upload()
        self.assertEqual(self.device.state["state"], "failed")
        self.assertEqual(self.device.uploads, 1)

    def test_upload_tls_rejection_precedes_image_and_owner_credentials(self):
        _, image = staging.candidate_image(self.root)
        connection = network.Connection("127.0.0.1", dict(self.owner, certificate_sha256="00"*32), self.peer.port)
        with self.assertRaises(usb.PeerMismatch):
            connection.upload_image("33"*16, image)
        self.assertEqual(self.peer.requests, [])
        self.assertEqual(self.device.uploads, 0)

    def test_upload_interruption_closes_stream_without_retry(self):
        candidate, image = staging.candidate_image(self.root)
        self.device.supports_upload = True
        self.client.ota(usb.OTA_STAGE_UPLOAD, dict(logical_id=self.owner["logical_id"], boot_id=INFO["boot_id"],
            expected_generation=0, request_id="33"*16, candidate=candidate))
        def interrupt(_): raise KeyboardInterrupt()
        with self.assertRaises(KeyboardInterrupt):
            self.connection.upload_image("33"*16, image, progress=interrupt)
        self.assertNotEqual(self.device.state["state"], "staged")
        self.assertEqual([op for op, _ in self.device.commands].count(usb.OTA_STAGE_UPLOAD), 1)

    def test_upload_rejects_mutable_or_out_of_bounds_input_before_connect(self):
        for image in (b"", b"x"*287, bytearray(b"x"*288), b"x"*(3*1024*1024+1)):
            with self.assertRaises(usb.InspectionError): self.connection.upload_image("33"*16, image)
        self.assertEqual(self.peer.requests, [])

    def test_upload_response_binds_boot_request_candidate_and_exact_length(self):
        for override in (dict(boot_id="ff"*16), dict(request_id="ee"*16),
                         dict(candidate_elf_sha256="dd"*32), dict(received=1)):
            with self.subTest(override=override):
                self.device.upload_reply = override
                with self.assertRaises(usb.InspectionError): self.upload()
        self.assertEqual(self.device.uploads, 4)

    def test_upload_total_deadline_closes_stream_without_retry(self):
        candidate, image = staging.candidate_image(self.root)
        self.device.supports_upload = True
        self.client.ota(usb.OTA_STAGE_UPLOAD, dict(logical_id=self.owner["logical_id"], boot_id=INFO["boot_id"],
            expected_generation=0, request_id="33"*16, candidate=candidate))
        now = [0.0]
        self.connection.clock = lambda: now[0]
        def advance(_): now[0] = 201
        with self.assertRaisesRegex(usb.InspectionError, "deadline expired"):
            self.connection.upload_image("33"*16, image, progress=advance)
        self.assertNotEqual(self.device.state["state"], "staged")

    def test_upload_rejects_staging_http_response_with_wrong_media_trailing_or_truncation(self):
        for behavior in ("wrong_media", "trailing", "truncated_http"):
            with self.subTest(behavior=behavior):
                # Preflight uses the normal protocol; change the external peer
                # only when its image endpoint is reached.
                original = self.device.upload
                def changed(request_id, image):
                    self.peer.behavior = behavior
                    return original(request_id, image)
                self.device.upload = changed
                try:
                    with self.assertRaises(usb.InspectionError): self.upload()
                finally:
                    self.device.upload = original
                    self.peer.behavior = "normal"

    def test_verified_source_stages_exact_candidate_without_activation_or_usb(self):
        result = self.stage()
        candidate, image = staging.candidate_image(self.root)
        self.assertEqual(result["state"], "staged")
        self.assertEqual(result["candidate_elf_sha256"], candidate["elf_sha256"])
        self.assertEqual(self.device.image, image)
        self.assertFalse(result["activation_supported"])
        self.assertEqual([operation for operation, _ in self.device.commands], [usb.OTA_STAGE])
        self.assertEqual(list(self.private.iterdir()), [])

    def test_lost_stage_reply_never_repeats_mutation_or_claims_success(self):
        self.device.drop_stage = True
        with self.assertRaises(usb.InspectionError):
            self.stage()
        self.assertEqual(len(self.device.commands), 1)
        self.assertEqual(list(self.private.iterdir()), [])

    def test_lost_status_reply_keeps_source_alive_without_repeating_stage(self):
        self.device.drop_status = 1
        events = []
        result = staging.stage(self.client, self.root, "127.0.0.1", self.private,
                               sleep=lambda _: None, progress=events.append)
        self.assertEqual(result["state"], "staged")
        self.assertEqual(self.device.image, staging.candidate_image(self.root)[1])
        self.assertIn(dict(state="status_unavailable"), events)
        self.assertEqual([op for op, _ in self.device.commands], [usb.OTA_STAGE])
        self.assertEqual(list(self.private.iterdir()), [])

    def test_unreachable_status_expires_without_repeating_stage_or_claiming_success(self):
        self.device.drop_status = 1000
        now = [0.0]

        def advance(seconds):
            now[0] += seconds

        with self.assertRaisesRegex(usb.InspectionError, "deadline expired"):
            staging.stage(self.client, self.root, "127.0.0.1", self.private,
                          clock=lambda: now[0], sleep=advance)
        self.assertGreaterEqual(now[0], 200)
        self.assertEqual([op for op, _ in self.device.commands], [usb.OTA_STAGE])
        self.assertIsNone(self.device.image)
        self.assertEqual(list(self.private.iterdir()), [])

    def test_changed_boot_during_polling_cannot_confirm_staging(self):
        self.device.change_boot = True
        with self.assertRaises(usb.InspectionError):
            self.stage()
        self.assertEqual(len(self.device.commands), 1)

    def test_source_failure_does_not_turn_acceptance_into_staging_success(self):
        self.device.fail_transfer = True
        with self.assertRaisesRegex(usb.InspectionError, "did not complete"):
            self.stage()
        self.assertEqual(len(self.device.commands), 1)

    def test_incompatible_bundle_is_rejected_before_source_or_mutation(self):
        self.device.info["contract"]["storage_abi"] += 1
        with self.assertRaises(usb.PeerMismatch):
            self.stage()
        self.assertEqual(self.device.commands, [])
        self.assertEqual(list(self.private.iterdir()), [])

    def test_malformed_progress_cannot_escape_as_an_update_result(self):
        self.device.malformed = True
        with self.assertRaises(usb.InspectionError):
            self.client.ota(usb.OTA_STATUS)

    def source_connection(self, source, name=None, certificate=None):
        trust = certificate or source.certificate.decode("ascii")
        owner = dict(certificate=trust, server_name=name or "update-" + source.request_id + ".local",
                     certificate_sha256=hashlib.sha256(ssl.PEM_cert_to_DER_cert(trust)).hexdigest())
        return network.VerifiedConnection("127.0.0.1", source.port, owner)

    def test_source_requires_exact_bearer_and_path_then_serves_only_once(self):
        _, image = staging.candidate_image(self.root)
        with staging.ImageSource(image, "127.0.0.1", "33" * 16, self.private) as source:
            for path, token in (("/application.bin", "bad"), ("/private-file", source.token),
                                ("/application.bin", source.token + "0")):
                with closing(self.source_connection(source)) as connection:
                    connection.request("GET", path, headers={"Authorization": "Bearer " + token})
                    self.assertEqual(connection.getresponse().status, 403)
            with closing(self.source_connection(source)) as connection:
                connection.request("GET", "/application.bin", headers={"Authorization": "Bearer " + source.token})
                response = connection.getresponse()
                self.assertEqual(response.status, 200)
                self.assertEqual(response.read(), image)
            with closing(self.source_connection(source)) as connection:
                connection.request("GET", "/application.bin", headers={"Authorization": "Bearer " + source.token})
                self.assertEqual(connection.getresponse().status, 403)

    def test_source_tls_rejects_wrong_name_or_untrusted_certificate_before_get(self):
        _, image = staging.candidate_image(self.root)
        with staging.ImageSource(image, "127.0.0.1", "33" * 16, self.private) as source:
            for connection in (self.source_connection(source, name="wrong.example"),
                               self.source_connection(source, certificate=self.owner["certificate"])):
                with closing(connection), self.assertRaises(ssl.SSLCertVerificationError):
                    connection.connect()
            self.assertEqual(source.requests, 0)
            self.assertFalse(source.claimed)

    def test_authenticated_reader_can_pause_for_flash_work_and_receive_complete_image(self):
        image = bytes(range(256)) * (3 * 1024 * 1024 // 256)
        with staging.ImageSource(image, "127.0.0.1", "33" * 16, self.private) as source:
            context = ssl.create_default_context(cadata=source.certificate.decode("ascii"))
            with socket.socket() as raw:
                # A small receive window makes the real TLS source encounter
                # backpressure while the reader models a flash-operation pause.
                raw.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
                raw.settimeout(30)
                raw.connect(("127.0.0.1", source.port))
                with context.wrap_socket(raw, server_hostname="update-" + source.request_id + ".local") as connection:
                    connection.sendall(("GET /application.bin HTTP/1.1\r\nHost: source\r\n"
                                        "Authorization: Bearer " + source.token + "\r\nConnection: close\r\n\r\n").encode("ascii"))
                    response = http.client.HTTPResponse(connection)
                    response.begin()
                    self.assertEqual(response.status, 200)
                    time.sleep(6)
                    connection.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024 * 1024)
                    self.assertEqual(response.read(), image)

    def test_plaintext_client_cannot_obtain_the_image(self):
        _, image = staging.candidate_image(self.root)
        with staging.ImageSource(image, "127.0.0.1", "33" * 16, self.private) as source:
            with closing(http.client.HTTPConnection("127.0.0.1", source.port, timeout=2)) as connection:
                with self.assertRaises((OSError, http.client.HTTPException)):
                    connection.request("GET", "/application.bin")
                    connection.getresponse()
            self.assertEqual(source.requests, 0)

    def test_expired_source_certificate_is_rejected_before_request(self):
        _, image = staging.candidate_image(self.root)
        source = staging.ImageSource(image, "127.0.0.1", "33" * 16, self.private)
        source.certificate, source.key = staging.source_certificate(source.request_id,
            now=datetime.now(timezone.utc) - timedelta(hours=2))
        with source, closing(self.source_connection(source)) as connection:
            with self.assertRaises(ssl.SSLCertVerificationError):
                connection.connect()
            self.assertEqual(source.requests, 0)

    def test_invalid_candidate_never_contacts_monitor(self):
        with self.assertRaises((OSError, ValueError)):
            staging.stage(self.client, self.private / "missing", "127.0.0.1", self.private)
        self.assertEqual(self.peer.requests, [])


if __name__ == "__main__":
    unittest.main()
