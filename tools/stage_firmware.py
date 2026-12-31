"""Owner-initiated HTTPS firmware staging; never activates, resets, or flashes USB."""

import argparse
from datetime import datetime, timedelta, timezone
import hashlib
import hmac
from http.server import BaseHTTPRequestHandler, HTTPServer
import ipaddress
import json
import os
from pathlib import Path
import secrets
import socket
import ssl
import sys
import tempfile
import threading
import time

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

try:
    import firmware_bundle as bundle
except ModuleNotFoundError:
    import bundle_tool as bundle
import monitor_network as network
import monitor_usb as usb
from setup_monitor import private_path


def candidate_image(root):
    """Validate the real bundle, then snapshot/recheck immutable application bytes."""
    root = Path(root)
    manifest = bundle.verify_bundle(root)
    record = manifest["ota"]["image"]
    image = bundle.contained(root, record["file"]).read_bytes()
    if len(image) != record["size"] or hashlib.sha256(image).hexdigest() != record["sha256"]:
        raise ValueError("Candidate image changed after bundle verification")
    bootloader = next(r for r in manifest["usb"]["images"] if r["role"] == "bootloader")
    candidate = dict(contract=manifest["build"]["contract"], elf_sha256=manifest["build"]["elf_sha256"],
                     sha256=record["sha256"], size=len(image), idf=manifest["build"]["idf"],
                     partition_table_sha256=manifest["ota"]["partition_table_sha256"],
                     bootloader_sha256=bootloader["sha256"], bootloader_size=bootloader["size"])
    return candidate, image


def source_certificate(request_id, now=None):
    now = now or datetime.now(timezone.utc)
    name = "update-" + request_id + ".local"
    key = ec.generate_private_key(ec.SECP256R1())
    subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, name)])
    cert = (x509.CertificateBuilder().subject_name(subject).issuer_name(subject)
            .public_key(key.public_key()).serial_number(x509.random_serial_number())
            .not_valid_before(now - timedelta(minutes=5)).not_valid_after(now + timedelta(hours=1))
            .add_extension(x509.SubjectAlternativeName([x509.DNSName(name)]), critical=False)
            .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
            .add_extension(x509.KeyUsage(digital_signature=True, content_commitment=False,
                                        key_encipherment=False, data_encipherment=False,
                                        key_agreement=False, key_cert_sign=True, crl_sign=False,
                                        encipher_only=False, decipher_only=False), critical=True)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
            .sign(key, hashes.SHA256()))
    return (cert.public_bytes(serialization.Encoding.PEM),
            key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                              serialization.NoEncryption()))


