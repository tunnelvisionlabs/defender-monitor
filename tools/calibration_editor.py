"""Loopback browser calibration helper. Owner credentials stay in this process."""
import argparse
import base64
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import re
import secrets
import sys
import threading
import time
import webbrowser

import calibrate_monitor as calibration
import monitor_network as network
import monitor_usb as usb
from setup_monitor import private_path, read_settings

ASSETS = Path(__file__).with_name("editor")
BODY_MAX = 16384


class EditorError(ValueError):
    def __init__(self, message, kind="invalid", status=400):
        super().__init__(message)
        self.kind, self.status = kind, status


def unique_object(pairs):
    value = {}
    for key, item in pairs:
        if key in value:
            raise ValueError("Duplicate JSON fields are unsupported")
        value[key] = item
    return value


def reject_constant(_):
    raise ValueError("Non-finite JSON")


def stamp(current):
    """Compare calibration context, not transient settling/alignment feedback."""
    return tuple(json.dumps(current.get(key), sort_keys=True) for key in
                 ("logical_id", "boot_id", "revision", "saved_revision", "camera_revision", "image_controls", "camera"))


def profile_equal(left, right):
    def normalized(profile):
        if not isinstance(profile, dict):
            return profile
        result = dict(profile)
        if result.get("digit_segments") == [[None] * 7 for _ in range(3)]:
            result.pop("digit_segments")
        return result
    return normalized(left) == normalized(right)


