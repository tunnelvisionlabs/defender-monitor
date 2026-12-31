"""Offline USB setup; secrets come from private files or hidden prompts."""

import argparse
from datetime import datetime, timedelta, timezone
import getpass
import json
import os
from pathlib import Path
import re
import secrets
import sys

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

import monitor_usb as usb


def private_path(path, private_root):
    """Resolve explicit local storage; reject links escaping the ignored root."""
    path, root = Path(path).resolve(), Path(private_root).resolve()
    if not path.is_relative_to(root) or path == root:
        raise ValueError("Choose a file inside the private local directory")
    return path


def read_settings(path, private_root):
    path = private_path(path, private_root)
    if path.stat().st_size > 8192:
        raise ValueError("Settings file exceeds its bound")
    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError("Duplicate settings fields are unsupported")
            result[key] = value
        return result
    return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique)


def make_pairing(logical_id, profile, now=None):
    """Per-device CA/server certificate and independent 256-bit bearer secret.

    The owner trusts this exact self-signed certificate for its DNS SAN, not the
    routing address. No shared firmware key, household CA, or HA token is used.
    """
    if not re.fullmatch(r"[0-9a-f]{32}", logical_id) or profile != usb.PROFILE:
        raise ValueError("Unsupported pairing identity/profile")
    now = now or datetime.now(timezone.utc)
    key = ec.generate_private_key(ec.SECP256R1())
    server_name = "defender-" + logical_id + ".local"
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, server_name)])
    certificate = (x509.CertificateBuilder().subject_name(name).issuer_name(name)
                   .public_key(key.public_key()).serial_number(x509.random_serial_number())
                   .not_valid_before(now - timedelta(days=1)).not_valid_after(now + timedelta(days=3650))
                   .add_extension(x509.SubjectAlternativeName([x509.DNSName(server_name)]), critical=False)
                   .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
                   .add_extension(x509.KeyUsage(digital_signature=True, content_commitment=False,
                                               key_encipherment=False, data_encipherment=False,
                                               key_agreement=False, key_cert_sign=True, crl_sign=True,
                                               encipher_only=False, decipher_only=False), critical=True)
                   .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
                   .sign(key, hashes.SHA256()))
    pem = certificate.public_bytes(serialization.Encoding.PEM).decode("ascii")
    fingerprint = certificate.fingerprint(hashes.SHA256()).hex()
    token = secrets.token_hex(32)
    device = dict(logical_id=logical_id, profile=profile, server_name=server_name,
                  certificate=pem, private_key=key.private_bytes(
                      serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                      serialization.NoEncryption()).decode("ascii"), access_token=token)
    owner = dict(version=1, logical_id=logical_id, profile=profile, server_name=server_name,
                 certificate=pem, certificate_sha256=fingerprint, access_token=token,
                 state="pending")
    return device, owner


def write_private_json(path, owner, replace=False):
    """Exclusive private JSON creation; replace only a newly created pending file."""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    data = (json.dumps(owner, indent=2) + "\n").encode()
    if not replace:
        descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(descriptor, "wb") as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
    else:
        temporary = path.with_name(path.name + ".pending")
        try:
            descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            with os.fdopen(descriptor, "wb") as stream:
                stream.write(data)
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temporary, path)
        finally:
            temporary.unlink(missing_ok=True)


def configure(client, kind, value):
    state = client.settings()
    name = {1: "wifi", 2: "broker", 3: "pairing"}[kind]
    result = client.save_settings(kind, state[name]["revision"], value)
    if result.get("accepted") is not True or result.get("saved") is not True:
        raise usb.InspectionError("Settings rejected or save unconfirmed; inspect before retrying")
    after = client.settings()
    if after[name]["revision"] != result["revision"] or after[name]["error"] != 0:
        raise usb.InspectionError("Saved settings readback is unconfirmed")
    return result, after


def pair(client, path):
    state = client.settings()
    device, owner = make_pairing(state["logical_id"], client.profile)
    # Write owner access first: a lost device reply must not discard the only token.
    write_private_json(path, owner)
    result, after = configure(client, 3, device)
    metadata = after["pairing"]
    if (metadata["server_name"] != owner["server_name"] or
            metadata["certificate_sha256"] != owner["certificate_sha256"] or
            after["logical_id"] != owner["logical_id"]):
        raise usb.InspectionError("Public pairing identity/trust readback differs")
    owner["state"], owner["revision"] = "confirmed", result["revision"]
    write_private_json(path, owner, replace=True)
    return dict(result, owner_trust_saved=True, authenticated_endpoint="not_implemented")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--profile", choices=[usb.PROFILE], required=True)
    parser.add_argument("--private-root", type=Path, default=Path(__file__).resolve().parents[1] / "local")
    parser.add_argument("--settings-file", type=Path)
    parser.add_argument("--trust-file", type=Path)
    parser.add_argument("--save-settings-file", type=Path,
                        help="Save entered Wi-Fi settings to a new private file for offline correction")
    parser.add_argument("command", choices=["status", "identity", "wifi", "broker", "pair", "reconnect"])
    args = parser.parse_args(argv)
    try:
        if args.command == "pair" and args.trust_file is None:
            raise ValueError("Choose an explicit private trust file")
        value = None
        if args.command in ("wifi", "broker"):
            if args.settings_file:
                value = read_settings(args.settings_file, args.private_root)
            elif args.command == "wifi":
                value = dict(ssid=getpass.getpass("Wi-Fi name (hidden): "),
                             password=getpass.getpass("Wi-Fi password (hidden): "))
            else:
                raise ValueError("Broker setup requires a private JSON file; null explicitly unconfigures it")
        trust = private_path(args.trust_file, args.private_root) if args.trust_file else None
        if trust is not None and trust.exists():
            raise ValueError("Choose a new trust file; existing pairings are preserved")
        if args.save_settings_file:
            if args.command != "wifi":
                raise ValueError("Private settings export is available only during Wi-Fi entry")
            write_private_json(private_path(args.save_settings_file, args.private_root), value)
        with usb.open_port(args.port) as connection:
            client = usb.Client(connection, args.profile)
            client.inspect()
            if args.command in ("status", "identity"):
                output = client.settings(bootstrap=args.command == "identity")
            elif args.command == "reconnect":
                client.request(8)
                output = dict(requested=True, saved_settings_changed=False, recovered="unconfirmed")
            else:
                client.settings(bootstrap=True)
                if args.command == "pair":
                    output = pair(client, trust)
                else:
                    output, _ = configure(client, 1 if args.command == "wifi" else 2, value)
            print(json.dumps(output, indent=2))
        return 0
    except (OSError, ValueError, KeyError, TypeError):
        # Exceptions from parsers/libraries can contain caller-supplied input.
        print("Setup failed or unconfirmed. Inspect the selected device before retrying; "
              "keep any pending owner trust file for readback/recovery.", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
