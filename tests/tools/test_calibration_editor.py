"""Production loopback helper and paired TLS client, fictional device only."""
import copy
import http.client
import json
from pathlib import Path
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import calibration_editor as editor
import monitor_network as network
import monitor_usb as usb
import setup_monitor as setup
from editor_peer import PanelDevice
from test_calibrate_monitor import PROFILE
from test_monitor_network import Peer


class EditorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.access, cls.owner = setup.make_pairing("11" * 16, usb.PROFILE)
        cls.owner.update(state="confirmed")

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(); self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.device = PanelDevice()
        self.peer = Peer(self.access, self.owner, calibration=self.device); self.addCleanup(self.peer.close)
        connection = network.Connection("127.0.0.1", self.owner, self.peer.port); self.addCleanup(connection.close)
        self.editor = editor.Editor(usb.Client(connection, usb.PROFILE, "a"*64, timeout_s=20), self.root, sleep=lambda _: None)
        self.server = editor.EditorServer(self.editor)
        self.worker = threading.Thread(target=self.server.serve_forever, daemon=True); self.worker.start()
        self.addCleanup(self.close_server)
        self.token = self.server.token

    def close_server(self):
        self.server.shutdown(); self.server.server_close(); self.worker.join(timeout=3)

    def request(self, action, value=None, **headers):
        connection = http.client.HTTPConnection("127.0.0.1", self.server.server_port, timeout=4)
        self.addCleanup(connection.close)
        default = {"Content-Type": "application/json", "Origin": self.server.origin, "X-Editor-Token": self.token}
        default.update(headers)
        connection.request("POST", "/api/"+action, json.dumps(value or {}), default)
        response = connection.getresponse()
        body = json.loads(response.read())
        return response.status, body

    def ok(self, action, value=None):
        status, body = self.request(action, value)
        self.assertEqual(status, 200, body); self.assertTrue(body["ok"])
        return body

    def capture(self):
        return self.ok("capture")

    def apply(self, profile=None):
        capture = self.capture()
        return self.request("apply", dict(context=capture["state"]["context"], image=capture["image"]["id"],
                                         profile=copy.deepcopy(PROFILE if profile is None else profile)))

    def test_read_and_snapshot_do_not_mutate_or_expose_owner_credentials(self):
        state = self.ok("read"); snapshot = self.capture()
        self.assertEqual(self.device.commands, [])
        self.assertEqual(snapshot["image"]["metadata"]["sequence"], 11)
        self.assertEqual(snapshot["image"]["context"], state["state"]["context"])
        raw = json.dumps([state, snapshot])
        for private in (self.owner["access_token"], self.access["private_key"], self.owner["certificate"]):
            self.assertNotIn(private, raw)

    def test_apply_is_temporary_then_explicit_save_confirms_durable_profile(self):
        profile = copy.deepcopy(PROFILE); profile["geometry"] = "corrected-on-computer"
        status, result = self.apply(profile); self.assertEqual(status, 200, result)
        self.assertEqual(result["state"]["current"]["profile"], profile)
        self.assertEqual(result["state"]["saved"]["profile"], PROFILE)
        state = result["state"]
        saved = self.ok("save", dict(context=state["context"], profile=profile))
        self.assertEqual(saved["state"]["saved"]["profile"], profile)
        self.assertEqual(saved["state"]["saved"]["saved_revision"], 2)

    def test_external_revision_or_reboot_rejects_draft_without_mutation(self):
        capture = self.capture(); self.device.state["boot_id"] = "dd"*16
        status, result = self.request("apply", dict(context=capture["state"]["context"], image=capture["image"]["id"], profile=PROFILE))
        self.assertEqual(status, 409); self.assertEqual(result["kind"], "stale"); self.assertEqual(self.device.commands, [])

    def test_changed_saved_revision_alone_requires_review(self):
        capture = self.capture(); self.device.state["saved_revision"] += 1
        status, result = self.request("apply", dict(context=capture["state"]["context"], image=capture["image"]["id"], profile=PROFILE))
        self.assertEqual(status, 409); self.assertEqual(result["kind"], "stale"); self.assertEqual(self.device.commands, [])

    def test_camera_tuning_readback_invalidates_previous_capture(self):
        capture = self.capture(); state = capture["state"]
        camera = dict(PROFILE["camera"], exposure_code=50)
        result = self.ok("camera", dict(context=state["context"], camera=camera))
        self.assertEqual(result["state"]["current"]["camera"], camera)
        profile = dict(PROFILE, camera=camera)
        status, _ = self.request("apply", dict(context=result["state"]["context"], image=capture["image"]["id"], profile=profile))
        self.assertEqual(status, 409)
        self.assertEqual([op for op, _ in self.device.commands], [usb.CAL_CAMERA])

    def test_native_geometry_rejection_preserves_selected_and_saved_profiles(self):
        self.device.reject = usb.CAL_APPLY
        status, result = self.apply()
        self.assertEqual(status, 409); self.assertEqual(result["kind"], "rejected")
        self.assertEqual(self.device.state["profile"], PROFILE); self.assertEqual(self.device.saved_profile, PROFILE)

    def test_lost_mutation_reply_blocks_next_write_until_explicit_readback(self):
        self.device.drop_operation = usb.CAL_APPLY
        status, result = self.apply()
        self.assertEqual(status, 409); self.assertEqual(result["kind"], "unconfirmed")
        self.assertTrue(result["state"]["blocked"])
        status, _ = self.request("camera", dict(context=self.editor.context, camera=PROFILE["camera"]))
        self.assertEqual(status, 409); self.assertEqual(len(self.device.commands), 1)
        state = self.ok("read")["state"]
        self.assertFalse(state["blocked"]); self.assertEqual(state["current"]["revision"], 1)

    def test_lost_save_reply_is_resolved_by_readback_without_duplicate_save(self):
        profile = dict(PROFILE, geometry="new")
        _, applied = self.apply(profile); self.device.drop_operation = usb.CAL_SAVE
        status, _ = self.request("save", dict(context=applied["state"]["context"], profile=profile))
        self.assertEqual(status, 409)
        readback = self.ok("read")["state"]
        self.assertEqual(readback["saved"]["profile"], profile)
        self.assertEqual(sum(op == usb.CAL_SAVE for op, _ in self.device.commands), 1)

    def test_restart_during_snapshot_cannot_become_fresh_imagery(self):
        self.device.restart_on_capture = True
        status, result = self.request("capture")
        self.assertEqual(status, 409); self.assertNotIn("image", result); self.assertEqual(self.device.commands, [])

    def test_wrong_authenticated_target_fails_before_any_mutation(self):
        self.peer.behavior = "wrong_identity"
        status, _ = self.request("read")
        self.assertEqual(status, 409); self.assertEqual(self.device.commands, [])

    def test_readback_is_required_before_any_device_write(self):
        status, _ = self.request("camera", dict(context="old", camera=PROFILE["camera"]))
        self.assertEqual(status, 409); self.assertEqual(self.device.commands, [])

    def test_private_export_open_and_overwrite_protection(self):
        self.ok("export", dict(name="accepted.json", profile=PROFILE))
        self.assertEqual(self.ok("open", dict(name="accepted.json"))["profile"], PROFILE)
        status, result = self.request("export", dict(name="accepted.json", profile=dict(PROFILE, geometry="overwrite")))
        self.assertEqual(status, 409); self.assertEqual(result["kind"], "exists")
        self.assertEqual(self.ok("open", dict(name="accepted.json"))["profile"], PROFILE)
        for name in ("../outside.json", "C:/outside.json", "nested/name.json"):
            self.assertEqual(self.request("export", dict(name=name, profile=PROFILE))[0], 400)
        self.assertEqual(self.device.commands, [])

    def test_bad_private_file_preserves_confirmed_device_state(self):
        self.ok("read")
        path = self.root / "calibration" / "bad.json"; path.parent.mkdir()
        path.write_text('{"camera":{},"camera":null}')
        status, result = self.request("open", dict(name="bad.json"))
        self.assertEqual(status, 400); self.assertFalse(result["state"]["blocked"])
        self.assertEqual(self.device.state["profile"], PROFILE); self.assertEqual(self.device.commands, [])

    def test_an_older_snapshot_cannot_authorize_an_apply_after_refresh(self):
        first = self.capture(); self.capture()
        status, _ = self.request("apply", dict(context=first["state"]["context"], image=first["image"]["id"], profile=PROFILE))
        self.assertEqual(status, 409); self.assertEqual(self.device.commands, [])

    def test_reopening_helper_reads_the_saved_profile_without_configuration_writes(self):
        profile = dict(PROFILE, geometry="retained")
        _, applied = self.apply(profile)
        self.ok("save", dict(context=applied["state"]["context"], profile=profile))
        count = len(self.device.commands)
        reopened = editor.Editor(self.editor.device, self.root)
        self.assertEqual(reopened.read()["saved"]["profile"], profile)
        self.assertEqual(len(self.device.commands), count)

    def test_cross_origin_missing_token_or_rebinding_host_cannot_reach_device(self):
        for headers in ({"Origin": "https://example.invalid"}, {"X-Editor-Token": "bad"}, {"Host": "rebound.example"}):
            self.assertEqual(self.request("read", **headers)[0], 403)
        self.assertEqual(self.peer.requests, [])

    def test_only_public_assets_are_served_and_responses_are_not_cached(self):
        connection = http.client.HTTPConnection("127.0.0.1", self.server.server_port, timeout=4)
        self.addCleanup(connection.close)
        connection.request("GET", "/")
        response = connection.getresponse(); html = response.read().decode()
        self.assertEqual(response.status, 200); self.assertEqual(response.getheader("Cache-Control"), "no-store")
        self.assertIn("frame-ancestors 'none'", response.getheader("Content-Security-Policy"))
        self.assertNotIn(self.token, html); self.assertNotIn(self.owner["access_token"], html)
        connection.request("GET", "/../owner.json")
        response = connection.getresponse(); response.read(); self.assertEqual(response.status, 404)

    def test_trailing_http_calibration_data_cannot_confirm_a_mutation(self):
        self.capture(); self.peer.behavior = "trailing"
        status, result = self.request("camera", dict(context=self.editor.context, camera=PROFILE["camera"]))
        self.assertEqual(status, 409); self.assertTrue(result["state"]["blocked"])
        self.assertEqual(self.device.commands, [])

    def test_bad_http_tail_after_device_write_requires_readback_without_retry(self):
        self.ok("read"); self.peer.behavior = "trailing_calibration_mutation"
        camera = dict(PROFILE["camera"], exposure_code=50)
        status, result = self.request("camera", dict(context=self.editor.context, camera=camera))
        self.assertEqual(status, 409); self.assertEqual(result["kind"], "unconfirmed")
        self.assertTrue(result["state"]["blocked"])
        self.assertEqual([op for op, _ in self.device.commands], [usb.CAL_CAMERA])
        self.peer.behavior = "normal"
        self.assertEqual(self.ok("read")["state"]["current"]["camera"], camera)
        self.assertEqual(len(self.device.commands), 1)


if __name__ == "__main__":
    unittest.main()
