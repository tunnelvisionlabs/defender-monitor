"""Opt-in HTTPS/USB trials on the explicitly selected monitor; private evidence only."""
import argparse
import http.client
import json
from pathlib import Path
import socket
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import firmware_bundle as bundle
import monitor_network as network
import monitor_usb as usb
import setup_monitor as setup


def request_wire(operation, request_id=12345):
    return b"\0" + usb.encode(usb.Packet(usb.REQUEST, operation, 0, request_id))


def client(address, owner, expected):
    connection = network.Connection(address, owner)
    return connection, usb.Client(connection, usb.PROFILE, expected, timeout_s=20)


def inspect_retry(address, owner, expected, seconds=30):
    deadline = time.monotonic() + seconds
    while True:
        try:
            connection, device = client(address, owner, expected)
            with connection:
                return device.inspect()
        except usb.PeerMismatch:
            raise
        except usb.InspectionError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.5)


def headers(owner):
    return {"Host": owner["server_name"], "Authorization": "Bearer " + owner["access_token"],
            "Content-Type": "application/octet-stream", "Connection": "close"}


def run(args):
    private = Path(__file__).resolve().parents[2] / "local"
    evidence = setup.private_path(args.evidence, private)
    trust_file = setup.private_path(args.trust_file, private)
    evidence.mkdir(parents=True, exist_ok=True)
    owner = network.load_trust(trust_file)
    expected = bundle.verify_bundle(args.bundle)["build"]["elf_sha256"]
    results = dict(phase=args.phase, elf_sha256=expected, limits=dict(min_internal_target=16384))
    if args.phase == "desk":
        with usb.open_port(args.port) as serial:
            serial_client = usb.Client(serial, usb.PROFILE, expected)
            first = serial_client.inspect()
            deadline = time.monotonic() + 30
            while not first["network"]["address"] or first["https"]["state"] != "ready":
                if time.monotonic() >= deadline:
                    raise RuntimeError("Wi-Fi/HTTPS did not reach readiness within the trial deadline")
                time.sleep(0.25)
                first = serial_client.inspect()
            before = serial_client.settings()
            assert before["logical_id"] == owner["logical_id"]
            assert before["pairing"]["certificate_sha256"] == owner["certificate_sha256"]
            assert not before["broker"]["configured"]
            address = first["network"]["address"]
            assert address
        current = inspect_retry(address, owner, expected)
        connection, device = client(address, owner, expected)
        with connection:
            metadata, pixels = device.capture()
            usb.save_capture(evidence / "desk.png", metadata, pixels)
        bad = dict(owner, access_token="0" * 64)
        try:
            connection, device = client(address, bad, expected)
            with connection: device.inspect()
            raise AssertionError("Unauthorized inspection was accepted")
        except usb.InspectionError as error:
            assert "access rejected" in str(error)
        results["unauthorized_rejected"] = True

        # Abort a client before the complete image/END/HTTP framing is consumed.
        with network.Connection(address, owner) as partial:
            partial.write(request_wire(usb.IMAGE))
            assert partial.read(256)
        time.sleep(0.5)
        current = inspect_retry(address, owner, expected)
        results["interruption_recovered"] = True

        # A slow header sender remains active below the socket read timeout.
        # The independent total header deadline must still close that session.
        slow = network.VerifiedConnection(address, 443, owner)
        slow.connect()
        start = time.monotonic()
        slow.sock.sendall(b"POST /api/v1/inspect HTTP/1.1\r\nX-Trial: ")
        closed = False
        try:
            for _ in range(12):
                time.sleep(0.5)
                try:
                    slow.sock.sendall(b"x")
                    slow.sock.settimeout(0.05)
                    data = slow.sock.recv(128)
                    if not data: closed = True; break
                except socket.timeout:
                    continue
                except OSError:
                    closed = True; break
        finally:
            slow.close()
        assert closed and time.monotonic() - start < 7
        results["slow_headers_closed_seconds"] = time.monotonic() - start
        current = inspect_retry(address, owner, expected)

        # Hold a real Wi-Fi snapshot with a small receive window while the
        # independent USB owner asks for another image. No device test hook.
        held = network.VerifiedConnection(address, 443, owner)
        held.connect(); held.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
        held.request("POST", network.PATH, request_wire(usb.IMAGE), headers=headers(owner))
        response = held.getresponse()
        assert response.status == 200
        try:
            with usb.open_port(args.port) as serial:
                serial_client = usb.Client(serial, usb.PROFILE, expected)
                serial_client.inspect()
                deadline = serial_client._start(usb.IMAGE)
                try:
                    serial_client._next(usb.IMAGE, deadline)
                    raise AssertionError("Conflicting USB snapshot was accepted")
                except usb.InspectionError as error:
                    assert "busy" in str(error)
        finally:
            response.close(); held.close()
        results["cross_transport_conflict_rejected"] = True
        time.sleep(0.5)

        # Lose the monitor's station connection during a held TLS image. Only
        # the monitor is reconnected; the household access point is unchanged.
        held = network.VerifiedConnection(address, 443, owner)
        held.connect(); held.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
        held.request("POST", network.PATH, request_wire(usb.IMAGE), headers=headers(owner))
        response = held.getresponse(); assert response.status == 200
        try:
            with usb.open_port(args.port) as serial:
                serial_client = usb.Client(serial, usb.PROFILE, expected)
                serial_client.inspect(); serial_client.request(8)
            try:
                body = response.read(170000)
                packets = usb.FrameReader(strict=True).feed(body)
                assert not any(p.kind == usb.END for p in packets)
            except (OSError, http.client.HTTPException, usb.InspectionError):
                pass
        finally:
            response.close(); held.close()
        with usb.open_port(args.port) as serial:
            serial_client = usb.Client(serial, usb.PROFILE, expected)
            deadline = time.monotonic() + 30
            while True:
                info = serial_client.inspect()
                if info["network"]["state"] == "connected" and info["https"]["state"] == "ready":
                    address = info["network"]["address"]; break
                if time.monotonic() >= deadline: raise RuntimeError("Network loss did not recover")
                time.sleep(0.25)
            assert serial_client.settings() == before
        current = inspect_retry(address, owner, expected)
        results["network_loss_recovered"] = True

        # Explicit USB re-pairing exercises live revocation and saved new access.
        new_file = setup.private_path(args.new_trust_file, private)
        with usb.open_port(args.port) as serial:
            serial_client = usb.Client(serial, usb.PROFILE, expected)
            serial_client.inspect()
            setup.pair(serial_client, new_file)
            after = serial_client.settings()
            assert after["logical_id"] == before["logical_id"]
            assert after["wifi"] == before["wifi"] and after["broker"] == before["broker"]
        try:
            connection, device = client(address, owner, expected)
            with connection: device.inspect()
            raise AssertionError("Old pairing remained usable")
        except usb.InspectionError:
            pass
        owner = network.load_trust(new_file)
        current = inspect_retry(address, owner, expected)
        trust_file = new_file
        results["re_pair_revoked_old_access"] = True
        (evidence / "target.json").write_text(json.dumps(dict(address=address, trust_file=str(trust_file),
                                                            elf_sha256=expected), indent=2) + "\n")
    else:
        address = args.address
        current = inspect_retry(address, owner, expected)

    first = current
    samples = [first]
    timings = []
    for index in range(args.captures):
        connection, device = client(address, owner, expected)
        with connection:
            metadata, pixels = device.capture()
            timings.append(metadata["request_elapsed_us"])
            assert metadata["boot_id"] == first["boot_id"]
            assert metadata["sequence"] > first["capture"]["frames"]
            usb.save_capture(evidence / (args.phase + "-" + str(index) + ".png"), metadata, pixels)
            samples.append(device.inspect())
        time.sleep(0.5)
    last = samples[-1]
    assert last["capture"]["frames"] > first["capture"]["frames"]
    assert last["preview"]["rendered"] > first["preview"]["rendered"]
    assert last["https"]["min_free_internal"] >= 16384
    assert all(i["capture"]["ready"] and i["preview"]["ready"] for i in samples)
    results.update(passed=True, samples=samples, trust_file=str(trust_file), image_request_us=timings)
    (evidence / (args.phase + ".json")).write_text(json.dumps(results, indent=2) + "\n")
    print(json.dumps(dict(phase=args.phase, passed=True, images=args.captures,
                         min_free_internal=last["https"]["min_free_internal"],
                         capture_progress=last["capture"]["frames"] - first["capture"]["frames"],
                         preview_progress=last["preview"]["rendered"] - first["preview"]["rendered"])))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phase", choices=["desk", "remote"])
    parser.add_argument("--port")
    parser.add_argument("--address")
    parser.add_argument("--trust-file", type=Path, required=True)
    parser.add_argument("--new-trust-file", type=Path)
    parser.add_argument("--bundle", type=Path, required=True)
    parser.add_argument("--evidence", type=Path, required=True)
    parser.add_argument("--captures", type=int, default=5)
    run(parser.parse_args())
