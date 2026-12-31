"""Windows acceptance preflight at the external OS-query boundary."""
import importlib.util
import json
from pathlib import Path
import subprocess
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("ota_upload_trial", Path(__file__).resolve().parents[1] / "hardware/ota_upload.py")
trial = importlib.util.module_from_spec(spec)
spec.loader.exec_module(trial)


class SenderPreflightTests(unittest.TestCase):
    def setUp(self):
        self.facts = dict(standard_account=False, elevated=False, active_profiles=4,
                          firewall_enabled=True, sender_inbound_allow_rules=0)

    def check_sender(self, strict=False):
        reply = subprocess.CompletedProcess([], 0, json.dumps(self.facts), "")
        with patch.object(trial.sys, "platform", "win32"), patch.object(trial.subprocess, "run", return_value=reply):
            return trial.windows_sender(strict)

    def test_current_unelevated_account_is_reported_without_claiming_standard_membership(self):
        self.assertEqual(self.check_sender(), self.facts)

    def test_optional_standard_account_trial_rejects_filtered_administrator_membership(self):
        with self.assertRaises(ValueError): self.check_sender(strict=True)
        self.facts["standard_account"] = True
        self.assertEqual(self.check_sender(strict=True), self.facts)

    def test_elevated_token_cannot_pass_either_trial(self):
        self.facts.update(elevated=True, standard_account=True)
        for strict in (False, True):
            with self.subTest(strict=strict), self.assertRaises(ValueError): self.check_sender(strict)

    def test_unreadable_or_disabled_firewall_cannot_be_reported_as_enabled(self):
        original = dict(self.facts)
        # A denied COM property read was observed as null rather than zero.
        # Neither unknown profiles nor an unchecked empty set proves protection.
        for change in (dict(active_profiles=None), dict(active_profiles=0), dict(active_profiles=True),
                       dict(firewall_enabled=None), dict(firewall_enabled=False), dict(elevated=None)):
            with self.subTest(change=change):
                self.facts = dict(original, **change)
                with self.assertRaises(ValueError): self.check_sender()

    def test_existing_or_unknown_sender_inbound_allowance_cannot_pass(self):
        for count in (1, None, False):
            with self.subTest(count=count):
                self.facts["sender_inbound_allow_rules"] = count
                with self.assertRaises(ValueError): self.check_sender()
