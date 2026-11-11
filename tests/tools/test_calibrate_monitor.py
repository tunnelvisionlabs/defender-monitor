"""Calibration client against real paired TLS/HTTP; all peer data is fictional."""
import copy
from datetime import datetime, timezone
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import calibrate_monitor as calibration
import monitor_network as network
import monitor_usb as usb
import setup_monitor as setup
from test_monitor_network import Peer
from test_monitor_usb import INFO


PROFILE = dict(version=1, hardware_profile=usb.PROFILE, coordinates="native-sensor",
               device_identity="11" * 16,
               image_controls=[0, 0, 0, 0, 0],
               geometry="fictional-panel-carrier", camera=dict(auto_exposure=False, auto_gain=False,
                   auto_white_balance=False, exposure_code=100, gain_code=2),
               regions=dict(digits=[[220, 40, 30, 50], [170, 40, 30, 50], [120, 40, 30, 50]],
                            status_led=[220, 140, 12, 12], water_quality_led=[120, 140, 12, 12]))


class CalibrationDevice:
    """Scripted external protocol peer; validation/controller run in native tests."""
    def __init__(self):
        self.state = dict(confirmed=True, accepted=True, saved=False, applied=False, reason="ok",
                          boot_id=INFO["boot_id"], revision=0, saved_revision=0, state="uncalibrated",
                          exposure_max=1000, camera=copy.deepcopy(PROFILE["camera"]), profile=None)
        self.state["image_controls"] = [0, 0, 0, 0, 0]
        self.state["logical_id"] = "11" * 16
        self.commands = []
        self.polls = 0
        self.drop_operation = None
        self.saved_profile = None

    def handle(self, operation, payload):
        if operation == usb.CAL_STATUS:
            if self.state["state"] == "settling":
                self.polls += 1
                if self.polls >= 2:
                    self.state.update(state="active", applied=True)
            return copy.deepcopy(self.state)
        if operation == usb.CAL_SAVED:
            return dict(copy.deepcopy(self.state), profile=self.saved_profile)
        request = json.loads(payload)
        self.commands.append((operation, request))
        if operation == usb.CAL_CAMERA:
            self.state.update(camera=request["camera"], revision=self.state["revision"] + 1,
                              state="uncalibrated", applied=False)
        elif operation == usb.CAL_APPLY:
            self.state.update(profile=request["profile"], state="settling", applied=False,
                              revision=self.state["revision"] + 1)
            self.polls = 0
        elif operation == usb.CAL_ALIGN:
            self.state["alignment"] = request["reference"]
        elif operation == usb.CAL_SAVE:
            self.state.update(saved=True, saved_revision=self.state["saved_revision"] + 1)
            self.saved_profile = self.state["profile"]
        if operation == self.drop_operation:
            self.drop_operation = None
            return None
        return copy.deepcopy(self.state)


class CalibrationClientTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.device, cls.owner = setup.make_pairing("11" * 16, usb.PROFILE, now=datetime.now(timezone.utc))
        cls.owner.update(state="confirmed")

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.backend = CalibrationDevice()
        self.peer = Peer(self.device, self.owner, calibration=self.backend)
        self.addCleanup(self.peer.close)

    def client(self, expected="a" * 64):
        return usb.Client(network.Connection("127.0.0.1", self.owner, self.peer.port), usb.PROFILE, expected, timeout_s=20)

    def args(self, *command):
        return calibration.parser().parse_args(["--address", "192.0.2.10", "--profile", usb.PROFILE,
                                                "--private-root", str(self.root), *command])

    def profile_file(self, value=None):
        path = self.root / "profile.json"
        path.write_text(json.dumps(PROFILE if value is None else value))
        return path

    def test_manual_camera_values_disable_the_corresponding_automatic_loop(self):
        args = self.args("camera", "--exposure-code", "50", "--gain-code", "1")
        result = calibration.execute(self.client(), args)
        self.assertEqual(result["camera"]["exposure_code"], 50)
        operation, value = self.backend.commands[0]
        self.assertEqual(operation, usb.CAL_CAMERA)
        self.assertIs(value["camera"]["auto_exposure"], False)
        self.assertIs(value["camera"]["auto_gain"], False)
        self.assertEqual(value["expected_boot_id"], INFO["boot_id"])
        self.assertEqual(value["expected_revision"], 0)

    def test_out_of_range_and_contradictory_camera_values_cannot_mutate(self):
        for flags in (("--exposure-code", "1001"), ("--gain-code", "65"),
                      ("--exposure-code", "50", "--auto-exposure", "on")):
            with self.subTest(flags=flags), self.assertRaises(usb.InspectionError):
                calibration.execute(self.client(), self.args("camera", *flags))
        self.assertEqual(self.backend.commands, [])

    def test_apply_waits_for_settled_profile_readback(self):
        result = calibration.execute(self.client(), self.args("apply", "--file", str(self.profile_file())), sleep=lambda _: None)
        self.assertTrue(result["applied"])
        self.assertEqual(result["profile"], PROFILE)
        self.assertEqual(len(self.backend.commands), 1)
        self.assertGreaterEqual(self.backend.polls, 2)

    def test_lost_camera_reply_is_unconfirmed_and_never_retried(self):
        self.backend.drop_operation = usb.CAL_CAMERA
        with self.assertRaisesRegex(usb.InspectionError, "unconfirmed"):
            calibration.execute(self.client(), self.args("camera", "--exposure-code", "50"))
        self.assertEqual(len(self.backend.commands), 1)
        readback = self.client().calibration(usb.CAL_STATUS)
        self.assertEqual(readback["revision"], 1)
        self.assertEqual(readback["camera"]["exposure_code"], 50)

    def test_wrong_bundle_or_profile_is_rejected_before_mutation(self):
        with self.assertRaises(usb.PeerMismatch):
            calibration.execute(self.client("b" * 64), self.args("camera", "--exposure-code", "50"))
        wrong = dict(PROFILE, hardware_profile="fictional-other-hardware")
        with self.assertRaises(usb.InspectionError):
            calibration.execute(self.client(), self.args("apply", "--file", str(self.profile_file(wrong))))
        self.assertEqual(self.backend.commands, [])

    def test_old_firmware_cannot_receive_calibration_writes(self):
        self.peer.calibration = None
        with self.assertRaisesRegex(usb.InspectionError, "does not support"):
            calibration.execute(self.client(), self.args("camera", "--exposure-code", "50"))
        self.assertEqual(self.peer.requests, [usb.INFO])

    def test_save_requires_active_profile_and_confirms_durable_readback(self):
        with self.assertRaises(usb.InspectionError):
            calibration.execute(self.client(), self.args("save"))
        self.assertEqual(self.backend.commands, [])
        calibration.execute(self.client(), self.args("apply", "--file", str(self.profile_file())), sleep=lambda _: None)
        result = calibration.execute(self.client(), self.args("save"))
        self.assertTrue(result["saved"])
        self.assertEqual(self.client().calibration(usb.CAL_SAVED)["profile"], PROFILE)

    def test_lost_save_reply_preserves_readback_without_duplicate_save(self):
        calibration.execute(self.client(), self.args("apply", "--file", str(self.profile_file())), sleep=lambda _: None)
        self.backend.drop_operation = usb.CAL_SAVE
        with self.assertRaisesRegex(usb.InspectionError, "unconfirmed"):
            calibration.execute(self.client(), self.args("save"))
        self.assertEqual(sum(op == usb.CAL_SAVE for op, _ in self.backend.commands), 1)
        self.assertEqual(self.client().calibration(usb.CAL_SAVED)["saved_revision"], 1)

    def test_template_has_unfilled_regions_and_cannot_overwrite_owner_files(self):
        output = self.root / "template.json"
        args = self.args("template", "--output", str(output))
        calibration.execute(self.client(), args)
        value = json.loads(output.read_text())
        self.assertEqual(value["regions"]["digits"], [None, None, None])
        self.assertEqual(value["digit_segments"], [[None] * 7 for _ in range(3)])
        with self.assertRaises(FileExistsError):
            calibration.execute(self.client(), args)
        self.assertEqual(json.loads(output.read_text()), value)
        self.assertEqual(self.backend.commands, [])

    def test_alignment_selects_a_reference_without_changing_profile(self):
        self.backend.state.update(state="active", applied=True, profile=PROFILE)
        result = calibration.execute(self.client(), self.args("align", "--reference", "water_quality_led"))
        self.assertEqual(result["alignment"], 4)
        self.assertEqual(result["profile"], PROFILE)

    def test_ambiguous_private_profile_is_rejected_without_mutation(self):
        path = self.root / "ambiguous.json"
        path.write_text('{"hardware_profile":"' + usb.PROFILE + '","camera":{},"camera":null}')
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            calibration.execute(self.client(), self.args("apply", "--file", str(path)))
        self.assertEqual(self.backend.commands, [])

    def test_profile_for_another_device_identity_is_not_applied(self):
        wrong = dict(PROFILE, device_identity="22" * 16)
        with self.assertRaisesRegex(usb.InspectionError, "different device"):
            calibration.execute(self.client(), self.args("apply", "--file", str(self.profile_file(wrong))))
        self.assertEqual(self.backend.commands, [])

    def test_formatted_segment_profile_survives_apply_save_and_export(self):
        profile = copy.deepcopy(PROFILE)
        profile["digit_segments"] = [[[[221,41],[229,42],[228,45],[220,44]]] + [None] * 6,
            [None] * 7, [None] * 7]
        path = self.profile_file(profile)
        # Whitespace belongs to the owner file, not the bounded device request.
        path.write_text(json.dumps(profile, indent=8))
        self.assertGreater(path.stat().st_size, usb.CAL_JSON_MAX)
        result = calibration.execute(self.client(), self.args("apply", "--file", str(path)), sleep=lambda _: None)
        self.assertEqual(result["profile"], profile)
        calibration.execute(self.client(), self.args("save"))
        exported = self.root / "accepted.json"
        calibration.execute(self.client(), self.args("export", "--saved", "--output", str(exported)))
        self.assertEqual(json.loads(exported.read_text()), profile)


if __name__ == "__main__":
    unittest.main()
