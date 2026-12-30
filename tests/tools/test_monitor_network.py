"""Real TLS/HTTP peers with fictional certificates; no device or household access."""
import copy
from datetime import datetime, timedelta, timezone
import http.server
import json
from pathlib import Path
import socket
import ssl
import struct
import sys
import tempfile
import threading
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import monitor_network as network
import monitor_usb as usb
import setup_monitor as setup
from test_monitor_usb import INFO, METADATA, PIXELS, OBSERVATION


class Peer:
    """External TLS/HTTP device peer; production connection/client remain real."""
    def __init__(self, device, owner, behavior="normal", calibration=None, ota=None, observation=None):
        self.device, self.owner, self.behavior = device, owner, behavior
        self.calibration = calibration
        self.ota = ota
        self.observation = observation
        self.requests = []
        self.temporary = tempfile.TemporaryDirectory()
        root = Path(self.temporary.name)
        cert, key = root / "cert.pem", root / "key.pem"
        cert.write_text(device["certificate"])
        key.write_text(device["private_key"])
        peer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, *_):
                pass

            def do_POST(self):
                if self.path == network.UPLOAD_PATH:
                    return self.do_upload()
                raw = self.rfile.read(int(self.headers["Content-Length"]))
                packet = usb.decode(raw.lstrip(b"\0")[:-1])
                peer.requests.append(packet.operation)
                authorized = self.headers.get("Authorization") == "Bearer " + owner["access_token"]
                if not authorized or peer.behavior == "unauthorized":
                    self.send_response(401); self.send_header("Content-Length", "0"); self.end_headers()
                    return
                if peer.behavior == "unavailable":
                    self.send_response(503); self.send_header("Content-Length", "0"); self.end_headers()
                    return
                self.assert_request(packet)
                if packet.operation == usb.INFO:
                    info = dict(copy.deepcopy(INFO), logical_id=owner["logical_id"])
                    if peer.observation is not None: info["recognition"] = {"protocol":1}
                    if peer.calibration is not None:
                        info["calibration"] = dict(state="uncalibrated", revision=0)
                        if hasattr(peer.calibration, "inspect_info"):
                            info.update(peer.calibration.inspect_info())
                    if peer.ota is not None:
                        info.update(peer.ota.inspect_info() if hasattr(peer.ota, "inspect_info") else peer.ota.info)
                        info["ota"] = dict(protocol=1, staging=True, activation=peer.ota.state["activation_supported"],
                                           upload=peer.ota.supports_upload)
                    if peer.behavior == "wrong_identity": info["logical_id"] = "22" * 16
                    if peer.behavior == "wrong_profile": info["contract"]["hardware_profile"] = "fictional-other-profile"
                    body = usb.encode(usb.Packet(usb.RESPONSE, usb.INFO, 0, packet.request_id, json.dumps(info).encode()))
                elif packet.operation == usb.OBSERVATION and peer.observation is not None:
                    body = usb.encode(usb.Packet(usb.RESPONSE, packet.operation, 0, packet.request_id,
                                                json.dumps(peer.observation).encode()))
                elif usb.CAL_STATUS <= packet.operation <= usb.CAL_SAVED and peer.calibration is not None:
                    reply = peer.calibration.handle(packet.operation, packet.payload)
                    if reply is None:
                        self.close_connection = True
                        return
                    body = usb.encode(usb.Packet(usb.RESPONSE, packet.operation, 0, packet.request_id, json.dumps(reply).encode()))
                elif usb.OTA_STATUS <= packet.operation <= usb.OTA_STAGE_UPLOAD and peer.ota is not None:
                    reply = peer.ota.handle(packet.operation, packet.payload)
                    if reply is None:
                        self.close_connection = True
                        return
                    body = usb.encode(usb.Packet(usb.RESPONSE, packet.operation, 0, packet.request_id, json.dumps(reply).encode()))
                else:
                    metadata, pixels = peer.calibration.capture() if hasattr(peer.calibration, "capture") else (METADATA, PIXELS)
                    body = usb.encode(usb.Packet(usb.RESPONSE, usb.IMAGE, 0, packet.request_id, json.dumps(metadata).encode()))
                    for offset in range(0, len(pixels), 1024):
                        body += usb.encode(usb.Packet(usb.DATA, usb.IMAGE, 0, packet.request_id,
                                                       struct.pack("<I", offset) + pixels[offset:offset + 1024]))
                    crc = zlib.crc32(pixels) ^ int(peer.behavior == "wrong_crc")
                    body += usb.encode(usb.Packet(usb.END, usb.IMAGE, 0, packet.request_id, struct.pack("<I", crc)))
                    if peer.behavior == "truncated_image": body = body[:len(body) // 2]
                if peer.behavior == "malformed": body = b"malformed\0" + body
                if (peer.behavior == "trailing" or
                    (peer.behavior == "trailing_calibration_mutation" and usb.CAL_CAMERA <= packet.operation <= usb.CAL_SAVE)):
                    body += b"unframed-trailing-data"
                self.send_response(200)
                self.send_header("Content-Type", "text/plain" if peer.behavior == "wrong_media" else "application/octet-stream")
                size = len(body) + (10 if peer.behavior == "truncated_http" else 0)
                self.send_header("Content-Length", str(200000 if peer.behavior == "oversized" else size))
                self.send_header("Connection", "close")
                self.end_headers()
                try:
                    for offset in range(0, len(body), 997):
                        self.wfile.write(body[offset:offset + 997])
                    self.wfile.flush()
                except (OSError, ssl.SSLError):
                    pass
                self.close_connection = True

            def do_upload(self):
                peer.requests.append("upload")
                authorized = self.headers.get("Authorization") == "Bearer " + owner["access_token"]
                if not authorized or peer.behavior == "unauthorized" or peer.ota is None:
                    self.send_response(401); self.send_header("Content-Length", "0"); self.end_headers()
                    self.close_connection = True
                    return
                assert self.headers["Content-Type"] == "application/octet-stream"
                assert self.headers["Host"] == owner["server_name"]
                assert self.headers.get("Transfer-Encoding") is None
                length = int(self.headers["Content-Length"])
                assert 288 <= length <= 3 * 1024 * 1024
                self.connection.settimeout(5)
                raw = self.rfile.read(length)
                reply = peer.ota.upload(self.headers["X-OTA-Request"], raw)
                if reply is None:
                    self.close_connection = True
                    return
                body = json.dumps(reply).encode()
                if peer.behavior == "trailing": body += b"trailing"
                self.send_response(200)
                self.send_header("Content-Type", "text/plain" if peer.behavior == "wrong_media" else "application/json")
                chunked = peer.behavior not in ("upload_content_length", "truncated_http")
                if chunked:
                    self.send_header("Transfer-Encoding", "chunked")
                else:
                    self.send_header("Content-Length", str(len(body) + (10 if peer.behavior == "truncated_http" else 0)))
                self.send_header("Connection", "close")
                self.end_headers()
                if chunked:
                    for offset in range(0, len(body), 97):
                        piece = body[offset:offset+97]
                        self.wfile.write(f"{len(piece):x}\r\n".encode() + piece + b"\r\n")
                    self.wfile.write(b"0\r\n\r\n")
                else:
                    self.wfile.write(body)
                self.wfile.flush(); self.close_connection = True

            def assert_request(self, packet):
                assert self.path == network.PATH and packet.kind == usb.REQUEST
                assert (packet.payload == b"" or (peer.calibration is not None and usb.CAL_STATUS <= packet.operation <= usb.CAL_SAVED) or
                        (peer.ota is not None and usb.OTA_STATUS <= packet.operation <= usb.OTA_STAGE_UPLOAD))
                assert self.headers["Content-Type"] == "application/octet-stream"
                assert self.headers["Host"] == owner["server_name"]

        class Server(http.server.ThreadingHTTPServer):
            def handle_error(self, *_):
                pass

        self.server = Server(("127.0.0.1", 0), Handler)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        self.server.socket = context.wrap_socket(self.server.socket, server_side=True)
        self.port = self.server.server_port
        self.thread = threading.Thread(target=self.server.serve_forever, kwargs={"poll_interval": 0.01}, daemon=True)
        self.thread.start()

    def close(self):
        self.server.shutdown(); self.server.server_close(); self.thread.join()
        self.temporary.cleanup()


class NetworkTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.device, cls.owner = setup.make_pairing("11" * 16, usb.PROFILE)
        cls.owner.update(state="confirmed", revision=1)

    def peer(self, behavior="normal", device=None, owner=None):
        peer = Peer(device or self.device, owner or self.owner, behavior)
        self.addCleanup(peer.close)
        return peer

    def client(self, peer, owner=None, expected_elf=None):
        connection = network.Connection("127.0.0.1", owner or self.owner, peer.port)
        self.addCleanup(connection.close)
        return usb.Client(connection, usb.PROFILE, expected_elf, timeout_s=20)

    def test_real_tls_uses_saved_dns_identity_while_routing_by_address(self):
        peer = self.peer()
        result = self.client(peer).inspect()
        self.assertEqual(result["logical_id"], self.owner["logical_id"])

    def test_complete_fragmented_image_uses_shared_provenance_and_crc_validation(self):
        peer = self.peer()
        metadata, pixels = self.client(peer).capture()
        self.assertEqual(pixels, PIXELS)
        self.assertEqual(metadata["coordinates"], "native-sensor")
        self.assertGreater(metadata["request_elapsed_us"], 0)
        self.assertEqual(peer.requests, [usb.INFO, usb.IMAGE])

    def test_panel_observation_traverses_real_authenticated_tls_without_image_transfer(self):
        peer = Peer(self.device, self.owner, observation=copy.deepcopy(OBSERVATION))
        self.addCleanup(peer.close)
        value = self.client(peer).observation()
        self.assertEqual(value["state"], "pressure_fault")
        self.assertEqual(value["last_confirmed"]["state"], "pressure_fault")
        self.assertEqual(peer.requests, [usb.INFO, usb.OBSERVATION])

    def test_trailing_observation_bytes_are_not_accepted(self):
        peer = Peer(self.device, self.owner, behavior="trailing", observation=copy.deepcopy(OBSERVATION))
        self.addCleanup(peer.close)
        with self.assertRaises(usb.InspectionError):
            self.client(peer).observation()

    def test_owner_token_rejection_is_clear(self):
        with self.assertRaisesRegex(usb.InspectionError, "access rejected"):
            self.client(self.peer("unauthorized")).inspect()

    def test_unpaired_or_unavailable_service_is_clear(self):
        with self.assertRaisesRegex(usb.InspectionError, "unavailable"):
            self.client(self.peer("unavailable")).inspect()

    def test_untrusted_server_certificate_never_receives_an_owner_request(self):
        device, _ = setup.make_pairing("22" * 16, usb.PROFILE)
        peer = self.peer(device=device)
        with self.assertRaisesRegex(usb.InspectionError, "verification failed"):
            self.client(peer).inspect()
        self.assertEqual(peer.requests, [])

    def test_trusted_certificate_for_wrong_hostname_is_rejected(self):
        device, owner = setup.make_pairing("22" * 16, usb.PROFILE)
        owner.update(logical_id=self.owner["logical_id"], server_name=self.owner["server_name"], state="confirmed")
        peer = self.peer(device=device, owner=owner)
        with self.assertRaisesRegex(usb.InspectionError, "verification failed"):
            self.client(peer, owner).inspect()
        self.assertEqual(peer.requests, [])

    def test_exact_certificate_fingerprint_is_checked_before_sending_owner_token(self):
        peer = self.peer()
        with self.assertRaises(usb.PeerMismatch):
            self.client(peer, dict(self.owner, certificate_sha256="0" * 64)).inspect()
        self.assertEqual(peer.requests, [])

    def test_expired_certificate_requires_clock_or_pairing_correction(self):
        device, owner = setup.make_pairing("11" * 16, usb.PROFILE,
                                          now=datetime.now(timezone.utc) - timedelta(days=4000))
        owner.update(state="confirmed")
        peer = self.peer(device=device, owner=owner)
        with self.assertRaisesRegex(usb.InspectionError, "verification failed"):
            self.client(peer, owner).inspect()
        self.assertEqual(peer.requests, [])

    def test_wrong_logical_identity_is_not_accepted_as_the_paired_monitor(self):
        with self.assertRaises(usb.PeerMismatch):
            self.client(self.peer("wrong_identity")).capture()

    def test_wrong_profile_is_rejected_before_image_request(self):
        peer = self.peer("wrong_profile")
        with self.assertRaises(usb.PeerMismatch): self.client(peer).capture()
        self.assertEqual(peer.requests, [usb.INFO])

    def test_wrong_build_is_rejected_before_image_request(self):
        peer = self.peer()
        with self.assertRaises(usb.PeerMismatch): self.client(peer, expected_elf="b" * 64).capture()
        self.assertEqual(peer.requests, [usb.INFO])

    def test_incomplete_image_and_bad_crc_never_escape_capture(self):
        for behavior in ("truncated_image", "wrong_crc"):
            with self.subTest(behavior=behavior), self.assertRaises(usb.InspectionError):
                self.client(self.peer(behavior)).capture()

    def test_bad_http_framing_media_bounds_and_protocol_noise_are_rejected(self):
        for behavior in ("truncated_http", "wrong_media", "oversized", "malformed", "trailing"):
            with self.subTest(behavior=behavior), self.assertRaises(usb.InspectionError):
                self.client(self.peer(behavior)).inspect()

    def test_reconnect_after_interrupted_image_preserves_trust(self):
        peer = self.peer("truncated_image")
        with self.assertRaises(usb.InspectionError): self.client(peer).capture()
        peer.behavior = "normal"
        self.assertEqual(self.client(peer).capture()[1], PIXELS)

    def test_changed_route_does_not_change_saved_identity_or_trust(self):
        one, two = self.peer(), self.peer()
        self.assertNotEqual(one.port, two.port)
        self.assertEqual(self.client(one).inspect()["logical_id"], self.client(two).inspect()["logical_id"])

    def test_remote_settings_mutation_is_rejected_before_connection(self):
        peer = self.peer()
        with self.assertRaisesRegex(usb.InspectionError, "bounded"):
            self.client(peer).save_settings(1, 0, None)
        self.assertEqual(peer.requests, [])

    def test_pending_or_corrupted_owner_file_is_rejected_without_revealing_secrets(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "owner.json"
            for change in (dict(state="pending"), dict(certificate_sha256="0" * 64), dict(version=2)):
                owner = dict(self.owner, **change)
                path.write_text(json.dumps(owner))
                with self.assertRaises(usb.InspectionError) as caught: network.load_trust(path)
                self.assertNotIn(owner["access_token"], str(caught.exception))
            path.write_text(json.dumps(self.owner))
            self.assertEqual(network.load_trust(path), self.owner)

    def test_invalid_owner_shape_and_non_numeric_route_fail_before_network_access(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "owner.json"
            for value in ([], None, dict(self.owner, certificate=123)):
                path.write_text(json.dumps(value))
                with self.assertRaises(usb.InspectionError): network.load_trust(path)
        with self.assertRaisesRegex(usb.InspectionError, "IPv4"):
            network.Connection("fictional.invalid", self.owner)


if __name__ == "__main__":
    unittest.main()
