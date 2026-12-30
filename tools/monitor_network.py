"""Verified HTTPS connection for the shared device inspection client."""
import hashlib
import http.client
import ipaddress
import json
from pathlib import Path
import re
import socket
import ssl
import time

import monitor_usb as usb

PATH = "/api/v1/inspect"
UPLOAD_PATH = "/api/v1/ota-upload"


class Unavailable(usb.InspectionError):
    """A socket operation failed; a caller may retry a bounded read-only request.

    This never authorizes repeating a mutation. Trust, identity, and malformed
    protocol responses retain their distinct hard-failure behavior.
    """


def load_trust(path):
    path = Path(path)
    if path.stat().st_size > 8192:
        raise usb.InspectionError("Owner trust file exceeds its bound")
    try:
        owner = json.loads(path.read_text(encoding="utf-8"))
        if not isinstance(owner, dict):
            raise ValueError()
        if owner.get("state") != "confirmed":
            raise usb.InspectionError("Owner trust is unpaired/pending; confirm pairing over USB first")
        if (any(not isinstance(owner[key], str) for key in
                ("profile", "logical_id", "server_name", "access_token", "certificate_sha256", "certificate")) or
                type(owner["version"]) is not int or owner["version"] != 1 or owner["profile"] != usb.PROFILE or
                not re.fullmatch(r"[0-9a-f]{32}", owner["logical_id"]) or
                owner["server_name"] != "defender-" + owner["logical_id"] + ".local" or
                not re.fullmatch(r"[0-9a-f]{64}", owner["access_token"]) or
                not re.fullmatch(r"[0-9a-f]{64}", owner["certificate_sha256"]) or
                len(owner["certificate"].encode()) > 2048):
            raise ValueError()
        der = ssl.PEM_cert_to_DER_cert(owner["certificate"])
        if hashlib.sha256(der).hexdigest() != owner["certificate_sha256"]:
            raise ValueError()
        return owner
    except usb.InspectionError:
        raise
    except (ValueError, KeyError, TypeError, UnicodeError):
        raise usb.InspectionError("Invalid owner identity/certificate trust file") from None


class VerifiedConnection(http.client.HTTPSConnection):
    """Route to an owner-selected IP, verify the saved DNS SAN and exact cert."""
    def __init__(self, address, port, owner):
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_verify_locations(cadata=owner["certificate"])
        # PROTOCOL_TLS_CLIENT requires certificates and hostname verification.
        super().__init__(address, port, timeout=5, context=context)
        self.owner = owner

    def connect(self):
        raw = socket.create_connection((self.host, self.port), self.timeout)
        try:
            self.sock = self._context.wrap_socket(raw, server_hostname=self.owner["server_name"])
            actual = hashlib.sha256(self.sock.getpeercert(binary_form=True)).hexdigest()
            if actual != self.owner["certificate_sha256"]:
                raise usb.PeerMismatch("Server certificate differs from the saved owner certificate")
        except BaseException:
            raw.close()
            if self.sock is not None:
                self.sock.close()
            raise


