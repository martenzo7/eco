"""Helpers that run real daemons, shared by the test scripts."""
import os
import signal
import socket
import struct
import subprocess
import sys
import time

BIN = os.path.abspath(sys.argv[1])


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Device:
    all = []

    def __init__(self, root, name, discovery=False, address="127.0.0.1", port=None,
                 avahi=True, display=None):
        self.dir = os.path.join(root, name)
        self.port = port or free_port()
        self.env = dict(os.environ)
        # Never the real one: that would share and overwrite the clipboard.
        for var in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY"):
            self.env.pop(var, None)
        if display:
            self.env["DISPLAY"] = display
        if not avahi:
            self.env["DBUS_SYSTEM_BUS_ADDRESS"] = "unix:path=/nonexistent"
        for var in ("DATA_HOME", "CONFIG_HOME", "RUNTIME_DIR"):
            path = os.path.join(self.dir, var[0])
            os.makedirs(os.path.join(path, "eco"), mode=0o700)
            self.env["XDG_" + var] = path
        with open(os.path.join(self.dir, "C", "eco", "config"), "w") as f:
            f.write(f"name = {name}\nlisten = {address}\nport = {self.port}\n"
                    "ping_interval = 1\nping_timeout = 3\n"
                    f"discovery = {'yes' if discovery else 'no'}\n")
        self.key = os.path.join(self.dir, "D", "eco", "identity.key")
        self.log_path = os.path.join(self.dir, "log")
        Device.all.append(self)
        self.start()

    def start(self):
        with open(self.log_path, "a") as log:
            self.proc = subprocess.Popen([BIN + "/ecod", "-v"], env=self.env, stderr=log)
        wait(lambda: self.daemon_pid() == self.proc.pid, "daemon start")

    def daemon_pid(self):
        """The process behind the control socket, or None."""
        with socket.socket(socket.AF_UNIX) as s:
            try:
                s.connect(os.path.join(self.env["XDG_RUNTIME_DIR"], "eco", "control.sock"))
            except OSError:
                return None
            cred = s.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12)
            return struct.unpack("3i", cred)[0]

    def stop_background(self):
        """Stops a daemon that ecoctl started."""
        pid = self.daemon_pid()
        if pid:
            os.kill(pid, signal.SIGTERM)
            wait(lambda: self.daemon_pid() is None, "background daemon stop")

    def stop(self):
        self.proc.send_signal(signal.SIGTERM)
        # Sanitizer errors, including leaks, change the exit status.
        assert self.proc.wait(10) == 0, self.log()

    def ctl(self, *args, stdin=None):
        return subprocess.run([BIN + "/ecoctl", *args], env=self.env, input=stdin,
                              capture_output=True, text=True, timeout=20)

    def out(self, *args):
        res = self.ctl(*args)
        assert res.returncode == 0, res.stderr
        return res.stdout.strip()

    def log(self):
        with open(self.log_path) as f:
            return f.read()

    def online(self):
        return " connected " in self.out("peers")


def wait(cond, what, timeout=8):
    end = time.monotonic() + timeout
    while not cond():
        assert time.monotonic() < end, "timed out: " + what
        time.sleep(0.05)