class Editor:
    """One serialized owner session; no automatic mutation retry or disk save.

    Public operations run under the helper's nonblocking request lock. Context
    tokens bind browser intent to a read-back boot/current/durable revision.
    Native firmware remains the authoritative geometry and storage validator.
    """
    def __init__(self, device, private_root, clock=time.monotonic, sleep=time.sleep):
        self.device, self.root, self.clock, self.sleep = device, Path(private_root).resolve(), clock, sleep
        self.current = self.saved = None
        self.context = None
        self.blocked = True
        self.capture_context = self.capture_id = None
        self.lock = threading.Lock()

    def view(self):
        return dict(context=self.context, current=self.current, saved=self.saved, blocked=self.blocked)

    def read(self):
        current = self.device.calibration(usb.CAL_STATUS)
        saved = self.device.calibration(usb.CAL_SAVED)
        if (current["boot_id"] != saved["boot_id"] or stamp(current) != stamp(saved)):
            self.blocked = True
            raise EditorError("The monitor changed during readback. Read monitor state again.", "stale", 409)
        if self.current is None or stamp(current) != stamp(self.current):
            self.context = secrets.token_hex(16)
        self.current, self.saved = current, saved
        self.blocked = (not current["confirmed"] or not saved["confirmed"] or
                        current.get("operation_pending", False) or saved.get("operation_pending", False))
        return self.view()

    def preflight(self, context):
        if self.blocked or self.current is None:
            raise EditorError("Read monitor state before another change. The last outcome is unconfirmed.", "unconfirmed", 409)
        if context != self.context:
            raise EditorError("This draft uses older monitor state. Read and review it before applying.", "stale", 409)
        previous = self.context
        self.read()
        if self.blocked or self.context != previous:
            raise EditorError("The monitor restarted or its calibration changed. Your draft is kept; review the new state.", "stale", 409)

    def snapshot(self):
        self.read()
        if self.blocked:
            raise EditorError("Wait for calibration work to finish, then read monitor state.", "unconfirmed", 409)
        context = self.context
        metadata, pixels = self.device.capture()
        received_at = datetime.now(timezone.utc).isoformat()
        self.read()
        if (self.context != context or metadata["boot_id"] != self.current["boot_id"] or
                metadata.get("camera_revision") != self.current["camera_revision"]):
            raise EditorError("The camera changed during capture. Request another snapshot.", "stale", 409)
        self.capture_context, self.capture_id = context, secrets.token_hex(16)
        return dict(state=self.view(), image=dict(id=self.capture_id, context=context, metadata=metadata,
                    received_at=received_at,
                    png=base64.b64encode(usb.png_bytes(pixels)).decode("ascii")))

    def mutate(self, action, value):
        self.preflight(value.get("context"))
        status = self.current
        request = dict(expected_boot_id=status["boot_id"], expected_revision=status["revision"])
        if action == "apply":
            profile = value.get("profile")
            if (not isinstance(profile, dict) or profile.get("hardware_profile") != usb.PROFILE or
                    profile.get("device_identity") != status["logical_id"] or
                    profile.get("image_controls") != status["image_controls"] or profile.get("camera") != status["camera"]):
                raise EditorError("The draft does not match this monitor's camera context. Tune the camera, capture, and review first.")
            if value.get("image") != self.capture_id or self.capture_context != self.context:
                raise EditorError("Capture a new snapshot for this monitor state before applying the draft.", "stale", 409)
            request["profile"], operation = profile, usb.CAL_APPLY
        elif action == "camera":
            camera = value.get("camera")
            fields = {"auto_exposure", "auto_gain", "auto_white_balance", "exposure_code", "gain_code"}
            if (not isinstance(camera, dict) or set(camera) != fields or
                    any(type(camera[key]) is not bool for key in fields if key.startswith("auto_")) or
                    type(camera["exposure_code"]) is not int or not 0 <= camera["exposure_code"] <= status["exposure_max"] or
                    type(camera["gain_code"]) is not int or not 0 <= camera["gain_code"] <= 64):
                raise EditorError("Camera values must be within the reported driver-code bounds.")
            request["camera"], operation = camera, usb.CAL_CAMERA
        elif action == "save":
            if status["state"] != "active" or not status["applied"] or status.get("save_blocked", False):
                raise EditorError("Apply a valid profile and confirm readback before saving.")
            if not profile_equal(value.get("profile"), status["profile"]):
                raise EditorError("The draft differs from the applied profile. Apply it before saving.")
            request["expected_saved_revision"], operation = status["saved_revision"], usb.CAL_SAVE
        else:
            reference = value.get("reference")
            if type(reference) is not int or not -1 <= reference <= 4:
                raise EditorError("Choose an alignment region or normal preview.")
            request["reference"], operation = reference, usb.CAL_ALIGN
        if len(json.dumps(request, separators=(",", ":"), allow_nan=False).encode()) > usb.CAL_JSON_MAX:
            raise EditorError("The complete profile exceeds the monitor's request size limit.")
        # Set the guard before sending. Disconnects, malformed replies, or failed
        # post-write readback cannot silently admit a second mutation.
        self.blocked = True
        try:
            result = self.device.calibration(operation, request)
            if not result["confirmed"]:
                raise usb.InspectionError("The monitor could not confirm the operation")
            if not result["accepted"]:
                self.read()
                raise EditorError("The monitor rejected this change: " + str(result.get("reason", "invalid calibration")), "rejected", 409)
            if action == "apply":
                deadline = self.clock() + 12
                while result["state"] == "settling" and self.clock() < deadline:
                    self.sleep(0.2)
                    next_state = self.device.calibration(usb.CAL_STATUS)
                    if next_state["boot_id"] != result["boot_id"] or next_state["revision"] != result["revision"]:
                        raise usb.InspectionError("The monitor changed during application")
                    result = next_state
                if not result["applied"]:
                    raise usb.InspectionError("No settled application was confirmed")
            if action == "save" and not result["saved"]:
                raise usb.InspectionError("Durable save was not confirmed")
            self.read()
            if self.blocked or self.current["boot_id"] != result["boot_id"] or self.current["revision"] != result["revision"]:
                raise usb.InspectionError("Post-change state is unconfirmed")
            if action == "apply" and not profile_equal(self.current.get("profile"), request["profile"]):
                raise usb.InspectionError("Applied profile readback does not match")
            if action == "save" and (self.saved["saved_revision"] != result["saved_revision"] or
                                     self.saved.get("profile") != self.current.get("profile")):
                raise usb.InspectionError("Saved profile readback does not match")
            return self.view()
        except EditorError:
            raise
        except (OSError, ValueError, KeyError, TypeError):
            self.blocked = True
            raise EditorError("The change's outcome is unconfirmed. Read monitor state before another change; do not repeat it automatically.", "unconfirmed", 409) from None

    def file_path(self, name):
        if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,95}\.json", name):
            raise EditorError("Choose a simple .json filename without folders.")
        return private_path(self.root / "calibration" / name, self.root)

    def files(self):
        directory = private_path(self.root / "calibration", self.root)
        if not directory.is_dir():
            return []
        result = []
        for path in directory.glob("*.json"):
            try:
                if self.file_path(path.name).is_file():
                    result.append(path.name)
            except (ValueError, OSError):
                continue
            if len(result) >= 100:
                break
        return sorted(result)

    def dispatch(self, action, value):
        if not isinstance(value, dict):
            raise EditorError("Expected a complete editor request.")
        if action == "read":
            return dict(state=self.read(), files=self.files())
        if action == "capture":
            return self.snapshot()
        if action in ("apply", "camera", "save", "align"):
            return dict(state=self.mutate(action, value))
        if action == "open":
            path = self.file_path(value.get("name"))
            try:
                return dict(profile=read_settings(path, self.root))
            except (OSError, ValueError, RecursionError):
                raise EditorError("That private profile file could not be read as bounded, unambiguous JSON. The draft is preserved.") from None
        if action == "export":
            profile = value.get("profile")
            if not isinstance(profile, dict):
                raise EditorError("There is no draft to export.")
            raw = json.dumps(profile, indent=2, allow_nan=False).encode("utf-8")
            if len(raw) > 8192:
                raise EditorError("Draft file exceeds 8192 bytes.")
            try:
                calibration.save_json(self.file_path(value.get("name")), profile, self.root)
            except FileExistsError:
                raise EditorError("That file already exists. Choose a new name; the existing file was preserved.", "exists", 409) from None
            except OSError:
                raise EditorError("The new profile file could not be written. Existing files were preserved.") from None
            return dict(files=self.files(), name=value["name"])
        raise EditorError("Unknown editor action.", status=404)