class Connection:
    """read/write boundary, one HTTPS POST per protocol request, no automatic retry.

    Each request has a 20-second overall deadline; connection/handshake permits
    five seconds, and socket operations never exceed the remaining deadline.
    HTTP framing, media type, and body bounds are verified before finish returns.
    The shared Client additionally checks profile/build/identity and image CRC.
    """
    strict_frames = True

    def __init__(self, address, owner, port=443, clock=time.monotonic):
        try:
            ipaddress.IPv4Address(address)
        except (ValueError, TypeError):
            raise usb.InspectionError("Select the monitor's current IPv4 address") from None
        if not isinstance(address, str) or type(port) is not int or not 1 <= port <= 65535:
            raise usb.InspectionError("Select an IPv4 address and valid HTTPS port")
        self.address, self.port, self.owner, self.clock = address, port, owner, clock
        self.logical_id = owner["logical_id"]
        self.connection = self.response = None
        self.transport_socket = None
        self.allow_eof = False
        self.deadline, self.received, self.limit = 0, 0, 0

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def close(self):
        if self.response is not None:
            self.response.close()
        if self.connection is not None:
            self.connection.close()
        self.response = self.connection = None
        self.transport_socket = None

    def write(self, wire):
        self.close()
        raw = wire[1:] if wire.startswith(b"\0") else wire
        try:
            packet = usb.decode(raw[:-1]) if raw.endswith(b"\0") else None
            if (len(wire) > usb.MAX_WIRE + 1 or packet is None or packet.kind != usb.REQUEST or
                    packet.status != 0 or
                    not ((packet.operation in (usb.INFO, usb.IMAGE, usb.OBSERVATION) and not packet.payload) or
                         (usb.CAL_STATUS <= packet.operation <= usb.CAL_SAVED and len(packet.payload) <= usb.CAL_JSON_MAX) or
                         (usb.OTA_STATUS <= packet.operation <= usb.OTA_STAGE_UPLOAD and len(packet.payload) <= usb.MAX_PAYLOAD))):
                raise usb.InspectionError("Wi-Fi endpoint supports bounded inspection/calibration/OTA requests only")
            self.deadline = self.clock() + 20
            self.received = 0
            self.allow_eof = False
            self.limit = 170000 if packet.operation == usb.IMAGE else usb.MAX_WIRE + 1
            self.connection = VerifiedConnection(self.address, self.port, self.owner)
            self.connection.connect()
            self.connection.sock.settimeout(min(8, max(0.001, self.deadline - self.clock())))
            self.connection.request("POST", PATH, wire, headers={
                "Host": self.owner["server_name"], "Authorization": "Bearer " + self.owner["access_token"],
                "Content-Type": "application/octet-stream", "Connection": "close"})
            self.transport_socket = self.connection.sock
            self.response = self.connection.getresponse()
            if self.response.status != 200:
                reason = {401: "Owner access rejected; confirm the current USB pairing",
                          503: "Monitor pairing/service unavailable; inspect it over USB",
                          413: "Inspection request exceeded the device limit"}
                raise usb.InspectionError(reason.get(self.response.status, "HTTPS inspection request rejected"))
            if self.response.getheader("Content-Type") != "application/octet-stream":
                raise usb.InspectionError("Unsupported HTTPS inspection media type")
            size = self.response.getheader("Content-Length")
            if size is not None and (not size.isdecimal() or int(size) > self.limit):
                raise usb.InspectionError("HTTPS inspection response exceeds its bound")
            return len(wire)
        except ssl.SSLCertVerificationError:
            self.close()
            raise usb.InspectionError("TLS certificate/hostname/time verification failed; check owner trust and computer clock") from None
        except usb.InspectionError:
            self.close()
            raise
        except OSError:
            self.close()
            raise Unavailable("HTTPS connection failed; confirm the address, Wi-Fi, and USB pairing status") from None
        except (ValueError, http.client.HTTPException):
            self.close()
            raise usb.InspectionError("HTTPS connection failed; confirm the address, Wi-Fi, and USB pairing status") from None

    def upload_image(self, request_id, image, progress=None):
        """One outbound, paired HTTPS POST; no listener or automatic retry.

        Immutable image bytes are bounded to one application slot. Five-second
        verified connect, twenty-second idle operations, and a 200-second total
        bound include device backpressure and verification. A lost reply leaves
        staging unconfirmed; the caller must inspect rather than resend.
        """
        if (not isinstance(request_id, str) or not re.fullmatch(r"[0-9a-f]{32}", request_id) or
                not isinstance(image, bytes) or not 288 <= len(image) <= 3 * 1024 * 1024):
            raise usb.InspectionError("Select a bounded immutable image and accepted upload request")
        self.close()
        deadline = self.clock() + 200
        connection = VerifiedConnection(self.address, self.port, self.owner)
        response = transport_socket = None
        def bounded_socket():
            remaining = deadline - self.clock()
            if remaining <= 0:
                raise usb.InspectionError("OTA upload deadline expired; read status before another change")
            transport_socket.settimeout(min(20, remaining))
        try:
            connection.connect()
            transport_socket = connection.sock
            bounded_socket()
            connection.putrequest("POST", UPLOAD_PATH, skip_host=True)
            for name, value in {"Host": self.owner["server_name"],
                                "Authorization": "Bearer " + self.owner["access_token"],
                                "X-OTA-Request": request_id, "Content-Type": "application/octet-stream",
                                "Content-Length": str(len(image)), "Connection": "close"}.items():
                connection.putheader(name, value)
            connection.endheaders()
            for offset in range(0, len(image), 4096):
                bounded_socket()
                piece = image[offset:offset + 4096]
                connection.send(piece)
                if progress is not None:
                    progress(dict(state="uploading", bytes_sent=offset + len(piece), size=len(image)))
            bounded_socket()
            response = connection.getresponse()
            if response.status != 200 or response.getheader("Content-Type") != "application/json":
                raise usb.InspectionError("OTA upload rejected; read authenticated status before another change")
            size = response.getheader("Content-Length")
            if size is not None and (not size.isdecimal() or int(size) > usb.MAX_PAYLOAD):
                raise usb.InspectionError("OTA upload response exceeds its bound")
            body = bytearray()
            while not response.isclosed():
                bounded_socket()
                chunk = response.read1(min(4096, usb.MAX_PAYLOAD + 1 - len(body)))
                if not chunk:
                    break
                body.extend(chunk)
                if len(body) > usb.MAX_PAYLOAD:
                    raise usb.InspectionError("OTA upload response exceeds its bound")
            if response.length not in (None, 0):
                raise usb.InspectionError("Truncated OTA upload response")
            return bytes(body)
        except ssl.SSLCertVerificationError:
            raise usb.InspectionError("TLS certificate/hostname/time verification failed; check owner trust and computer clock") from None
        except usb.InspectionError:
            raise
        except OSError:
            raise Unavailable("OTA upload interrupted; read authenticated status, never repeat an uncertain upload") from None
        except (ValueError, http.client.HTTPException):
            raise usb.InspectionError("Malformed OTA upload response; read status before another change") from None
        finally:
            if response is not None:
                response.close()
            connection.close()

    def read(self, capacity):
        if self.response is None:
            raise usb.InspectionError("No active HTTPS inspection response")
        if self.response.isclosed():
            if self.allow_eof:
                return b""
            raise usb.InspectionError("HTTPS response ended before a complete inspection result")
        remaining = self.deadline - self.clock()
        if remaining <= 0:
            self.close()
            raise usb.InspectionError("HTTPS inspection deadline expired")
        try:
            if self.transport_socket is not None:
                self.transport_socket.settimeout(min(8, remaining))
            data = self.response.read1(min(capacity, 4096))
            self.received += len(data)
            if self.received > self.limit:
                raise usb.InspectionError("HTTPS inspection response exceeds its bound")
            if not data and (not self.allow_eof or not self.response.isclosed()):
                raise usb.InspectionError("HTTPS response ended before a complete inspection result")
            return data
        except OSError:
            self.close()
            raise Unavailable("HTTPS response interrupted or timed out; reopen and retry") from None
        except http.client.HTTPException:
            self.close()
            raise usb.InspectionError("HTTPS response interrupted or timed out; reopen and retry") from None

    def finish(self):
        try:
            self.allow_eof = True
            if self.read(1):
                raise usb.InspectionError("Trailing data after the complete inspection response")
            if self.response.length not in (None, 0):
                raise usb.InspectionError("Truncated HTTPS response")
        finally:
            self.close()
