#!/usr/bin/env python3
"""Uses the ecoctl menus like a person: real keys in, a rendered screen out.

Usage: test_tui.py DIRECTORY_WITH_ECOD_AND_ECOCTL [-v]   (-v shows the screens)
"""
import os
import re
import signal
import subprocess
import sys
import tempfile
import termios
import time

from daemon import BIN, Device
from terminal import DOWN, ENTER, ESC, UP, Terminal


def step(text):
    print("ok  ", text)


def main(root):
    a, b = Device(root, "anna"), Device(root, "ben")

    res = subprocess.run([BIN + "/ecoctl"], env=a.env, stdin=subprocess.DEVNULL,
                         capture_output=True, text=True, timeout=10)
    assert res.returncode == 1 and "Usage" in res.stderr and "\033" not in res.stdout
    step("without a terminal it prints the usage instead")

    ta, tb = Terminal(a), Terminal(b)
    ta.expect("your devices, together", "No paired devices yet")
    tb.expect("No paired devices yet")
    step("home menu")

    ta.choose("This device")
    ta.expect(a.out("id"))
    ta.keys("q")
    ta.expect("enter choose")
    ta.keys(UP + UP + UP)  # from "This device" to "Pair a new device"
    ta.keys(ENTER)
    ta.expect("Find a nearby device", "Waiting for it")
    ta.keys("l")
    screen = ta.expect("Pair")
    while "eco://" not in screen and "IP address" not in screen:
        screen = ta.expect("Pair")
    if "IP address" in screen:  # this machine has no network
        ta.keys("127.0.0.1\n")
    ta.expect("eco://pair?", "Waiting for it")
    ta.resize(30, 100)
    time.sleep(0.5)
    screen = ta.expect("eco://pair?", "Waiting for it")
    # Full rows belong to one wrapped line; nothing may be mixed into it.
    rows = screen.split("\n")
    first = next(i for i, r in enumerate(rows) if r.startswith("eco://"))
    link = rows[first]
    while len(rows[first]) == 100:
        first += 1
        link += rows[first]
    assert re.fullmatch(r"eco://pair\?host=[\w.:%]+&port=\d+&id=[0-9a-f]{64}"
                        r"&secret=[0-9a-f]{32}", link), link
    link = re.sub("host=[^&]*", "host=127.0.0.1", link)  # the test only listens there
    step("pairing shows a link that copies in one piece, also after resizing")

    tb.choose("Join with a link")
    tb.expect("Link:")
    tb.keys("nonsense\n")
    tb.expect("Not joined: invalid link")
    tb.keys(ENTER)
    tb.expect("Link:")
    tb.keys(ESC)
    tb.expect("Cancelled.")
    step("a wrong link is explained, and Esc cancels")

    tb.keys(ENTER)
    tb.expect("Link:")
    tb.keys("  " + link + " \n")
    tb.expect("enter choose", "Paired. See Devices.")
    ta.expect("enter choose", "Paired. See Devices.")
    step("pasting the link pairs, and both sides say so")

    tb.keys(UP + UP + UP + ENTER)
    tb.expect("> anna", "connected")
    a.proc.send_signal(signal.SIGSTOP)
    tb.expect("> anna", "offline", timeout=10)
    a.proc.send_signal(signal.SIGCONT)
    tb.expect("> anna", "connected", timeout=30)
    step("the device list updates by itself")

    tb.keys(ENTER)
    tb.expect("anna", "status  connected", a.out("id")[:16])
    tb.keys("f")
    tb.expect("Forget this device?")
    tb.keys("n")
    tb.expect("f forget")
    assert "anna" in b.out("peers")
    tb.keys("f")
    tb.expect("Forget this device?")
    tb.keys("y")
    tb.expect("Forgot anna.", "Nothing paired yet")
    assert b.out("peers") == ""
    step("forgetting asks first")

    tb.keys("q")
    tb.expect("No paired devices yet")
    b.stop()
    tb.expect("ecod is not running")
    tb.keys(ENTER)
    tb.expect("Devices", "Nothing paired yet", "Started ecod in the background")
    first = b.daemon_pid()
    assert first
    tb.keys("q")
    tb.expect("enter choose", "No paired devices yet")
    step("notices when ecod stops, and starts it again")

    tb.resize(12, 50)
    tb.expect("eco", "Devices", "Quit")
    tb.keys("q")
    assert tb.exit_status() == 0
    ta.keys("\x03")
    assert ta.exit_status() == 0
    step("fits a small terminal; q and Ctrl+C quit")

    tc = Terminal(a)
    tc.expect("enter choose")
    before = termios.tcgetattr(tc.fd)[3]
    os.kill(tc.pid, signal.SIGTERM)
    assert tc.exit_status() == -signal.SIGTERM
    after = termios.tcgetattr(tc.fd)[3]
    assert not before & termios.ECHO and after & termios.ECHO
    step("the terminal is repaired when ecoctl is killed")

    assert b.daemon_pid() == first
    step("ecod keeps running after the menus are closed")

    b.stop_background()
    td = Terminal(b)
    td.expect("your devices, together", "Started ecod in the background")
    td.keys("q")
    assert td.exit_status() == 0
    b.stop_background()
    res = b.ctl("id")
    assert res.returncode == 0 and len(res.stdout.strip()) == 64
    assert "started ecod" in res.stderr and "started" not in b.ctl("id").stderr
    step("opening the menus or running a command starts ecod")

    b.stop_background()
    runs = [subprocess.Popen([BIN + "/ecoctl", "id"], env=b.env, stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL) for _ in range(4)]
    assert len({p.communicate(timeout=20)[0] for p in runs}) == 1
    assert all(p.returncode == 0 for p in runs)
    step("several at once still share one ecod")

    b.stop_background()
    with open(os.path.join(b.env["XDG_CONFIG_HOME"], "eco", "config"), "a") as f:
        f.write("nonsense = 1\n")
    res = b.ctl("peers")
    assert res.returncode == 1 and "unknown key" in res.stderr, res.stderr
    td = Terminal(b)
    td.expect("ecod did not start:")
    td.keys("q")
    assert td.exit_status() == 0
    step("says why ecod cannot start")

    a.stop()
    assert "Sanitizer" not in a.log(), a.log()


with tempfile.TemporaryDirectory(prefix="eco-") as tmp:
    try:
        main(tmp)
    finally:
        subprocess.run(["pkill", "-KILL", "-P", str(os.getpid())])
        for device in Device.all:  # not our children
            if device.daemon_pid():
                os.kill(device.daemon_pid(), signal.SIGKILL)
