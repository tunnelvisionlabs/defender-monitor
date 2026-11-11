"""Explicit-target calibration over paired HTTPS or trusted service USB."""
import argparse
import json
from pathlib import Path
import sys
import time

import monitor_usb as usb
from setup_monitor import private_path, read_settings


REFERENCES = ("digit1", "digit2", "digit3", "status_led", "water_quality_led")


def private_json(path, root):
    path = private_path(path, root)
    return read_settings(path, root)


def save_json(path, value, root):
    path = private_path(path, root)
    path.parent.mkdir(parents=True, exist_ok=True)
    # Exclusive creation protects an existing accepted calibration or evidence.
    with path.open("x", encoding="utf-8") as stream:
        stream.write(json.dumps(value, indent=2, allow_nan=False) + "\n")


def execute(device, args, clock=time.monotonic, sleep=time.sleep):
    command = args.command
    status = device.calibration(usb.CAL_SAVED if command == "saved" else usb.CAL_STATUS)
    if command in ("status", "saved"):
        return status
    if command in ("template", "export"):
        if command == "template":
            if not isinstance(status.get("logical_id"), str) or len(status["logical_id"]) != 32:
                raise usb.InspectionError("Provision a persistent device identity through setup before creating a profile")
            profile = dict(version=1, hardware_profile=usb.PROFILE, coordinates="native-sensor",
                           device_identity=status["logical_id"],
                           geometry="REPLACE-WITH-GEOMETRY-IDENTIFIER", camera=status["camera"],
                           image_controls=status["image_controls"],
                           regions=dict(digits=[None, None, None], status_led=None, water_quality_led=None),
                           digit_segments=[[None] * 7 for _ in range(3)])
        else:
            if args.saved:
                status = device.calibration(usb.CAL_SAVED)
            if not status.get("confirmed"):
                raise usb.InspectionError("Saved calibration is unconfirmed; resolve storage state before exporting")
            profile = status.get("profile")
            if profile is None:
                raise usb.InspectionError("No calibration profile is available to export")
        save_json(args.output, profile, args.private_root)
        return dict(saved_to=str(args.output), template_requires_measured_regions=command == "template")

    request = dict(expected_boot_id=status["boot_id"], expected_revision=status["revision"])
    if status.get("operation_pending"):
        raise usb.InspectionError("Another calibration operation is still pending; read state before trying a change")
    if command == "camera":
        camera = dict(status["camera"])
        changed = False
        for flag in ("auto_exposure", "auto_gain", "auto_white_balance"):
            value = getattr(args, flag)
            if value is not None:
                camera[flag] = value == "on"
                changed = True
        for field, automatic in (("exposure_code", "auto_exposure"), ("gain_code", "auto_gain")):
            value = getattr(args, field)
            if value is not None:
                if getattr(args, automatic) == "on":
                    raise usb.InspectionError("A manual value conflicts with explicitly enabled automatic control")
                camera[field] = value
                camera[automatic] = False
                changed = True
        if not changed:
            raise usb.InspectionError("Choose an explicit camera control to change")
        if (type(camera["exposure_code"]) is not int or not 0 <= camera["exposure_code"] <= status["exposure_max"] or
                type(camera["gain_code"]) is not int or not 0 <= camera["gain_code"] <= 64):
            raise usb.InspectionError("Camera value is outside the reported driver-code range")
        request["camera"] = camera
        operation = usb.CAL_CAMERA
    elif command == "apply":
        profile = private_json(args.file, args.private_root)
        if not isinstance(profile, dict) or profile.get("hardware_profile") != args.profile:
            raise usb.InspectionError("Calibration profile does not match the explicitly selected hardware")
        if profile.get("device_identity") != status["logical_id"]:
            raise usb.InspectionError("Calibration file belongs to a different device identity")
        request["profile"] = profile
        operation = usb.CAL_APPLY
    elif command == "align":
        request["reference"] = -1 if args.reference == "off" else REFERENCES.index(args.reference)
        operation = usb.CAL_ALIGN
    else:
        if status.get("state") != "active":
            raise usb.InspectionError("Apply and confirm an active calibration before saving")
        request["expected_saved_revision"] = status["saved_revision"]
        operation = usb.CAL_SAVE

    try:
        result = device.calibration(operation, request)
    except (OSError, usb.InspectionError) as error:
        raise usb.InspectionError("Calibration outcome is unconfirmed; read status before retrying: " + str(error)) from error
    if not result.get("confirmed"):
        raise usb.InspectionError("Calibration outcome is unconfirmed; read status before retrying")
    if not result.get("accepted"):
        raise usb.InspectionError("Calibration rejected: " + str(result.get("reason", "unknown")))
    if command == "save" and not result.get("saved"):
        raise usb.InspectionError("Durable save is unconfirmed; read saved state after restart before retrying")
    if command == "apply":
        deadline = clock() + 12
        expected_revision = result["revision"]
        expected_boot = result["boot_id"]
        while result.get("state") == "settling" and clock() < deadline:
            sleep(0.2)
            result = device.calibration(usb.CAL_STATUS)
            if result["boot_id"] != expected_boot or result["revision"] != expected_revision:
                raise usb.InspectionError("Calibration changed or the device restarted; inspect actual state")
        if not result.get("applied"):
            raise usb.InspectionError("Profile accepted but no settled application is confirmed; inspect actual state")
    return result


