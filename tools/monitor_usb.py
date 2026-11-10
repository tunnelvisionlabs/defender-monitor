"""Explicit-target, read-only USB inspection and private camera capture."""

import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import re
import secrets
import struct
import sys
import time
import zlib

VERSION = 1
MAX_PAYLOAD = 3072
MAX_WIRE = 3104
PROFILE = "xiao-esp32s3-sense-ov3660-round-display"
REQUEST, RESPONSE, DATA, END, LOG = range(1, 6)
INFO, IMAGE = 1, 2
HEADER = struct.Struct("<4sBBBBIH")
IMAGE_BYTES = 320 * 240 * 2


class InspectionError(ValueError):
    """The selected peer or transfer could not be verified."""


class MalformedFrame(InspectionError):
    pass


class PeerMismatch(InspectionError):
    """A responding monitor contradicts the selected protocol/profile/build."""


@dataclass(frozen=True)
class Packet:
    kind: int
    operation: int
    status: int
    request_id: int
    payload: bytes = b""


def encode(packet):
    if len(packet.payload) > MAX_PAYLOAD:
        raise InspectionError("Payload exceeds protocol limit")
    raw = HEADER.pack(b"DM17", VERSION, packet.kind, packet.operation,
                      packet.status, packet.request_id, len(packet.payload)) + packet.payload
    raw += struct.pack("<I", zlib.crc32(raw))
    output = bytearray(b"\0")
    code_index, code = 0, 1
    for byte in raw:
        if byte == 0:
            output[code_index] = code
            code_index = len(output)
            output.append(0)
            code = 1
        else:
            output.append(byte)
            code += 1
            if code == 255:
                output[code_index] = code
                code_index = len(output)
                output.append(0)
                code = 1
    output[code_index] = code
    output.append(0)
    return bytes(output)


def decode(wire):
    if not 0 < len(wire) < MAX_WIRE:
        raise MalformedFrame("Invalid wire size")
    raw = bytearray()
    index = 0
    while index < len(wire):
        code = wire[index]
        index += 1
        if code == 0 or index + code - 1 > len(wire):
            raise MalformedFrame("Truncated COBS block")
        block = wire[index:index + code - 1]
        if 0 in block:
            raise MalformedFrame("Zero inside COBS block")
        raw.extend(block)
        index += code - 1
        if code != 255 and index < len(wire):
            raw.append(0)
    if len(raw) < 18 or len(raw) > MAX_PAYLOAD + 18:
        raise MalformedFrame("Invalid decoded size")
    magic, version, kind, operation, status, request_id, size = HEADER.unpack_from(raw)
    if magic != b"DM17" or size > MAX_PAYLOAD or len(raw) != size + 18:
        raise MalformedFrame("Invalid header or length")
    if zlib.crc32(raw[:-4]) != struct.unpack_from("<I", raw, len(raw) - 4)[0]:
        raise MalformedFrame("CRC mismatch")
    if version != VERSION:
        raise PeerMismatch("Unsupported device protocol version: " + str(version))
    return Packet(kind, operation, status, request_id, bytes(raw[14:-4]))


class FrameReader:
    """Bounded resynchronization; diagnostic/boot noise cannot grow storage."""

    def __init__(self):
        self.buffer = bytearray()
        self.discard = False

    def feed(self, incoming):
        packets = []
        for byte in incoming:
            if byte == 0:
                if self.buffer and not self.discard:
                    try:
                        packets.append(decode(self.buffer))
                    except MalformedFrame:
                        pass
                self.buffer.clear()
                self.discard = False
            elif not self.discard:
                if len(self.buffer) >= MAX_WIRE - 1:
                    self.buffer.clear()
                    self.discard = True
                else:
                    self.buffer.append(byte)
        return packets


