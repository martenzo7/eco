#!/usr/bin/env python3
"""Shares a clipboard between three devices, each with its own virtual display.

Usage: test_clipboard.py DIRECTORY_WITH_ECOD_AND_ECOCTL
"""
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

from daemon import Device, wait

SECRET_OWNER = r"""
import sys
from Xlib import X, Xatom, display
from Xlib.protocol import event
d = display.Display()
w = d.screen().root.create_window(0, 0, 1, 1, 0, X.CopyFromParent)
atom = d.get_atom
hint, utf8, targets = atom("x-kde-passwordManagerHint"), atom("UTF8_STRING"), atom("TARGETS")
w.set_selection_owner(atom("CLIPBOARD"), X.CurrentTime)
d.flush()
print("ready", flush=True)
while True:
    e = d.next_event()
    if e.type == X.SelectionClear:
        break
    if e.type != X.SelectionRequest:
        continue
    if e.target == targets:
        e.requestor.change_property(e.property, Xatom.ATOM, 32, [targets, utf8, hint])
    else:
        e.requestor.change_property(e.property, e.target, 8,
                                    b"secret" if e.target == hint else b"hunter2")
    e.requestor.send_event(event.SelectionNotify(time=e.time, requestor=e.requestor,
        selection=e.selection, target=e.target, property=e.property))
    d.flush()
"""


def step(text):
    print("ok  ", text)


class Display:
    def __init__(self):
        r, w = os.pipe()
        self.proc = subprocess.Popen(["Xvfb", "-displayfd", str(w), "-nolisten", "tcp",
                                      "-screen", "0", "64x64x24"],
                                     pass_fds=[w], stderr=subprocess.DEVNULL)
        os.close(w)
        with os.fdopen(r) as f:
            self.name = ":" + f.readline().strip()
        self.env = dict(os.environ, DISPLAY=self.name)
        self.env.pop("XAUTHORITY", None)

    def copy(self, text, kind="UTF8_STRING"):
        data = text if isinstance(text, bytes) else text.encode()
        subprocess.run(["xclip", "-selection", "clipboard", "-t", kind, "-i"], env=self.env,
                       input=data, check=True, timeout=10, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)

    def paste(self, kind="UTF8_STRING"):
        try:
            res = subprocess.run(["xclip", "-selection", "clipboard", "-t", kind, "-o"],
                                 env=self.env, capture_output=True, timeout=10)
        except subprocess.TimeoutExpired:
            return None
        return res.stdout.decode() if res.returncode == 0 else None


def pair(a, b):
    link = a.out("pair", "127.0.0.1")
    assert b.ctl("join", link).returncode == 0


def main(root):
    screens = [Display() for _ in range(3)]
    sa, sb, sc = screens
    a, b, c = (Device(root, n, display=s.name) for n, s in zip("abc", screens))
    # A chain: a and c do not know each other.
    pair(a, b)
    pair(b, c)
    wait(lambda: a.online() and c.online() and b.out("peers").count(" connected ") == 2, "pairing")

    def all_have(text, what):
        wait(lambda: all(s.paste() == text for s in screens), what)

    sa.copy("hello from a")
    all_have("hello from a", "first copy")
    sc.copy("and back from c")
    all_have("and back from c", "copy the other way")
    assert sb.paste("text/plain") == "and back from c"
    step("a copy reaches every device, in both directions and along a chain")

    sb.copy("naïve café €5 😀\n\ttabs and lines\n")
    all_have("naïve café €5 😀\n\ttabs and lines\n", "unicode")
    long = "".join(f"line {i}\n" for i in range(90000))
    assert 900_000 < len(long) < 1_048_000
    sa.copy(long)
    all_have(long, "long text")
    step("unicode and long text arrive unchanged")

    sa.copy("x" * 1_100_000)
    time.sleep(1)
    assert sb.paste() == long and "too long" in a.log()
    sa.copy(b"\x89PNG not really", kind="image/png")
    time.sleep(0.5)
    assert sb.paste() == long
    sa.copy("still works")
    all_have("still works", "copy after things that are not shared")
    step("too long text and images stay local")

    sent = [d.log().count("clipboard: sent") for d in (a, b, c)]
    sa.copy("count me")
    all_have("count me", "counted copy")
    time.sleep(1)
    now = [d.log().count("clipboard: sent") for d in (a, b, c)]
    assert [n - s for n, s in zip(now, sent)] == [1, 1, 0], (sent, now)
    sb.copy("count me")  # as a clipboard manager does
    time.sleep(0.5)
    assert now == [d.log().count("clipboard: sent") for d in (a, b, c)]
    step("no echo: each copy travels each link once")

    for i in range(25):
        texts = [f"{n} {i}" for n in "abc"]
        threads = [threading.Thread(target=s.copy, args=(t,)) for s, t in zip(screens, texts)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        wait(lambda: sa.paste() in texts and sa.paste() == sb.paste() == sc.paste(), "agreement")
        time.sleep(0.3)
        assert sa.paste() == sb.paste() == sc.paste()
    step("copying everywhere at the same moment ends with one result")

    sb.copy("before the password")
    all_have("before the password", "copy")
    owner = subprocess.Popen([sys.executable, "-c", SECRET_OWNER], env=sa.env,
                             stdout=subprocess.PIPE, text=True)
    assert owner.stdout.readline() == "ready\n"
    wait(lambda: "not sharing a password" in a.log(), "password")
    time.sleep(0.5)
    assert sa.paste() == "hunter2" and sb.paste() == "before the password"
    step("text that a password manager marks as secret stays local")

    b.stop()
    sa.copy("while b was away")
    time.sleep(0.5)
    b.start()
    all_have("while b was away", "catching up")
    step("a device that was away catches up when it connects")

    sc.proc.terminate()
    wait(lambda: "the display has closed" in c.log(), "display closing")
    sa.copy("without c")
    wait(lambda: sb.paste() == "without c", "copy after a display closed")
    assert c.out("peers").count(" connected ") == 1
    step("closing a display does not stop ecod")

    for d in (a, b, c):
        d.stop()
        log = d.log()
        assert "Sanitizer" not in log and "hunter2" not in log and "count me" not in log, log


missing = [t for t in ("Xvfb", "xclip") if not shutil.which(t)]
try:
    import Xlib  # noqa: F401
except ImportError:
    missing.append("python3-xlib")
if missing:
    print("skip: not installed:", ", ".join(missing))
    sys.exit(0)
with tempfile.TemporaryDirectory(prefix="eco-") as tmp:
    try:
        main(tmp)
    except BaseException:
        for dev in Device.all:
            print(f"--- log of {dev.dir}", dev.log()[-3000:], sep="\n", file=sys.stderr)
        raise
    finally:
        subprocess.run(["pkill", "-KILL", "-P", str(os.getpid())])
