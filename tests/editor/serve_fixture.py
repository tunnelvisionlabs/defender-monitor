"""Serve the production editor with a fictional paired TLS panel for browser checks."""
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/tools")]
import calibration_editor as editor
import monitor_network as network
import monitor_usb as usb
import setup_monitor as setup
from editor_peer import PanelDevice
from test_monitor_network import Peer


def main():
    access, owner = setup.make_pairing("11" * 16, usb.PROFILE)
    owner.update(state="confirmed")
    device = PanelDevice()
    # A source-pixel checker away from calibration overlays exposes any blended
    # colors introduced by either canvas drawing or the browser's CSS scaling.
    pixels = bytearray(device.pixels)
    colors = (b"\xf8\x00", b"\x00\x1f", b"\x07\xe0", b"\xff\xff")
    for y in range(180, 212):
        for x in range(268, 300):
            offset = 2 * (y * 320 + x)
            pixels[offset:offset + 2] = colors[(y % 2) * 2 + x % 2]
    device.pixels = bytes(pixels)
    with tempfile.TemporaryDirectory(prefix="defender-editor-fictional-") as temporary:
        peer = Peer(access, owner, calibration=device)
        try:
            with network.Connection("127.0.0.1", owner, peer.port) as connection:
                session = editor.Editor(usb.Client(connection, usb.PROFILE, "a" * 64, timeout_s=20), temporary)
                with editor.EditorServer(session) as server:
                    print("Fictional editor: " + server.url, flush=True)
                    server.serve_forever()
        finally:
            peer.close()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