class ImageSource:
    """One immutable image, one authenticated GET, explicit IPv4 bind, bounded I/O.

    The owner authorizes this ephemeral CA/name through the already paired
    monitor channel. The private key and source bearer never enter the bundle.
    """
    def __init__(self, image, address, request_id, private_root, port=0):
        self.image = image
        self.address = str(ipaddress.IPv4Address(address))
        if type(port) is not int or not 0 <= port <= 65535 or not 288 <= len(image) <= 3 * 1024 * 1024:
            raise ValueError("Select a valid source port and bounded application image")
        self.port, self.request_id = port, request_id
        self.private_root = Path(private_root).resolve()
        self.token = secrets.token_hex(32)
        self.certificate, self.key = source_certificate(request_id)
        self.server = self.thread = self.temporary = None
        self.claimed = False
        self.requests = 0
        self.active_socket = None
        self.stopping = threading.Event()

    def __enter__(self):
        self.private_root.mkdir(parents=True, exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(prefix="ota-source-", dir=self.private_root)
        try:
            paths = []
            for filename, value in (("certificate.pem", self.certificate), ("key.pem", self.key)):
                path = Path(self.temporary.name) / filename
                with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as file:
                    file.write(value)
                paths.append(path)
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.minimum_version = ssl.TLSVersion.TLSv1_2
            context.load_cert_chain(*paths)
            source = self

            class Server(HTTPServer):
                def get_request(self):
                    raw, peer = super().get_request()
                    raw.settimeout(4)
                    try:
                        connection = context.wrap_socket(raw, server_side=True)
                        source.active_socket = connection
                        return connection, peer
                    except BaseException:
                        raw.close()
                        raise

                def handle_error(self, *_):
                    pass  # Never echo raw headers, tokens, or peer identities.

            class Handler(BaseHTTPRequestHandler):
                protocol_version = "HTTP/1.1"

                def log_message(self, *_):
                    pass

                def do_GET(self):
                    source.requests += 1
                    authorization = self.headers.get("Authorization", "")
                    authorized = authorization.isascii() and hmac.compare_digest(authorization, "Bearer " + source.token)
                    if (self.path != "/application.bin" or not authorized or source.claimed or source.requests > 32 or
                            self.headers.get("Transfer-Encoding") is not None or
                            self.headers.get("Content-Length", "0") != "0"):
                        self.send_response(403)
                        self.send_header("Content-Length", "0")
                        self.send_header("Connection", "close")
                        self.end_headers()
                        self.close_connection = True
                        return
                    source.claimed = True
                    self.send_response(200)
                    self.send_header("Content-Type", "application/octet-stream")
                    self.send_header("Content-Length", str(len(source.image)))
                    self.send_header("Cache-Control", "no-store")
                    self.send_header("Connection", "close")
                    self.end_headers()
                    deadline = time.monotonic() + 180
                    try:
                        for offset in range(0, len(source.image), 4096):
                            remaining = deadline - time.monotonic()
                            if source.stopping.is_set() or remaining <= 0:
                                break
                            # Authenticated receivers can pause for flash work.
                            # Keep handshake/headers short while bounding body
                            # backpressure by both idle and total budgets.
                            self.connection.settimeout(min(20, remaining))
                            self.wfile.write(source.image[offset:offset + 4096])
                        self.wfile.flush()
                    except OSError:
                        pass
                    self.close_connection = True

            self.server = Server((self.address, self.port), Handler)
            self.port = self.server.server_address[1]
            self.thread = threading.Thread(target=self.server.serve_forever, kwargs={"poll_interval": 0.1}, daemon=True)
            self.thread.start()
            return self
        except BaseException:
            self.__exit__(None, None, None)
            raise

    def __exit__(self, *_):
        self.stopping.set()
        if self.active_socket is not None:
            try:
                self.active_socket.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        if self.server is not None:
            if self.thread is not None:
                self.server.shutdown()
                self.thread.join(timeout=5)
            self.server.server_close()
        if self.temporary is not None:
            self.temporary.cleanup()
        self.key = b""

    @property
    def url(self):
        return f"https://{self.address}:{self.port}/application.bin"


def stage(device, root, address=None, private_root=None, port=0, clock=time.monotonic, sleep=time.sleep,
          source_factory=ImageSource, progress=None):
    if address is None and port != 0:
        raise ValueError("--serve-port requires an explicit legacy --serve-address")
    candidate, image = candidate_image(root)
    info = device.inspect()
    for field in ("hardware_profile", "layout_id", "storage_abi", "rollback_bootloader", "boot_health"):
        if info["contract"].get(field) != candidate["contract"].get(field):
            raise usb.PeerMismatch("Candidate is incompatible with the running monitor")
    status = device.ota(usb.OTA_STATUS)
    if not status["accepted"] or status["state"] == "unavailable":
        raise usb.InspectionError("OTA staging is unavailable; inspect the monitor's startup and memory status")
    if progress is not None:
        progress(dict(state="selected", profile=info["contract"]["hardware_profile"],
                      current_elf_sha256=status["current_elf_sha256"], candidate_elf_sha256=candidate["elf_sha256"]))
    if status["state"] in ("queued", "connecting", "downloading", "verifying", "cancelling", "activating", "restarting"):
        raise usb.InspectionError("Another staging request is active; inspect or explicitly cancel it first")
    request_id = secrets.token_hex(16)
    if address is None:
        if info.get("ota", {}).get("upload") is not True:
            raise usb.InspectionError("Installed firmware needs a one-time upload-capable bootstrap; use USB or explicitly select legacy --serve-address staging")
        request = dict(logical_id=status["logical_id"], boot_id=status["boot_id"],
                       expected_generation=status["generation"], request_id=request_id, candidate=candidate)
        result = device.ota(usb.OTA_STAGE_UPLOAD, request)
        if not result["accepted"]:
            raise usb.InspectionError("Upload staging rejected: " + result["reason"])
        if (result["request_id"] != request_id or result["candidate_elf_sha256"] != candidate["elf_sha256"] or
                result["boot_id"] != status["boot_id"]):
            raise usb.PeerMismatch("Upload staging session changed; no upload sent")
        result = device.upload_ota_image(request_id, image, progress=progress)
        if (not result["accepted"] or result["state"] != "staged" or result["request_id"] != request_id or
                result["candidate_elf_sha256"] != candidate["elf_sha256"] or result["boot_id"] != status["boot_id"] or
                result["received"] != len(image) or result["size"] != len(image)):
            raise usb.InspectionError("Upload staging unconfirmed; read status before another change")
        if progress is not None:
            progress({key: result[key] for key in ("state", "received", "size")})
        return result
    with source_factory(image, address, request_id, private_root, port) as source:
        request = dict(logical_id=status["logical_id"], boot_id=status["boot_id"],
                       expected_generation=status["generation"], request_id=request_id,
                       url=source.url, source_certificate=source.certificate.decode("ascii"),
                       source_token=source.token, utc_s=int(time.time()), candidate=candidate)
        result = device.ota(usb.OTA_STAGE, request)
        deadline = clock() + 200
        while True:
            if not result["accepted"]:
                raise usb.InspectionError("Staging rejected: " + result["reason"])
            if (result["request_id"] != request_id or result["candidate_elf_sha256"] != candidate["elf_sha256"] or
                    result["boot_id"] != status["boot_id"]):
                raise usb.PeerMismatch("Staging session changed; no update result confirmed")
            if progress is not None:
                progress({key: result[key] for key in ("state", "received", "size")})
            if result["state"] == "staged":
                return result
            if result["state"] in ("failed", "cancelled", "unavailable", "idle"):
                raise usb.InspectionError("Staging did not complete: " + result["error"])
            if clock() >= deadline:
                raise usb.InspectionError("Staging deadline expired; read status before another change")
            sleep(1)
            while clock() < deadline:
                try:
                    result = device.ota(usb.OTA_STATUS)
                    break
                except network.Unavailable:
                    # Keep the one-shot image source alive while a status read
                    # is unavailable. Never repeat STAGE or weaken peer checks.
                    if progress is not None:
                        progress(dict(state="status_unavailable"))
                    sleep(1)
            else:
                raise usb.InspectionError("Staging deadline expired; read status before another change")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--address", required=True)
    parser.add_argument("--https-port", type=int, default=443)
    parser.add_argument("--profile", choices=[usb.PROFILE], required=True)
    parser.add_argument("--trust-file", type=Path, required=True)
    parser.add_argument("--private-root", type=Path, default=Path("local"))
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("status")
    commands.add_parser("cancel")
    create = commands.add_parser("stage")
    create.add_argument("--bundle", type=Path, required=True)
    create.add_argument("--serve-address", help="Explicit legacy pull bootstrap: this computer's monitor-reachable IPv4 address")
    create.add_argument("--serve-port", type=int, default=0)
    args = parser.parse_args(argv)
    try:
        owner = network.load_trust(private_path(args.trust_file, args.private_root))
        with network.Connection(args.address, owner, args.https_port) as connection:
            device = usb.Client(connection, args.profile)
            if args.command == "stage":
                result = stage(device, args.bundle, args.serve_address, args.private_root, args.serve_port,
                               progress=lambda value: print(json.dumps(value), file=sys.stderr, flush=True))
            else:
                result = device.ota(usb.OTA_STATUS)
                if args.command == "cancel":
                    if not result["accepted"]:
                        raise usb.InspectionError("OTA status is unconfirmed; inspect before cancellation")
                    if not result["request_id"]:
                        raise usb.InspectionError("There is no staging request to cancel")
                    request = {key: result[key] for key in ("logical_id", "boot_id", "request_id")}
                    request["expected_generation"] = result["generation"]
                    result = device.ota(usb.OTA_CANCEL, request)
            print(json.dumps(result, indent=2))
            return 0 if result["accepted"] else 1
    except (OSError, ValueError, KeyError, TypeError, KeyboardInterrupt) as error:
        print(json.dumps(dict(outcome="unconfirmed", reason=str(error) or "Interrupted by operator",
                              recovery="Read authenticated status before another change; do not repeat a lost mutation.")),
              file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
