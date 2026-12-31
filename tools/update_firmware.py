"""Activate a verified stage and verify fresh post-reboot health over paired HTTPS.

Activation is sent once. A private, durable intent receipt is written first so
read-only verification can be resumed after a lost reply or network outage.
"""

import argparse
import json
import os
from pathlib import Path
import re
import sys
import time

import monitor_network as network
import monitor_usb as usb
from setup_monitor import private_path, read_settings
from stage_firmware import candidate_image, stage


def load_receipt(path, private_root):
    value = read_settings(path, private_root)
    if (not isinstance(value, dict) or value.get("schema") != 1 or
            not isinstance(value.get("contract"), dict) or
            any(not isinstance(value.get(key), str) or not re.fullmatch(r"[0-9a-f]{" + str(size) + "}", value[key])
                for key, size in (("logical_id", 32), ("source_boot_id", 32), ("request_id", 32),
                                  ("previous_elf_sha256", 64), ("candidate_elf_sha256", 64))) or
            value["previous_elf_sha256"] == value["candidate_elf_sha256"]):
        raise ValueError("Invalid activation receipt")
    return value


def wait(device, receipt, clock=time.monotonic, sleep=time.sleep, timeout=120, progress=None):
    """Read only. Success needs exact build, new boot, native confirmation and
    two advancing fresh camera/display snapshots in that same authenticated boot.
    A rollback additionally identifies the rejected candidate in native metadata.
    """
    deadline, previous = clock() + timeout, None
    while clock() < deadline:
        try:
            status = device.ota(usb.OTA_STATUS)
            info = device.inspect()
            if status["logical_id"] != receipt["logical_id"] or info.get("logical_id") != receipt["logical_id"]:
                raise usb.PeerMismatch("Activation receipt belongs to another monitor")
            if info["boot_id"] != status["boot_id"] or info["elf_sha256"] != status["current_elf_sha256"]:
                previous = None
            elif info["boot_id"] == receipt["source_boot_id"]:
                previous = None
            else:
                current = info["elf_sha256"]
                if current == receipt["candidate_elf_sha256"]:
                    outcome = "confirmed"
                    if info["contract"] != receipt["contract"]:
                        raise usb.PeerMismatch("Running candidate contract differs from the activation receipt")
                elif current == receipt["previous_elf_sha256"]:
                    outcome = "rolled_back"
                else:
                    raise usb.PeerMismatch("An unexpected build is running; no activation outcome confirmed")
                selection = info.get("boot_selection", {})
                capture, preview = info.get("capture", {}), info.get("preview", {})
                valid = (status["accepted"] and status.get("healthy") is True and
                         status.get("boot_state") in ("confirmed", "rolled_back") and
                         selection.get("stable") is True and selection.get("ota_state") == "valid" and
                         selection.get("offset") == info.get("running_partition", {}).get("offset") and
                         capture.get("ready") is True and capture.get("controls_valid") is True and
                         type(capture.get("source_age_us")) is int and 0 <= capture["source_age_us"] <= 1000000 and
                         preview.get("ready") is True and preview.get("state") == 1 and
                         type(capture.get("frames")) is int and type(preview.get("rendered")) is int)
                if outcome == "rolled_back":
                    valid = valid and status.get("boot_state") == "rolled_back" and status.get("failed_elf_sha256") == receipt["candidate_elf_sha256"]
                if valid:
                    sample = (info["boot_id"], capture["frames"], preview["rendered"], info.get("uptime_us", 0))
                    if (previous is not None and sample[0] == previous[0] and sample[1] > previous[1] and
                            sample[2] > previous[2] and sample[3] > previous[3]):
                        return dict(outcome=outcome, elf_sha256=current, boot_id=sample[0],
                                    capture_frames=sample[1], display_frames=sample[2], health_reason=status["health_reason"])
                    previous = sample
                else:
                    previous = None
            if progress is not None:
                progress(dict(state=status["state"], boot_state=status.get("boot_state", "unsupported")))
        except usb.PeerMismatch:
            raise
        except (OSError, usb.InspectionError):
            # Neither unreachable nor stale evidence is success. Only reads are
            # retried; trust/identity mismatches above remain hard failures.
            previous = None
            if progress is not None:
                progress(dict(state="unreachable_or_unconfirmed"))
        sleep(1)
    return dict(outcome="unconfirmed", reason="No confirmed build with fresh local progress before the deadline")


