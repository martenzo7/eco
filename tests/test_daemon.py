#!/usr/bin/env python3
"""Runs real daemons on localhost and checks who can connect to whom.

Usage: test_daemon.py DIRECTORY_WITH_ECOD_AND_ECOCTL
"""
import hashlib
import os
import signal
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import time

from daemon import BIN, Device, wait


def connect(port, cert=None, version=None):
    """Connects as a hostile client. Returns the socket after the handshake."""
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    if version:
        ctx.maximum_version = version
    if cert:
        ctx.load_cert_chain(cert)
    raw = socket.create_connection(("127.0.0.1", port), timeout=5)
    return ctx.wrap_socket(raw)


def refused(port, send=b"", **kwargs):
    """True if the daemon hangs up without sending any data."""
    try:
        with connect(port, **kwargs) as s:
            if send:
                s.sendall(send)
            return s.recv(100) == b""
    except socket.timeout:
        return False
    except (ssl.SSLError, ConnectionError):
        return True


def packet(channel, kind, payload=b"", length=None):
    return struct.pack(">IBBH", len(payload) if length is None else length,
                       channel, kind, 0) + payload


def main(root):
    a, b, c = (Device(root, n) for n in "abc")
    everyone = (a, b, c)
    stranger = os.path.join(root, "stranger.pem")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt",
                    "ec_paramgen_curve:P-256", "-nodes", "-subj", "/CN=x",
                    "-keyout", stranger, "-out", stranger + ".crt"],
                   check=True, capture_output=True)
    with open(stranger, "a") as f, open(stranger + ".crt") as crt:
        f.write(crt.read())

    def step(text):
        print("ok  ", text)

    der = subprocess.run(["openssl", "pkey", "-in", a.key, "-pubout", "-outform", "DER"],
                         check=True, capture_output=True).stdout
    assert a.out("id") == hashlib.sha256(der).hexdigest()
    step("device ID is the SHA-256 of the public key")

    dup = subprocess.run([BIN + "/ecod"], env=a.env, capture_output=True, timeout=10)
    assert dup.returncode == 1 and b"already in use" in dup.stderr
    step("second daemon on the same data refuses to start")

    assert refused(a.port)
    assert refused(a.port, cert=stranger)
    assert refused(a.port, cert=stranger, version=ssl.TLSVersion.TLSv1_2)
    step("no certificate, unknown certificate and TLS 1.2 are refused")

    link = a.out("pair", "127.0.0.1")
    for data in (packet(0, 1, b"\x01\x01x\0\0\0\0"), packet(0, 2), packet(1, 1, b"x"),
                 packet(0, 4, b"short"), packet(0, 4, bytes(16) + b"\x01x"),
                 packet(0, 4, length=1 << 30), packet(0, 4, length=5000) + bytes(4000),
                 os.urandom(3000)):
        assert refused(a.port, cert=stranger, send=data), data[:20]
    assert a.out("peers") == ""
    step("unpaired client cannot do anything except pair")

    # Skipping steps, or going through them without the person here agreeing.
    for steps in ((packet(0, 9),), (packet(0, 5, b"\x01x"), packet(0, 9)),
                  (packet(0, 5, b"\x01x"), packet(0, 8, bytes(32))),
                  (packet(0, 5, b"\x01x"), packet(0, 5, b"\x01x")),
                  (packet(0, 5, b"\x01x"), packet(0, 7, bytes(31)))):
        with connect(a.port, cert=stranger) as s:
            s.sendall(b"".join(steps))
            data = b""
            try:
                while chunk := s.recv(1000):
                    data += chunk
            except (ssl.SSLError, ConnectionError):
                pass
            assert len(data) <= 8 + 32 + 2, data  # at most the commitment
    with connect(a.port, cert=stranger) as s:
        s.sendall(packet(0, 5, b"\x01x") + packet(0, 7, bytes(32)) + packet(0, 9)
                  + packet(0, 1, b"\x01\x01x\0\0\0\0"))
        time.sleep(0.5)
        assert a.out("peers") == ""
    wait(lambda: a.log().count("closed: ") >= 1, "hostile clients gone")
    assert a.out("peers") == ""
    step("code pairing needs every step and a person's approval")

    bad_secret = link[:-1] + ("0" if link[-1] != "0" else "1")
    assert b.ctl("join", bad_secret).returncode == 1
    assert b.ctl("join", link.replace(a.out("id"), c.out("id"))).returncode == 1
    assert a.out("peers") == "" and b.out("peers") == ""
    step("wrong secret and wrong device ID do not pair")

    assert b.ctl("join", "-", stdin=link + "\n").returncode == 0
    wait(lambda: a.online() and b.online(), "pairing")
    step("pairing connects both devices")

    assert c.ctl("join", link).returncode == 1
    assert c.out("peers") == ""
    step("a pairing link works only once")

    before = b.log().count("closed:")
    time.sleep(5)
    assert a.online() and b.online() and b.log().count("closed:") == before
    step("keepalive holds an idle connection open")

    a.stop()
    wait(lambda: not b.online(), "disconnect")
    a.start()
    wait(lambda: a.online() and b.online(), "reconnect", 15)
    step("reconnects after the peer restarts")

    a.proc.send_signal(signal.SIGSTOP)
    wait(lambda: not b.online(), "timeout of a frozen peer", 10)
    a.proc.send_signal(signal.SIGCONT)
    wait(lambda: a.online() and b.online(), "recovery", 30)
    step("drops a frozen peer, then recovers")

    assert a.ctl("forget", "zzzz").returncode == 1
    a.out("forget", b.out("id")[:12])
    wait(lambda: not b.online(), "revocation")
    time.sleep(4)
    assert not b.online() and a.out("peers") == ""
    step("a forgotten device is disconnected and stays out")

    b.ctl("join", a.out("pair", "127.0.0.1"))
    wait(lambda: a.online() and b.online(), "pairing again")
    step("a forgotten device can pair again")

    for d in everyone:
        d.stop()
        assert "Sanitizer" not in d.log() and "runtime error" not in d.log(), d.log()
    step("clean shutdown, no sanitizer reports")


with tempfile.TemporaryDirectory(prefix="eco-") as tmp:
    try:
        main(tmp)
    except BaseException:
        for name in "abc":
            path = os.path.join(tmp, name, "log")
            if os.path.exists(path):
                print(f"--- log of {name}", open(path).read(), sep="\n", file=sys.stderr)
        subprocess.run(["pkill", "-KILL", "-P", str(os.getpid()), "ecod"])
        raise
