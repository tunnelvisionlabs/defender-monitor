"""Generate ephemeral fictional TLS credentials in the ignored build directory."""
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from setup_monitor import make_pairing
import monitor_usb as usb

pair, _ = make_pairing("0102030405060708090a0b0c0d0e0f10", usb.PROFILE)
other, _ = make_pairing("0102030405060708090a0b0c0d0e0f10", usb.PROFILE)
raw = json.dumps(pair, separators=(",", ":"))
Path(sys.argv[1]).write_text(
    "/* Ephemeral fictional test credentials; never use for a device. */\n"
    "static const char *fixture_pairing =\n" + json.dumps(raw) + ";\n"
    "static const char *fixture_other_key =\n" + json.dumps(other["private_key"]) + ";\n", encoding="utf-8")