def activate(device, root, receipt_path, private_root, clock=time.monotonic, sleep=time.sleep, progress=None, timeout=120):
    candidate, _ = candidate_image(root)
    status = device.ota(usb.OTA_STATUS)
    if (not status["accepted"] or status["state"] != "staged" or not status["activation_supported"] or
            status.get("healthy") is not True or candidate["contract"].get("boot_health") != 1 or
            status["candidate_elf_sha256"] != candidate["elf_sha256"] or status["size"] != candidate["size"]):
        raise usb.InspectionError("Selected bundle is not the current verified, activation-ready stage")
    if candidate["elf_sha256"] == status["current_elf_sha256"]:
        raise usb.InspectionError("Choose a different build so success and rollback can be distinguished")
    receipt = dict(schema=1, logical_id=status["logical_id"], source_boot_id=status["boot_id"],
                   request_id=status["request_id"], previous_elf_sha256=status["current_elf_sha256"],
                   candidate_elf_sha256=candidate["elf_sha256"], contract=candidate["contract"])
    path = private_path(receipt_path, private_root)
    path.parent.mkdir(parents=True, exist_ok=True)
    # Exclusive creation prevents silently replacing the evidence for an
    # uncertain earlier operation. No source bearer or owner secret is saved.
    with path.open("x", encoding="utf-8", newline="\n") as output:
        json.dump(receipt, output, indent=2)
        output.write("\n"); output.flush(); os.fsync(output.fileno())
    request = {key: status[key] for key in ("logical_id", "boot_id", "request_id", "candidate_elf_sha256")}
    request["expected_generation"] = status["generation"]
    try:
        result = device.ota(usb.OTA_ACTIVATE, request)
        if not result["accepted"]:
            raise usb.PeerMismatch("Activation rejected: " + result["reason"])
    except usb.PeerMismatch:
        raise
    except (OSError, usb.InspectionError):
        # A reboot can close the response after selection. Never resend.
        if progress is not None:
            progress(dict(state="activation_reply_unconfirmed"))
    return wait(device, receipt, clock=clock, sleep=sleep, progress=progress, timeout=timeout)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--address", required=True)
    parser.add_argument("--https-port", type=int, default=443)
    parser.add_argument("--profile", choices=[usb.PROFILE], required=True)
    parser.add_argument("--trust-file", type=Path, required=True)
    parser.add_argument("--private-root", type=Path, default=Path("local"))
    commands = parser.add_subparsers(dest="command", required=True)
    for name in ("activate", "update", "wait"):
        command = commands.add_parser(name)
        command.add_argument("--receipt", type=Path, required=True)
        if name != "wait":
            command.add_argument("--bundle", type=Path, required=True)
        if name == "update":
            command.add_argument("--serve-address", help="Explicit legacy pull bootstrap; omitted for outbound upload")
            command.add_argument("--serve-port", type=int, default=0)
    args = parser.parse_args(argv)
    try:
        owner = network.load_trust(private_path(args.trust_file, args.private_root))
        progress = lambda value: print(json.dumps(value), file=sys.stderr, flush=True)
        with network.Connection(args.address, owner, args.https_port) as connection:
            device = usb.Client(connection, args.profile)
            if args.command == "wait":
                result = wait(device, load_receipt(args.receipt, args.private_root), progress=progress)
            else:
                private_path(args.receipt, args.private_root)
                if args.receipt.exists():
                    raise ValueError("Receipt already exists; use wait to inspect that attempt")
                if args.command == "update":
                    stage(device, args.bundle, args.serve_address, args.private_root, args.serve_port, progress=progress)
                result = activate(device, args.bundle, args.receipt, args.private_root, progress=progress)
        print(json.dumps(result, indent=2))
        return 0 if result["outcome"] == "confirmed" else 2 if result["outcome"] == "rolled_back" else 1
    except (OSError, ValueError, KeyError, TypeError, KeyboardInterrupt) as error:
        print(json.dumps(dict(outcome="unconfirmed", reason=str(error) or "Interrupted by operator",
                              recovery="Use wait with the saved receipt; never repeat an uncertain activation.")), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