class Client:
    """One serialized request at a time on an already-open serial boundary.

    Does not reset/provision/flash the peer. Reads are bounded by transport's
    short timeout and an overall deadline. Every image request inspects the
    selected profile/build first. A disconnect requires a fresh Client/open;
    partial images never escape capture().
    """

    def __init__(self, serial_port, profile, expected_elf=None, clock=time.monotonic, timeout_s=15):
        if profile != PROFILE:
            raise InspectionError("Unsupported selected hardware profile")
        self.port, self.profile, self.expected_elf, self.clock = serial_port, profile, expected_elf, clock
        if not 0 < timeout_s <= 15:
            raise InspectionError("Request timeout must be between zero and 15 seconds")
        self.timeout_s = timeout_s
        self.reader = FrameReader()
        self.pending = []
        self.request_id = secrets.randbelow(0xFFFFFFFE) + 1

    def _start(self, operation, payload=b""):
        deadline = self.clock() + self.timeout_s
        self.request_id = self.request_id % 0xFFFFFFFF + 1
        self.pending.clear()
        # Leading delimiter also discards an interrupted previous request.
        request = b"\0" + encode(Packet(REQUEST, operation, 0, self.request_id, payload))
        try:
            if self.port.write(request) != len(request):
                raise InspectionError("Incomplete USB request write")
        except OSError as error:
            raise InspectionError("USB request failed; reconnect and retry") from error
        return deadline

    def _next(self, operation, deadline):
        while self.clock() < deadline:
            while self.pending:
                packet = self.pending.pop(0)
                if packet.kind == LOG or packet.request_id != self.request_id:
                    continue
                if packet.operation != operation:
                    raise InspectionError("Response operation does not match request")
                if packet.status != 0:
                    reasons = {1: "request rejected", 2: "device busy", 3: "camera/device not ready",
                               4: "new camera frame timed out"}
                    raise InspectionError(reasons.get(packet.status, "unknown device error"))
                return packet
            try:
                incoming = self.port.read(4096)
            except OSError as error:
                raise InspectionError("USB disconnected; reopen the selected port and retry") from error
            self.pending.extend(self.reader.feed(incoming))
        raise InspectionError("USB response timed out; reconnect and retry; no result confirmed")

    def inspect(self):
        deadline = self._start(INFO)
        packet = self._next(INFO, deadline)
        if packet.kind != RESPONSE:
            raise InspectionError("Expected device inspection response")
        try:
            info = json.loads(packet.payload)
            if (info["protocol"] != VERSION or info["project"] != "defender_monitor" or
                    info["contract"]["hardware_profile"] != self.profile or
                    info["version"] != info["contract"]["version"] or
                    not re.fullmatch(r"[0-9a-f]{64}", info["elf_sha256"])):
                raise PeerMismatch("Device profile, build, or protocol mismatch")
            if self.expected_elf is not None and info["elf_sha256"] != self.expected_elf:
                raise PeerMismatch("Running build differs from selected bundle")
            return info
        except (KeyError, TypeError, UnicodeError, json.JSONDecodeError) as error:
            raise InspectionError("Malformed device inspection metadata") from error

    def request(self, operation, payload=b""):
        """Serialized setup request. Caller must inspect target before mutation."""
        packet = self._next(operation, self._start(operation, payload))
        if packet.kind != RESPONSE:
            raise InspectionError("Expected setup response")
        return packet.payload

    def settings(self, bootstrap=False):
        return json.loads(self.request(4 if bootstrap else 3))

    def save_settings(self, kind, revision, value):
        raw = json.dumps(dict(version=1, expected_revision=revision, value=value),
                         separators=(",", ":"), ensure_ascii=True).encode()
        if kind not in (1, 2, 3) or len(raw) > 8192:
            raise InspectionError("Settings kind or encoded length is unsupported")
        self.request(5, struct.pack("<BII", kind, len(raw), zlib.crc32(raw)))
        for offset in range(0, len(raw), 1024):
            self.request(6, struct.pack("<I", offset) + raw[offset:offset + 1024])
        return json.loads(self.request(7))

    def capture(self):
        info = self.inspect()
        deadline = self._start(IMAGE)
        response = self._next(IMAGE, deadline)
        if response.kind != RESPONSE:
            raise InspectionError("Expected image metadata before data")
        try:
            metadata = json.loads(response.payload)
            if (metadata["bytes"] != IMAGE_BYTES or metadata["width"] != 320 or
                    metadata["height"] != 240 or metadata["format"] != "rgb565-msb" or
                    metadata["coordinates"] != "native-sensor" or
                    metadata["sequence"] <= info["capture"]["frames"] or
                    metadata["boot_id"] != info["boot_id"] or metadata["source_us"] <= 0 or
                    not metadata["source_us"] <= metadata["delivered_us"] <= metadata["transfer_started_us"] or
                    metadata["transfer_started_us"] - metadata["source_us"] > 1_000_000):
                raise InspectionError("Invalid, incompatible, stale, or restarted image source")
        except (KeyError, TypeError, UnicodeError, json.JSONDecodeError) as error:
            raise InspectionError("Malformed image metadata") from error
        pixels = bytearray()
        while True:
            packet = self._next(IMAGE, deadline)
            if packet.kind == END:
                if (len(pixels) != IMAGE_BYTES or len(packet.payload) != 4 or
                        struct.unpack("<I", packet.payload)[0] != zlib.crc32(pixels)):
                    raise InspectionError("Incomplete image or final CRC mismatch")
                return dict(metadata, build_elf_sha256=info["elf_sha256"]), bytes(pixels)
            if packet.kind != DATA or not 4 < len(packet.payload) <= 1028:
                raise InspectionError("Invalid image chunk")
            offset = struct.unpack_from("<I", packet.payload)[0]
            if offset != len(pixels) or len(pixels) + len(packet.payload) - 4 > IMAGE_BYTES:
                raise InspectionError("Missing, duplicated, or oversized image chunk")
            pixels.extend(packet.payload[4:])


