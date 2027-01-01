"""A small terminal emulator to use the ecoctl menus like a person."""
import fcntl
import os
import pty
import re
import select
import struct
import sys
import termios
import time

from daemon import BIN

VERBOSE = "-v" in sys.argv
UP, DOWN, ENTER, ESC = "\033[A", "\033[B", "\r", "\033"


class Terminal:
    """ecoctl in a pseudo-terminal, with just enough of a terminal emulator."""

    def __init__(self, device, rows=30, cols=80):
        self.rows, self.cols = rows, cols
        self.grid = {}
        self.y = self.x = 0
        self.wrap = True
        self.raw = b""
        env = dict(device.env, TERM="xterm-256color", LANG="C.UTF-8")
        env.pop("LC_ALL", None)
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("4H", rows, cols, 0, 0))
            os.execve(BIN + "/ecoctl", ["ecoctl"], env)

    def resize(self, rows, cols):
        self.rows, self.cols = rows, cols
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("4H", rows, cols, 0, 0))

    def read(self, timeout=0.05):
        while select.select([self.fd], [], [], timeout)[0]:
            try:
                data = os.read(self.fd, 65536)
            except OSError:
                return
            if not data:
                return
            self.raw += data
            self.feed()

    def feed(self):
        text = self.raw.decode("utf-8", "ignore")
        # Keep an escape sequence that has not fully arrived.
        cut = re.search(r"\033(\[[?0-9;]*)?$", text)
        self.raw = text[cut.start():].encode() if cut else b""
        text = text[:cut.start()] if cut else text
        for m in re.finditer(r"\033\[([?0-9;]*)([A-Za-z])|(.)", text, re.S):
            args, cmd, char = m.groups()
            if cmd == "H":
                pos = [int(n) for n in args.split(";")] if args else [1, 1]
                self.y, self.x = pos[0] - 1, pos[1] - 1
            elif cmd == "J":
                self.grid.clear()
            elif cmd == "K":
                start = 0 if args == "2" else self.x
                for x in range(start, self.cols):
                    self.grid.pop((self.y, x), None)
            elif cmd in ("h", "l") and args == "?7":
                self.wrap = cmd == "h"
            elif char == "\n":
                self.y += 1
            elif char == "\r":
                self.x = 0
            elif char == "\b":
                self.x -= 1
            elif char:
                if self.x == self.cols and self.wrap:
                    self.y, self.x = self.y + 1, 0
                if self.x < self.cols:
                    self.grid[self.y, self.x] = char
                    self.x += 1

    def screen(self):
        self.read()
        return "\n".join("".join(self.grid.get((y, x), " ") for x in range(self.cols)).rstrip()
                         for y in range(self.rows))

    def expect(self, *texts, timeout=8):
        end = time.monotonic() + timeout
        while True:
            screen = self.screen()
            if all(t in screen for t in texts):
                if VERBOSE:
                    print(screen, "=" * self.cols, sep="\n")
                return screen
            assert time.monotonic() < end, f"expected {texts}, got:\n{screen}"

    def keys(self, text):
        os.write(self.fd, text.encode())

    def choose(self, name):
        """Moves down the home menu to an item and opens it."""
        order = ["Devices", "Pair a new device", "Find a nearby device",
                 "Join with a link", "This device", "Quit"]
        self.expect("enter choose")
        self.keys(DOWN * order.index(name) + ENTER)

    def exit_status(self):
        end = time.monotonic() + 8
        while time.monotonic() < end:
            self.read()
            pid, status = os.waitpid(self.pid, os.WNOHANG)
            if pid:
                return os.waitstatus_to_exitcode(status)
        raise AssertionError("ecoctl did not exit:\n" + self.screen())