class EditorServer(ThreadingHTTPServer):
    """Local only, four bounded HTTP handlers and one serialized device owner."""
    daemon_threads = True
    request_queue_size = 4

    def __init__(self, editor, port=0):
        self.editor = editor
        self.token = secrets.token_hex(32)
        self.slots = threading.BoundedSemaphore(4)
        super().__init__(("127.0.0.1", port), EditorHandler)
        self.origin = "http://127.0.0.1:" + str(self.server_port)
        self.url = self.origin + "/#session=" + self.token

    def process_request(self, request, client_address):
        if not self.slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, client_address)
        except BaseException:
            self.slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.slots.release()

    def handle_error(self, request, client_address):
        pass  # An interrupted local response is handled by explicit readback.


class EditorHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def setup(self):
        super().setup()
        self.connection.settimeout(3)

    def log_message(self, *_):
        pass  # Profile names, private state, and request bodies are not logs.

    def respond(self, status, raw, media="application/json"):
        self.send_response(status)
        self.send_header("Content-Type", media)
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Content-Security-Policy", "default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' blob:; object-src 'none'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'")
        self.send_header("Connection", "close")
        self.end_headers()
        self.close_connection = True
        self.wfile.write(raw)

    def host_valid(self):
        return self.headers.get_all("Host") == ["127.0.0.1:" + str(self.server.server_port)]

    def do_GET(self):
        assets = {"/": ("index.html", "text/html; charset=utf-8"), "/editor.js": ("editor.js", "text/javascript"),
                  "/model.js": ("model.mjs", "text/javascript"), "/editor.css": ("editor.css", "text/css")}
        if self.host_valid() and self.path == "/favicon.ico":
            self.respond(204, b"", "image/x-icon")
            return
        if not self.host_valid() or self.path not in assets:
            self.respond(404, b'{}')
            return
        name, media = assets[self.path]
        raw = (ASSETS / name).read_bytes()
        self.respond(200, raw, media)

    def do_POST(self):
        server = self.server
        token = self.headers.get("X-Editor-Token", "")
        if (not self.host_valid() or self.headers.get_all("Origin") != [server.origin] or
                not re.fullmatch(r"[0-9a-f]{64}", token) or not secrets.compare_digest(token, server.token)):
            self.respond(403, b'{}'); return
        length = self.headers.get_all("Content-Length", [])
        if (len(length) != 1 or not length[0].isdecimal() or not 0 < int(length[0]) <= BODY_MAX or
                self.headers.get("Transfer-Encoding") is not None or self.headers.get("Content-Type") != "application/json"):
            self.respond(400, b'{}'); return
        if not self.path.startswith("/api/") or not server.editor.lock.acquire(blocking=False):
            self.respond(409, b'{"ok":false,"kind":"busy","message":"Another editor request is still running."}'); return
        try:
            raw = self.rfile.read(int(length[0]))
            if len(raw) != int(length[0]):
                raise ValueError("Incomplete request")
            value = json.loads(raw, object_pairs_hook=unique_object, parse_constant=reject_constant)
            result = server.editor.dispatch(self.path[5:], value)
            self.respond(200, json.dumps(dict(ok=True, **result), allow_nan=False).encode())
        except EditorError as error:
            self.respond(error.status, json.dumps(dict(ok=False, kind=error.kind, message=str(error), state=server.editor.view())).encode())
        except (OSError, ValueError, KeyError, TypeError, RecursionError):
            server.editor.blocked = True
            self.respond(409, json.dumps(dict(ok=False, kind="unconfirmed", message="Cannot confirm monitor state. Your draft is kept; read state before making another change.", state=server.editor.view())).encode())
        finally:
            server.editor.lock.release()


def parser():
    result = argparse.ArgumentParser(description=__doc__)
    result.add_argument("--address", required=True)
    result.add_argument("--https-port", type=int, default=443)
    result.add_argument("--profile", choices=[usb.PROFILE], required=True)
    result.add_argument("--trust-file", type=Path, required=True)
    result.add_argument("--bundle", type=Path)
    script = Path(__file__).resolve().parent
    result.add_argument("--private-root", type=Path, default=(script if (script / "bundle_tool.py").exists() else script.parent) / "local")
    result.add_argument("--web-port", type=int, default=0)
    result.add_argument("--no-browser", action="store_true")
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
                raise ValueError("The selected bundle does not match the chosen hardware profile")
            expected = bundle["build"]["elf_sha256"]
        owner = network.load_trust(private_path(args.trust_file, args.private_root))
        with network.Connection(args.address, owner, args.https_port) as connection:
            editor = Editor(usb.Client(connection, args.profile, expected, timeout_s=20), args.private_root)
            with EditorServer(editor, args.web_port) as server:
                print("Calibration editor: " + server.url, flush=True)
                print("Keep this helper open. Ctrl+C stops it; the monitor continues independently.", flush=True)
                if not args.no_browser:
                    webbrowser.open(server.url)
                server.serve_forever()
        return 0
    except KeyboardInterrupt:
        return 0
    except (OSError, ValueError, KeyError, TypeError) as error:
        print("Calibration editor could not start: " + str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
