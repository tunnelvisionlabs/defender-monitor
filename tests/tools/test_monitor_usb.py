import copy
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import monitor_usb as usb


INFO = dict(protocol=1, project="defender_monitor", version="test-version",
            elf_sha256="a" * 64, boot_id="11" * 16,
            contract=dict(hardware_profile=usb.PROFILE, version="test-version"),
            capture=dict(frames=2))
METADATA = dict(boot_id="11" * 16, sequence=3, source_us=1000, delivered_us=1100,
                transfer_started_us=1200, width=320, height=240, format="rgb565-msb",
                bytes=usb.IMAGE_BYTES, coordinates="native-sensor")
PIXELS = bytes.fromhex("f80007e0001f") * (usb.IMAGE_BYTES // 6)
PANEL_RESULT = dict(state="pressure_fault", sequence=3, source_us=1000, age_us=100,
                    window_start_us=1000, calibration_revision=1, camera_revision=1)
OBSERVATION = dict(protocol=1, boot_id="11"*16, validity="fresh", **PANEL_RESULT,
                   last_confirmed=copy.deepcopy(PANEL_RESULT), pf_calibrated=True,
                   known=[127,127,127], on=[115,113,0], uncertain=[0,0,0],
                   processed=3, confirmed_off=0, confirmed_pf=3, degraded=0,
                   last_process_us=100, max_process_us=200, workspace_bytes=76800)


class SerialPeer:
    """Shared serial boundary fake: fragmentation, EOF/errors, and controlled peers."""

    def __init__(self, info=None, metadata=None, behavior="normal"):
        self.info = copy.deepcopy(INFO if info is None else info)
        self.metadata = copy.deepcopy(METADATA if metadata is None else metadata)
        self.behavior = behavior
        self.incoming = bytearray()
        self.requests = []
        self.now = 0
        self.reader = usb.FrameReader()

    def clock(self):
        self.now += 0.001
        return self.now

    def enqueue(self, request, kind, data=b"", status=0, operation=None, request_id=None):
        packet = usb.Packet(kind, operation or request.operation, status,
                            request.request_id if request_id is None else request_id, data)
        self.incoming.extend(usb.encode(packet))

    def write(self, data):
        if self.behavior == "short_write":
            return 0
        for request in self.reader.feed(data):
            self.requests.append(request)
            if request.operation == usb.INFO:
                self.incoming.extend(b"raw boot diagnostic\0")
                self.enqueue(request, usb.LOG, b"not JSON", request_id=0)
                if self.behavior == "timeout":
                    continue
                if self.behavior == "wrong_operation":
                    self.enqueue(request, usb.RESPONSE, b"{}", operation=usb.IMAGE)
                else:
                    self.enqueue(request, usb.RESPONSE, json.dumps(self.info).encode())
            elif request.operation == usb.OBSERVATION:
                self.enqueue(request, usb.RESPONSE, json.dumps(self.metadata).encode())
            else:
                if self.behavior == "not_ready":
                    self.enqueue(request, usb.RESPONSE, status=3)
                    continue
                self.enqueue(request, usb.RESPONSE, json.dumps(self.metadata).encode())
                for offset in range(0, len(PIXELS), 1024):
                    actual_offset = offset + 1 if self.behavior == "wrong_offset" else offset
                    self.enqueue(request, usb.DATA,
                                 struct.pack("<I", actual_offset) + PIXELS[offset:offset + 1024])
                    if self.behavior in ("disconnect", "truncated"):
                        break
                if self.behavior not in ("disconnect", "truncated"):
                    crc = zlib.crc32(PIXELS) ^ (1 if self.behavior == "wrong_final_crc" else 0)
                    self.enqueue(request, usb.END, struct.pack("<I", crc))
        return len(data)

    def read(self, size):
        if not self.incoming:
            if self.behavior == "disconnect":
                raise OSError("fictional disconnected peer")
            self.now += 1
            return b""
        result = bytes(self.incoming[:min(size, 37)])
        del self.incoming[:len(result)]
        return result


class UsbInspectionTests(unittest.TestCase):
    def test_observation_keeps_historical_fault_distinct_from_unknown_current_input(self):
        value = dict(copy.deepcopy(OBSERVATION), validity="unreadable", state="unknown", sequence=4)
        peer = SerialPeer(info=dict(INFO, recognition={"protocol":1}), metadata=value)
        result = usb.Client(peer, usb.PROFILE, clock=peer.clock).observation()
        self.assertEqual(result["state"], "unknown")
        self.assertEqual(result["last_confirmed"]["state"], "pressure_fault")
        self.assertEqual([p.operation for p in peer.requests], [usb.INFO, usb.OBSERVATION])

    def test_observation_rejects_mismatched_freshness_provenance_and_masks(self):
        mutations = [dict(boot_id="22"*16), dict(validity="fresh",state="unknown"),
                     dict(validity="stale"), dict(age_us=1000001), dict(age_us=True),
                     dict(sequence=0), dict(window_start_us=1001), dict(calibration_revision=0),
                     dict(camera_revision=0), dict(on=[128,0,0]), dict(known=[True,0,0]),
                     dict(last_confirmed={}), dict(workspace_bytes=-1)]
        for mutation in mutations:
            with self.subTest(mutation=mutation):
                peer = SerialPeer(info=dict(INFO,recognition={"protocol":1}),metadata=dict(copy.deepcopy(OBSERVATION),**mutation))
                with self.assertRaises(usb.InspectionError):
                    usb.Client(peer,usb.PROFILE,clock=peer.clock).observation()

    def test_old_firmware_cannot_be_mistaken_for_a_recognition_source(self):
        peer = SerialPeer()
        with self.assertRaisesRegex(usb.InspectionError,"does not support"):
            usb.Client(peer,usb.PROFILE,clock=peer.clock).observation()
        self.assertEqual([p.operation for p in peer.requests],[usb.INFO])

    def test_camera_control_generation_mismatch_never_returns_an_image(self):
        info = copy.deepcopy(INFO)
        info["capture"]["controls_revision"] = 2
        metadata = dict(METADATA, camera_revision=1)
        client, _ = self.client(info=info, metadata=metadata)
        with self.assertRaisesRegex(usb.InspectionError, "settings changed"):
            client.capture()
        metadata["camera_revision"] = 2
        client, _ = self.client(info=info, metadata=metadata)
        self.assertEqual(client.capture()[1], PIXELS)

    def client(self, **kwargs):
        peer = SerialPeer(**kwargs)
        return usb.Client(peer, usb.PROFILE, clock=peer.clock), peer

    def test_request_matches_independent_wire_vector(self):
        golden = bytes.fromhex("08444d31370101010504030201010595313bbe00")
        self.assertEqual(usb.encode(usb.Packet(usb.REQUEST, usb.INFO, 0, 0x01020304)), golden)
        self.assertEqual(usb.decode(golden[:-1]), usb.Packet(usb.REQUEST, usb.INFO, 0, 0x01020304))

    def test_inspection_survives_fragmentation_and_separates_diagnostics(self):
        client, peer = self.client()
        self.assertEqual(client.inspect(), INFO)
        self.assertEqual([p.operation for p in peer.requests], [usb.INFO])

    def test_leading_response_delimiter_separates_raw_startup_output(self):
        reader = usb.FrameReader()
        expected = usb.Packet(usb.RESPONSE, usb.INFO, 0, 42, b"{}")
        wire = b"unframed startup text\r\n" + b"\0" + usb.encode(expected)
        self.assertEqual(reader.feed(wire), [expected])

    def test_wrong_selected_profile_fails_before_image_request(self):
        info = copy.deepcopy(INFO)
        info["contract"]["hardware_profile"] = "fictional-other-board"
        client, peer = self.client(info=info)
        with self.assertRaisesRegex(usb.InspectionError, "mismatch"):
            client.capture()
        self.assertEqual(len(peer.requests), 1)

    def test_selected_bundle_build_mismatch_is_rejected(self):
        client, _ = self.client()
        client.expected_elf = "b" * 64
        with self.assertRaisesRegex(usb.InspectionError, "differs"):
            client.inspect()

    def test_image_is_complete_bounded_and_tied_to_selected_build(self):
        client, peer = self.client()
        metadata, pixels = client.capture()
        self.assertEqual(pixels, PIXELS)
        self.assertEqual(metadata["build_elf_sha256"], INFO["elf_sha256"])
        self.assertEqual(metadata["source_us"], METADATA["source_us"])
        self.assertEqual([p.operation for p in peer.requests], [usb.INFO, usb.IMAGE])

    def test_oversized_image_metadata_is_rejected(self):
        metadata = dict(METADATA, bytes=usb.IMAGE_BYTES + 1)
        client, _ = self.client(metadata=metadata)
        with self.assertRaisesRegex(usb.InspectionError, "Invalid"):
            client.capture()

    def test_restart_during_image_request_is_rejected(self):
        client, _ = self.client(metadata=dict(METADATA, boot_id="22" * 16))
        with self.assertRaisesRegex(usb.InspectionError, "restarted"):
            client.capture()

    def test_old_source_is_not_made_fresh_by_transfer(self):
        client, _ = self.client(metadata=dict(METADATA, transfer_started_us=1_001_001))
        with self.assertRaisesRegex(usb.InspectionError, "stale"):
            client.capture()

    def test_replayed_acquisition_is_not_accepted_as_requested_image(self):
        client, _ = self.client(metadata=dict(METADATA, sequence=INFO["capture"]["frames"]))
        with self.assertRaisesRegex(usb.InspectionError, "Invalid"):
            client.capture()

    def test_missing_or_reordered_chunk_is_rejected(self):
        client, _ = self.client(behavior="wrong_offset")
        with self.assertRaisesRegex(usb.InspectionError, "chunk"):
            client.capture()

    def test_whole_image_crc_must_match(self):
        client, _ = self.client(behavior="wrong_final_crc")
        with self.assertRaisesRegex(usb.InspectionError, "CRC"):
            client.capture()

    def test_disconnect_discards_partial_result(self):
        client, _ = self.client(behavior="disconnect")
        with self.assertRaisesRegex(usb.InspectionError, "disconnected"):
            client.capture()

    def test_truncated_image_reaches_finite_timeout(self):
        client, peer = self.client(behavior="truncated")
        with self.assertRaisesRegex(usb.InspectionError, "timed out"):
            client.capture()
        self.assertLess(peer.now, 17)

    def test_unresponsive_peer_reaches_finite_timeout(self):
        client, peer = self.client(behavior="timeout")
        with self.assertRaisesRegex(usb.InspectionError, "timed out"):
            client.inspect()
        self.assertLess(peer.now, 17)

    def test_short_request_write_is_not_treated_as_success(self):
        client, _ = self.client(behavior="short_write")
        with self.assertRaisesRegex(usb.InspectionError, "Incomplete"):
            client.inspect()

    def test_not_ready_has_actionable_response(self):
        client, _ = self.client(behavior="not_ready")
        with self.assertRaisesRegex(usb.InspectionError, "not ready"):
            client.capture()

    def test_wrong_response_operation_is_rejected(self):
        client, _ = self.client(behavior="wrong_operation")
        with self.assertRaisesRegex(usb.InspectionError, "operation"):
            client.inspect()

    def test_oversized_noise_is_bounded_and_next_frame_resynchronizes(self):
        reader = usb.FrameReader()
        for _ in range(100):
            self.assertEqual(reader.feed(b"x" * 1000), [])
            self.assertLess(len(reader.buffer), usb.MAX_WIRE)
        expected = usb.Packet(usb.RESPONSE, usb.INFO, 0, 42, b"{}")
        self.assertEqual(reader.feed(b"\0" + usb.encode(expected)), [expected])

    def test_corrupt_crc_is_discarded_before_valid_response(self):
        reader = usb.FrameReader()
        expected = usb.Packet(usb.RESPONSE, usb.INFO, 0, 42, b"{}")
        corrupt = bytearray(usb.encode(expected))
        corrupt[-2] ^= 1
        self.assertEqual(reader.feed(corrupt + usb.encode(expected)), [expected])

    def test_unsupported_version_is_explicit(self):
        raw = usb.HEADER.pack(b"DM17", 2, usb.RESPONSE, usb.INFO, 0, 42, 0)
        raw += struct.pack("<I", zlib.crc32(raw))
        # Independent COBS encoding for this short test vector.
        wire = b"".join(bytes([len(part) + 1]) + part for part in raw.split(b"\0"))
        with self.assertRaisesRegex(usb.InspectionError, "version"):
            usb.decode(wire)

    def test_png_preserves_native_axes_and_known_rgb565_colors(self):
        png = usb.png_bytes(PIXELS)
        self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(struct.unpack(">II", png[16:24]), (320, 240))
        cursor, compressed = 8, bytearray()
        while cursor < len(png):
            size = struct.unpack_from(">I", png, cursor)[0]
            if png[cursor + 4:cursor + 8] == b"IDAT":
                compressed.extend(png[cursor + 8:cursor + 8 + size])
            cursor += size + 12
        rows = zlib.decompress(compressed)
        self.assertEqual(rows[:10], bytes.fromhex("00ff000000ff000000ff"))
        self.assertEqual(len(rows), 240 * (1 + 320 * 3))

    def test_private_capture_writes_raw_png_and_metadata_without_overwriting(self):
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "owner-selected.png"
            usb.save_capture(output, METADATA, PIXELS)
            self.assertEqual(output.with_suffix(".rgb565").read_bytes(), PIXELS)
            self.assertEqual(json.loads(output.with_suffix(".json").read_text()), METADATA)
            before = output.read_bytes()
            with self.assertRaisesRegex(usb.InspectionError, "already exists"):
                usb.save_capture(output, METADATA, PIXELS)
            self.assertEqual(output.read_bytes(), before)


if __name__ == "__main__":
    unittest.main()
