"""Opt-in unelevated Windows OTA upload acceptance on an explicit monitor."""
import argparse
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import monitor_network as network
import monitor_usb as usb
from setup_monitor import private_path
from stage_firmware import candidate_image, stage
from update_firmware import activate


def windows_sender(require_standard=False):
    if sys.platform != "win32":
        raise ValueError("This acceptance case requires Windows")
    # Read-only OS queries distinguish elevation from group membership. A
    # filtered administrator token contains the SID as deny-only; the stricter
    # optional trial additionally requires a separate non-administrator account.
    script = r"""
$ErrorActionPreference = 'Stop'
$groups = @(& whoami.exe /groups /fo csv /nh | ConvertFrom-Csv -Header Name,Type,Sid,Attributes)
if ($LASTEXITCODE -ne 0 -or $groups.Count -eq 0) { throw 'Cannot verify account groups' }
$administrator = @($groups | Where-Object { $_.Sid -eq 'S-1-5-32-544' }).Count -gt 0
$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
$elevated = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
$policy = New-Object -ComObject HNetCfg.FwPolicy2
$active = $policy.CurrentProfileTypes
if ($null -eq $active -or $active -le 0 -or $active -gt 7) { throw 'Cannot read active firewall profiles' }
$disabled = @(@(1,2,4) | Where-Object { ($active -band $_) -ne 0 -and -not $policy.FirewallEnabled($_) })
$program = [IO.Path]::GetFullPath($env:DEFENDER_OTA_TEST_PROGRAM)
$rules = $policy.Rules
if ($null -eq $rules) { throw 'Cannot read firewall rules' }
$allow = @($rules | Where-Object {
    $_.Enabled -and $_.Direction -eq 1 -and $_.Action -eq 1 -and ($_.Profiles -band $active) -ne 0 -and
    $_.ApplicationName -and [Environment]::ExpandEnvironmentVariables($_.ApplicationName) -ieq $program
})
@{standard_account=(-not $administrator); elevated=$elevated; active_profiles=$active; firewall_enabled=($disabled.Count -eq 0);
  sender_inbound_allow_rules=$allow.Count} | ConvertTo-Json -Compress
"""
    environment = dict(os.environ, DEFENDER_OTA_TEST_PROGRAM=str(Path(sys.executable).resolve()))
    result = subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script],
                            env=environment, capture_output=True, text=True, timeout=20, check=True)
    value = json.loads(result.stdout)
    if (value["elevated"] is not False or type(value["standard_account"]) is not bool or
            (require_standard and value["standard_account"] is not True) or value["firewall_enabled"] is not True or
            type(value["active_profiles"]) is not int or not 1 <= value["active_profiles"] <= 7 or
            type(value["sender_inbound_allow_rules"]) is not int or value["sender_inbound_allow_rules"] != 0):
        raise ValueError("Use an unelevated process with the firewall enabled and no inbound allowance for this Python; strict mode also requires a standard account")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--address", required=True)
    parser.add_argument("--profile", required=True, choices=[usb.PROFILE])
    parser.add_argument("--trust-file", required=True, type=Path)
    parser.add_argument("--private-root", required=True, type=Path)
    parser.add_argument("--bundle", required=True, type=Path)
    parser.add_argument("--evidence", required=True, type=Path)
    parser.add_argument("--require-standard-account", action="store_true",
                        help="Also reject filtered administrator-group accounts")
    args = parser.parse_args()
    sender = windows_sender(args.require_standard_account)
    candidate, _ = candidate_image(args.bundle)
    owner = network.load_trust(private_path(args.trust_file, args.private_root))
    output = private_path(args.evidence, args.private_root)
    output.mkdir(parents=True, exist_ok=False)  # A new invocation cannot repeat an uncertain attempt.
    def save(name, value):
        with (output / (name + ".json")).open("x", encoding="utf-8") as stream:
            json.dump(value, stream, indent=2); stream.write("\n")
    save("sender", sender)
    try:
        with network.Connection(args.address, owner) as connection:
            device = usb.Client(connection, args.profile, timeout_s=20)
            before = device.inspect()
            current = device.calibration(usb.CAL_STATUS)
            saved = device.calibration(usb.CAL_SAVED)
            save("before-info", before); save("before-current", current); save("before-saved", saved)
            if before["elf_sha256"] == candidate["elf_sha256"]:
                raise ValueError("Candidate already running; select a distinct verified build")
            if not current["confirmed"] or not current["applied"] or not saved["confirmed"] or current["profile"] != saved["profile"]:
                raise ValueError("Confirm the applied and saved profile before the retention trial")
            def progress(value):
                with (output / "progress.jsonl").open("a", encoding="utf-8") as stream:
                    stream.write(json.dumps(value) + "\n")
            # Even a permissive firewall cannot conceal an accidental sender
            # listener: use the production client while forbidding explicit binds.
            with patch.object(socket.socket, "bind", side_effect=AssertionError("Sender attempted to bind a listener")):
                result = stage(device, args.bundle, private_root=args.private_root, progress=progress)
                save("staged", result)
                result = activate(device, args.bundle, output / "activation-receipt.json", args.private_root, progress=progress)
            save("activation-result", result)
            if result["outcome"] != "confirmed":
                raise ValueError("Candidate unconfirmed; use the receipt for read-only follow-up")
            after = device.inspect()
            after_current = device.calibration(usb.CAL_STATUS)
            after_saved = device.calibration(usb.CAL_SAVED)
            save("after-info", after); save("after-current", after_current); save("after-saved", after_saved)
            if (after_saved["profile"] != saved["profile"] or after_saved["saved_revision"] != saved["saved_revision"] or
                    not after_current["confirmed"] or not after_current["applied"] or after_current["profile"] != saved["profile"] or
                    after_current["camera"] != current["camera"]):
                raise ValueError("Calibration retention was not confirmed")
            summary = dict(status="pass", **sender, saved_profile_unchanged=True, camera_controls_retained=True,
                           exact_build_confirmed=True, new_boot=after["boot_id"] != before["boot_id"],
                           fresh_capture_and_display=True, sender_listener=False)
            save("result", summary)
            print(json.dumps(summary, indent=2))
        return 0
    except (OSError, ValueError, KeyError, TypeError, AssertionError, KeyboardInterrupt) as error:
        save("unconfirmed", dict(reason=str(error) or "Interrupted; inspect status and the receipt before another change"))
        raise


if __name__ == "__main__":
    sys.exit(main())
