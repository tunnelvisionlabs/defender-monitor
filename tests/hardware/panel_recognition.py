"""Opt-in read-only panel recognition trial; all evidence stays private."""

import argparse
import json
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import firmware_bundle
import monitor_network as network
import monitor_usb as usb
from setup_monitor import private_path


def trial(client, expected_state, evidence, seconds=60, clock=time.monotonic, sleep=time.sleep):
    """The caller independently labels a stable real panel; never operate it.

    Images are adjacent diagnostic captures, not asserted to be the same frame
    as the sampled observation. No controlled input is sent to the monitor.
    """
    evidence.mkdir(parents=True, exist_ok=False)
    samples = []
    result = dict(passed=False, input_kind="actual_panel", expected_state=expected_state)
    try:
        before = client.calibration(usb.CAL_SAVED)
        (evidence / "saved-before.json").write_text(json.dumps(before, indent=2))
        if before.get("confirmed") is not True or before.get("applied") is not True:
            raise usb.InspectionError("A confirmed applied saved profile is required")
        info = client.inspect()
        (evidence / "info-before.json").write_text(json.dumps(info, indent=2))
        metadata, pixels = client.capture()
        usb.save_capture(evidence / "before.png", metadata, pixels)
        began = clock()
        boot, previous_sequence, previous_source = info["boot_id"], 0, 0
        while True:
            value = client.observation()
            samples.append(value)
            if (value["boot_id"] != boot or value["validity"] != "fresh" or value["state"] != expected_state or
                    value["sequence"] <= previous_sequence or value["source_us"] <= previous_source or
                    value["age_us"] + value["request_elapsed_us"] > 1_000_000):
                raise usb.InspectionError("Expected new fresh independently labeled panel evidence was not confirmed")
            previous_sequence, previous_source = value["sequence"], value["source_us"]
            if len(samples) > 1:
                initial = samples[0]
                opposite = "confirmed_pf" if expected_state == "off" else "confirmed_off"
                if value["degraded"] != initial["degraded"] or value[opposite] != initial[opposite]:
                    raise usb.InspectionError("Degraded or opposite-state evidence occurred between samples")
            if clock() - began >= seconds:
                break
            if len(samples) >= 256:
                raise usb.InspectionError("Bounded trial sample limit reached")
            sleep(1)
        after = client.calibration(usb.CAL_SAVED)
        (evidence / "saved-after.json").write_text(json.dumps(after, indent=2))
        if (after.get("confirmed") is not True or after.get("applied") is not True or
                after.get("saved_revision") != before.get("saved_revision") or after.get("profile") != before.get("profile")):
            raise usb.InspectionError("Saved calibration changed or is no longer applied")
        final = client.inspect()
        (evidence / "info-after.json").write_text(json.dumps(final, indent=2))
        if final["boot_id"] != boot or final["free_internal"] < 16384:
            raise usb.InspectionError("Restart or insufficient sampled internal-memory margin")
        metadata, pixels = client.capture()
        usb.save_capture(evidence / "after.png", metadata, pixels)
        maximum = max(value["max_process_us"] for value in samples)
        if maximum > 100000:
            raise usb.InspectionError("Recognition exceeds the configured 100 ms processing budget")
        result.update(passed=True, samples=len(samples), elapsed_s=clock()-began,
                      max_process_us=maximum, final_free_internal=final["free_internal"],
                      final_free_psram=final["free_psram"], workspace_bytes=samples[-1]["workspace_bytes"],
                      pf_calibrated=samples[-1]["pf_calibrated"],
                      qualifying_frames=samples[-1]["confirmed_" + ("off" if expected_state=="off" else "pf")] -
                                        samples[0]["confirmed_" + ("off" if expected_state=="off" else "pf")],
                      physical_pf_verified=expected_state=="pressure_fault")
        return result
    except BaseException as error:
        result["error"] = str(error)
        raise
    finally:
        (evidence / "observations.json").write_text(json.dumps(samples, indent=2))
        (evidence / "result.json").write_text(json.dumps(result, indent=2))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--address", required=True)
    parser.add_argument("--trust-file", type=Path, required=True)
    parser.add_argument("--profile", choices=[usb.PROFILE], required=True)
    parser.add_argument("--bundle", type=Path, required=True)
    parser.add_argument("--private-root", type=Path, default=Path("local"))
    parser.add_argument("--evidence", type=Path, required=True)
    parser.add_argument("--expected-state", choices=["off", "pressure_fault"], required=True,
                        help="Independent human label of the actual stable panel")
    args = parser.parse_args(argv)
    try:
        manifest = firmware_bundle.verify_bundle(args.bundle)
        owner = network.load_trust(private_path(args.trust_file, args.private_root))
        evidence = private_path(args.evidence, args.private_root)
        with network.Connection(args.address, owner) as connection:
            client = usb.Client(connection, args.profile, manifest["build"]["elf_sha256"], timeout_s=20)
            result = trial(client, args.expected_state, evidence)
        print(json.dumps(result, indent=2))
        return 0
    except (OSError, ValueError) as error:
        print("Recognition trial failed: " + str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
