#!/usr/bin/env python3
"""Finds and pairs devices without links or addresses, through Avahi.

The devices listen on 127.0.0.1 only, so nothing is announced on the network.

Usage: test_discovery.py DIRECTORY_WITH_ECOD_AND_ECOCTL [-v]
"""
import os
import re
import signal
import subprocess
import sys
import tempfile
import time

from daemon import Device, free_port, wait
from terminal import DOWN, ENTER, Terminal


# Other runs at the same time are on the same loopback interface.
ANNA, BEN = f"anna-{os.getpid()}", f"ben-{os.getpid()}"


def step(text):
    print("ok  ", text)


def code(screen):
    return re.search(r"^ +(\d{3} \d{3})$", screen, re.M).group(1)


def start_pairing(ta, tb):
    """Opens the right screens; afterwards both show a code."""
    ta.choose("Pair a new device")
    ta.expect("Waiting for it")
    tb.choose("Find a nearby device")
    screen = tb.expect(ANNA)
    while f"> {ANNA}" not in screen:
        tb.keys(DOWN)
        time.sleep(0.2)
        screen = tb.expect(ANNA)
    tb.keys(ENTER)
    sa, sb = (t.expect("Does the other device show the same number?") for t in (ta, tb))
    assert f"Pairing with {BEN}" in sa and f"Pairing with {ANNA}" in sb
    assert code(sa) == code(sb)


def move(device):
    """Gives a stopped device another port, like a changed address."""
    path = os.path.join(device.env["XDG_CONFIG_HOME"], "eco", "config")
    with open(path) as f:
        text = f.read()
    device.port = free_port()
    with open(path, "w") as f:
        f.write(re.sub(r"(?m)^port = .*", f"port = {device.port}", text))


def main(root):
    a, b = Device(root, ANNA, discovery=True), Device(root, BEN, discovery=True)
    time.sleep(1.5)
    assert ANNA not in b.out("nearby") and BEN not in a.out("nearby")
    step("devices are not offered unless they wait for pairing")

    ta, tb = Terminal(a), Terminal(b)
    start_pairing(ta, tb)
    step("a nearby device is found, and both sides show the same code")

    tb.keys("y")
    tb.expect("Waiting for the other device to confirm")
    time.sleep(0.5)
    assert a.out("peers") == "" and b.out("peers") == ""
    ta.keys("n")
    ta.expect("Not paired")
    tb.expect("The other device did not confirm.")
    assert a.out("peers") == "" and b.out("peers") == ""
    step("one person saying no stops both")

    for t in (ta, tb):
        t.keys("q")
        assert t.exit_status() == 0
    ta, tb = Terminal(a), Terminal(b)
    start_pairing(ta, tb)
    ta.keys("y")
    tb.keys("y")
    ta.expect("Paired. See Devices.")
    tb.expect("Paired. See Devices.")
    wait(lambda: a.online() and b.online(), "connection")
    wait(lambda: ANNA not in b.out("nearby"), "end of the announcement")
    step("confirming on both pairs them")

    for d, other in ((a, b), (b, a)):
        d.stop()
        move(d)
        d.start()
        wait(lambda: d.online() and other.online(), "reconnect after moving", 20)
    step("finds a device again after its address changes, in both directions")

    for d in (a, b):
        d.proc.send_signal(signal.SIGTERM)
    for d in (a, b):
        assert d.proc.wait(10) == 0, d.log()
        d.start()
    wait(lambda: a.online() and b.online(), "start at the same time", 20)
    before = a.log().count("closed:"), b.log().count("closed:")
    time.sleep(6)
    assert a.online() and b.online()
    assert before == (a.log().count("closed:"), b.log().count("closed:"))
    step("starting both at once settles on one connection")

    b.out("forget", a.out("id"))
    for t in (ta, tb):
        t.keys("q")
        assert t.exit_status() == 0
    ta, tb = Terminal(a), Terminal(b)
    start_pairing(ta, tb)
    ta.keys("y")
    tb.keys("y")
    ta.expect("Paired. See Devices.")
    wait(lambda: a.online() and b.online(), "pairing again")
    step("pairs again when only one side forgot the other")

    for t in (ta, tb):
        t.keys("q")
        assert t.exit_status() == 0
    for d in (a, b):
        d.stop()
        assert "Sanitizer" not in d.log(), d.log()


if subprocess.run(["avahi-browse", "-t", "_eco._tcp"], capture_output=True).returncode:
    print("skip: Avahi is not running, or avahi-browse is missing")
    sys.exit(0)
with tempfile.TemporaryDirectory(prefix="eco-") as tmp:
    try:
        main(tmp)
    except BaseException:
        for dev in Device.all:
            print(f"--- log of {dev.dir}", dev.log(), sep="\n", file=sys.stderr)
        raise
    finally:
        subprocess.run(["pkill", "-KILL", "-P", str(os.getpid())])
