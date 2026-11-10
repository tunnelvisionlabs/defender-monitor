"""Opt-in #26 trial on an explicitly authorized USB target; no network traffic."""
import argparse
import json
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import monitor_usb as usb
import setup_monitor as setup
import firmware_bundle as bundle


def run(args):
    directory = setup.private_path(args.evidence, Path(__file__).resolve().parents[2] / "local")
    directory.mkdir(parents=True, exist_ok=True)
    with usb.open_port(args.port) as connection:
        expected = bundle.verify_bundle(args.bundle)["build"]["elf_sha256"] if args.bundle else None
        client = usb.Client(connection, args.profile, expected)
        first = client.inspect()
        state = client.settings()
        if args.phase == "prepare":
            if any(state[k]["revision"] != 0 for k in ("wifi", "broker", "pairing")):
                raise ValueError("Trial requires untouched settings; existing data was not changed")
            state = client.settings(bootstrap=True)
            identity = state["logical_id"]
            setup.configure(client, 1, dict(ssid="FictionalNoAccessPoint", password="fictional-test-only"))
            setup.configure(client, 2, None)
            setup.pair(client, directory / "owner-first.json")
            first_pair = client.settings()["pairing"]
            setup.pair(client, directory / "owner-current.json")
            second_pair = client.settings()["pairing"]
            assert first_pair["certificate_sha256"] != second_pair["certificate_sha256"]
            setup.configure(client, 1, dict(ssid="FictionalReplacement", password="fictional-test-only"))
            before_reject = client.settings()
            rejected = client.save_settings(1, before_reject["wifi"]["revision"], dict(ssid="invalid", password="short"))
            assert not rejected["accepted"] and not rejected["saved"]
            final = client.settings()
            assert final["logical_id"] == identity and final["pairing"] == second_pair
            assert final == before_reject
            assert not final["broker"]["configured"] and final["wifi"]["configured"]
            baseline = dict(settings=final, boot_id=first["boot_id"], elf_sha256=first["elf_sha256"])
            (directory / "baseline.json").write_text(json.dumps(baseline, indent=2) + "\n")
        else:
            baseline = json.loads((directory / "baseline.json").read_text())
            assert state == baseline["settings"]
            assert first["boot_id"] != baseline["boot_id"]
            assert first["elf_sha256"] == (expected or baseline["elf_sha256"])
        deadline = time.monotonic() + 4
        last = client.inspect()
        while (last["capture"]["frames"] <= first["capture"]["frames"] or
               last["preview"]["rendered"] <= first["preview"]["rendered"]) and time.monotonic() < deadline:
            time.sleep(0.2)
            last = client.inspect()
        assert last["capture"]["frames"] > first["capture"]["frames"]
        assert last["preview"]["rendered"] > first["preview"]["rendered"]
        public = json.dumps(client.settings())
        for private in ("fictional-test-only", "FictionalReplacement", "PRIVATE KEY", "access_token"):
            assert private not in public
        (directory / (args.phase + ".json")).write_text(json.dumps(dict(
            phase=args.phase, passed=True, inspection=last, settings=client.settings()), indent=2) + "\n")
    print(json.dumps(dict(phase=args.phase, passed=True, network_access=False)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--profile", choices=[usb.PROFILE], required=True)
    parser.add_argument("--evidence", type=Path, required=True)
    parser.add_argument("--bundle", type=Path)
    parser.add_argument("phase", choices=["prepare", "verify-restart"])
    run(parser.parse_args())
