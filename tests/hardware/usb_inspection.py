"""Opt-in read-only trials on an explicitly selected, already installed monitor.

No flashing, network access, reset, or automatic port selection. Results and
requested images are written only to the required owner-selected directory.
"""

import argparse
import json
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import monitor_usb as usb
from firmware_bundle import verify_bundle


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--profile", required=True, choices=[usb.PROFILE])
    parser.add_argument("--bundle", required=True, type=Path)
    parser.add_argument("--evidence", required=True, type=Path)
    args = parser.parse_args()
    manifest = verify_bundle(args.bundle)
    expected = manifest["build"]["elf_sha256"]
    args.evidence.mkdir(parents=True, exist_ok=False)
    results = dict(elf_sha256=expected, trials=[])

    def inspect(port):
        return usb.Client(port, args.profile, expected).inspect()

    def progress(before, after, name, elapsed):
        assert before["boot_id"] == after["boot_id"], "Unexpected device restart"
        frames = after["capture"]["frames"] - before["capture"]["frames"]
        rendered = after["preview"]["rendered"] - before["preview"]["rendered"]
        assert frames > 0 and rendered > 0, "Acquisition or preview did not progress"
        assert after["capture"]["failures"] == before["capture"]["failures"], "Capture failures"
        results["trials"].append(dict(name=name, passed=True, elapsed_s=elapsed,
                                      captures=frames, previews=rendered))

    with usb.open_port(args.port) as port:
        before = inspect(port)
        (args.evidence / "initial.json").write_text(json.dumps(before, indent=2), encoding="utf-8")
        start = time.monotonic()
        client = usb.Client(port, args.profile, expected)
        for number in range(3):
            metadata, pixels = client.capture()
            usb.save_capture(args.evidence / ("capture-" + str(number) + ".png"), metadata, pixels)
        after = inspect(port)
        progress(before, after, "three_complete_captures", time.monotonic() - start)

        before = after
        start = time.monotonic()
        # Corrupt CRC, an overlong frame, and a truncated frame are all followed
        # by a fresh leading delimiter from the production client.
        corrupt = bytearray(usb.encode(usb.Packet(usb.REQUEST, usb.INFO, 0, 123)))
        corrupt[-2] ^= 1
        port.write(b"\0" + corrupt)
        port.write(b"x" * (usb.MAX_WIRE + 100) + b"\0")
        port.write(b"\0\x10DM")
        time.sleep(1.2)
        after = inspect(port)
        progress(before, after, "malformed_oversized_and_truncated_recovery", time.monotonic() - start)

        before = after
        start = time.monotonic()
        port.write(b"\0" + usb.encode(usb.Packet(usb.REQUEST, usb.IMAGE, 0, 124)))
        time.sleep(3)
        queued = port.in_waiting
        port.reset_input_buffer()
        after = inspect(port)
        progress(before, after, "slow_reader_recovery", time.monotonic() - start)
        results["trials"][-1]["unread_host_bytes"] = queued
        # A new complete acquisition after abandonment proves the slot is reusable.
        metadata, pixels = usb.Client(port, args.profile, expected).capture()
        usb.save_capture(args.evidence / "after-slow-reader.png", metadata, pixels)

        before = inspect(port)
        port.write(b"\0" + usb.encode(usb.Packet(usb.REQUEST, usb.IMAGE, 0, 125)))
        reader, deadline = usb.FrameReader(), time.monotonic() + 8
        saw_data = False
        while time.monotonic() < deadline and not saw_data:
            saw_data = any(p.kind == usb.DATA and p.request_id == 125
                           for p in reader.feed(port.read(4096)))
        assert saw_data, "Could not interrupt an active image transfer"
    start = time.monotonic()
    time.sleep(1)
    with usb.open_port(args.port) as port:
        after = inspect(port)
        progress(before, after, "serial_close_reopen_during_transfer", time.monotonic() - start)
        metadata, pixels = usb.Client(port, args.profile, expected).capture()
        usb.save_capture(args.evidence / "after-reopen.png", metadata, pixels)
        (args.evidence / "final.json").write_text(json.dumps(inspect(port), indent=2), encoding="utf-8")

    (args.evidence / "results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
