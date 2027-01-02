#!/usr/bin/env python3
"""Finds devices on a network that blocks mDNS, by asking addresses directly.

All of 127.x.x.x belongs to this PC, so it can stand in for a big network.

Usage: test_search.py DIRECTORY_WITH_ECOD_AND_ECOCTL
"""
import os
import re
import socket
import subprocess
import sys
import tempfile
import time

from daemon import Device, free_port, wait
from terminal import ENTER, Terminal


def step(text):
    print("ok  ", text)


def move(device, address):
    device.stop()
    path = os.path.join(device.env["XDG_CONFIG_HOME"], "eco", "config")
    with open(path) as f:
        text = f.read()
    with open(path, "w") as f:
        f.write(re.sub(r"(?m)^listen = .*", f"listen = {address}", text))
    device.start()


def main(root):
    # As far apart as 192.168.52.144 and 192.168.56.74.
    port = free_port()
    a = Device(root, "anna", discovery=True, avahi=False, address="127.0.56.74", port=port)
    b = Device(root, "ben", discovery=True, avahi=False, address="127.0.52.144", port=port)

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        s.settimeout(0.5)
        good = b"ECO1\x01" + b"t" * 8
        for bad in (b"", b"ECO1", good, good.ljust(127, b"\0"), b"x" * 200,
                    b"ECO1\x02" + bytes(100), b"ECO1\x07" + bytes(200), os.urandom(2000)):
            s.sendto(bad, ("127.0.56.74", port))
        try:
            raise AssertionError(s.recv(1000))
        except socket.timeout:
            pass
        s.sendto(good.ljust(128, b"\0"), ("127.0.56.74", port))
        answer = s.recv(1000)
        assert len(answer) <= 128 and answer[5:13] == b"t" * 8 and b"anna" not in answer
        assert answer[13:45].hex() == a.out("id")
    step("answers only proper questions, briefly, and without its name")

    ta, tb = Terminal(a), Terminal(b)
    ta.choose("Pair a new device")
    ta.expect("Waiting for it")
    tb.choose("Find a nearby device")
    start = time.monotonic()
    tb.expect("> anna", timeout=20)
    took = time.monotonic() - start
    tb.keys(ENTER)
    for t in (ta, tb):
        t.expect("Does the other device show the same number?")
        t.keys("y")
    for t in (ta, tb):
        t.expect("Paired. See Devices.")
        t.keys("q")
        assert t.exit_status() == 0
    wait(lambda: a.online() and b.online(), "connection")
    step(f"finds and pairs a device 954 addresses away, after {took:.1f} seconds")

    move(a, "127.0.60.1")
    wait(lambda: a.online() and b.online(), "reconnect after one moved", 20)
    move(b, "127.0.40.1")
    wait(lambda: a.online() and b.online(), "reconnect after the other moved", 20)
    step("reconnects after either device moves, without discovery")

    for d in (a, b):
        d.stop()
        assert "Sanitizer" not in d.log(), d.log()


with tempfile.TemporaryDirectory(prefix="eco-") as tmp:
    try:
        main(tmp)
    except BaseException:
        for dev in Device.all:
            print(f"--- log of {dev.dir}", dev.log(), sep="\n", file=sys.stderr)
        raise
    finally:
        subprocess.run(["pkill", "-KILL", "-P", str(os.getpid())])