def parser():
    result = argparse.ArgumentParser(description=__doc__)
    target = result.add_mutually_exclusive_group(required=True)
    target.add_argument("--port")
    target.add_argument("--address")
    result.add_argument("--https-port", type=int, default=443)
    result.add_argument("--trust-file", type=Path)
    result.add_argument("--profile", required=True, choices=[usb.PROFILE])
    result.add_argument("--bundle", type=Path)
    script_directory = Path(__file__).resolve().parent
    storage_directory = script_directory if (script_directory / "bundle_tool.py").is_file() else script_directory.parent
    result.add_argument("--private-root", type=Path, default=storage_directory / "local")
    commands = result.add_subparsers(dest="command", required=True)
    commands.add_parser("status")
    commands.add_parser("saved")
    camera = commands.add_parser("camera")
    camera.add_argument("--exposure-code", type=int)
    camera.add_argument("--gain-code", type=int)
    for flag in ("auto-exposure", "auto-gain", "auto-white-balance"):
        camera.add_argument("--" + flag, choices=["on", "off"])
    apply = commands.add_parser("apply")
    apply.add_argument("--file", type=Path, required=True)
    align = commands.add_parser("align")
    align.add_argument("--reference", choices=["off", *REFERENCES], required=True)
    commands.add_parser("save")
    template = commands.add_parser("template")
    template.add_argument("--output", type=Path, required=True)
    export = commands.add_parser("export")
    export.add_argument("--output", type=Path, required=True)
    export.add_argument("--saved", action="store_true")
    return result


def main(argv=None):
    args = parser().parse_args(argv)
    try:
        expected = None
        if args.bundle is not None:
            try:
                from firmware_bundle import verify_bundle
            except ModuleNotFoundError:
                from bundle_tool import verify_bundle
            bundle = verify_bundle(args.bundle)
            if bundle["build"]["contract"]["hardware_profile"] != args.profile:
                raise usb.InspectionError("Selected bundle/profile mismatch")
            expected = bundle["build"]["elf_sha256"]
        if args.address:
            import monitor_network as network
            if args.trust_file is None:
                raise usb.InspectionError("Wi-Fi calibration requires saved owner trust")
            connection = network.Connection(args.address,
                network.load_trust(private_path(args.trust_file, args.private_root)), args.https_port)
        else:
            connection = usb.open_port(args.port)
        with connection:
            device = usb.Client(connection, args.profile, expected, timeout_s=20)
            result = execute(device, args)
            print(json.dumps(result, indent=2))
        return 0
    except (OSError, ValueError, KeyError, TypeError) as error:
        print("Calibration failed: " + str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