def png_bytes(pixels):
    if len(pixels) != IMAGE_BYTES:
        raise InspectionError("Invalid RGB565 image length")
    rows = bytearray()
    for y in range(240):
        rows.append(0)  # PNG filter: none. Preserve native sensor axes.
        for x in range(320):
            offset = (y * 320 + x) * 2
            rgb = pixels[offset] << 8 | pixels[offset + 1]
            rows.extend(((rgb >> 11) * 255 // 31, ((rgb >> 5) & 63) * 255 // 63,
                         (rgb & 31) * 255 // 31))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 320, 240, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def save_capture(output, metadata, pixels):
    """Save only a completely verified capture, without replacing existing files."""
    output = Path(output)
    if output.suffix.lower() != ".png":
        raise InspectionError("Choose an explicit .png output path")
    files = [(output, png_bytes(pixels)), (output.with_suffix(".rgb565"), pixels),
             (output.with_suffix(".json"), (json.dumps(metadata, indent=2) + "\n").encode())]
    if any(path.exists() for path, _ in files):
        raise InspectionError("Capture output already exists; choose another name")
    output.parent.mkdir(parents=True, exist_ok=True)
    created = []
    try:
        for path, data in files:
            with path.open("xb") as stream:
                created.append(path)
                stream.write(data)
    except OSError:
        for path in created:
            path.unlink(missing_ok=True)
        raise


def open_port(port):
    import serial
    if serial.VERSION != "3.5":
        raise InspectionError("Use pyserial==3.5 from tools/requirements.txt")
    connection = serial.Serial()
    connection.port, connection.baudrate = port, 115200
    connection.timeout, connection.write_timeout = 0.1, 1
    connection.dtr = connection.rts = False
    connection.open()
    return connection


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--profile", required=True, choices=[PROFILE])
    parser.add_argument("--bundle", type=Path, help="Require this verified bundle's exact running build")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("inspect")
    image = commands.add_parser("image")
    image.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        expected_elf = None
        if args.bundle is not None:
            try:
                from firmware_bundle import verify_bundle
            except ModuleNotFoundError:
                from bundle_tool import verify_bundle
            manifest = verify_bundle(args.bundle)
            if manifest["build"]["contract"]["hardware_profile"] != args.profile:
                raise InspectionError("Selected bundle/profile mismatch")
            expected_elf = manifest["build"]["elf_sha256"]
        with open_port(args.port) as port:
            client = Client(port, args.profile, expected_elf)
            if args.command == "inspect":
                print(json.dumps(client.inspect(), indent=2))
            else:
                metadata, pixels = client.capture()
                save_capture(args.output, metadata, pixels)
                print(json.dumps(dict(saved=str(args.output), **metadata), indent=2))
        return 0
    except (OSError, ValueError, KeyError, TypeError) as error:
        print("Inspection failed: " + str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
