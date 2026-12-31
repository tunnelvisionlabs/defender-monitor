"""Opt-in Wi-Fi desk/recovery evidence for an explicitly authorized monitor."""
import argparse
import json
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import monitor_usb as usb
import setup_monitor as setup
import firmware_bundle as bundle


def wait_for(client, predicate, seconds=50):
    deadline = time.monotonic() + seconds
    observations = []
    while time.monotonic() < deadline:
        info = client.inspect()
        observations.append(info)
        if predicate(info):
            return info, observations
        time.sleep(0.25)
    raise RuntimeError("Expected network stage did not arrive within the trial deadline")


def preserved(before, after):
    assert before["logical_id"] == after["logical_id"]
    assert before["pairing"] == after["pairing"]
    assert before["broker"] == after["broker"]


def run(args):
    private_root = Path(__file__).resolve().parents[2] / "local"
    directory = setup.private_path(args.evidence, private_root)
    directory.mkdir(parents=True, exist_ok=True)
    expected = bundle.verify_bundle(args.bundle)["build"]["elf_sha256"]
    with usb.open_port(args.port) as port:
        client = usb.Client(port, args.profile, expected)
        info = client.inspect()
        before = client.settings()
        assert not before["broker"]["configured"]
        readings = [info]
        if args.phase == "desk":
            credentials = setup.read_settings(args.settings_file, private_root)
            info, samples = wait_for(client, lambda i: i["network"]["state"] == "connected")
            readings.extend(samples)
            assert info["network"]["applied_revision"] == before["wifi"]["revision"]
            assert info["network"]["address"]
            # Deliberately bad device settings; no router/HA/broker changes.
            try:
                setup.configure(client, 1, dict(ssid=credentials["ssid"], password="fictional-incorrect-passphrase"))
                failed, samples = wait_for(client, lambda i: i["network"]["state"] == "failure" and
                                           i["network"]["stage"] in ("authentication_failed", "association_timeout", "network_lost"))
                assert not failed["network"]["address"]
                readings.extend(samples)
            finally:
                # Always attempt explicit correction from the private owner input.
                setup.configure(client, 1, credentials)
            recovered, samples = wait_for(client, lambda i: i["network"]["state"] == "connected")
            readings.extend(samples)
            saved = client.settings()
            preserved(before, saved)
            client.request(8)  # Real native station disconnect; settings unchanged.
            lost, samples = wait_for(client, lambda i: i["network"]["state"] != "connected", seconds=5)
            assert not lost["network"]["address"]
            readings.extend(samples)
            _, samples = wait_for(client, lambda i: i["network"]["state"] == "connected")
            readings.extend(samples)
            assert client.settings() == saved
            baseline = dict(settings=saved, boot_id=info["boot_id"], elf_sha256=expected)
            (directory / "baseline.json").write_text(json.dumps(baseline, indent=2) + "\n")
        else:
            baseline = json.loads((directory / "baseline.json").read_text())
            assert info["boot_id"] != baseline["boot_id"]
            assert info["elf_sha256"] == baseline["elf_sha256"]
            preserved(baseline["settings"], before)
            assert before["wifi"] == baseline["settings"]["wifi"]
            _, samples = wait_for(client, lambda i: i["network"]["state"] == "connected")
            readings.extend(samples)
        end = time.monotonic() + args.duration
        while time.monotonic() < end:
            time.sleep(0.5)
            readings.append(client.inspect())
        first, last = readings[0], readings[-1]
        assert last["boot_id"] == first["boot_id"]
        assert last["capture"]["frames"] > first["capture"]["frames"]
        assert last["preview"]["rendered"] > first["preview"]["rendered"]
        assert last["network"]["state"] == "connected"
        assert all(i["capture"]["ready"] and i["preview"]["ready"] for i in readings)
        assert last["network"]["applied_revision"] == client.settings()["wifi"]["revision"]
        (directory / (args.phase + ".json")).write_text(json.dumps(dict(
            passed=True, phase=args.phase, antenna="owner_confirmed_attached", observations=readings,
            settings=client.settings()), indent=2) + "\n")
    print(json.dumps(dict(phase=args.phase, passed=True,
                         camera_frames=last["capture"]["frames"] - first["capture"]["frames"],
                         display_frames=last["preview"]["rendered"] - first["preview"]["rendered"],
                         min_observed_internal=min(i["free_internal"] for i in readings))))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--profile", choices=[usb.PROFILE], required=True)
    parser.add_argument("--bundle", type=Path, required=True)
    parser.add_argument("--evidence", type=Path, required=True)
    parser.add_argument("--settings-file", type=Path)
    parser.add_argument("--duration", type=int, default=30)
    parser.add_argument("phase", choices=["desk", "cold-restart"])
    run(parser.parse_args())
