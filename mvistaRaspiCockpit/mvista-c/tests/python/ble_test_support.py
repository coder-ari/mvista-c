"""Shared helpers for the BLE tests: a private D-Bus daemon, the fake BlueZ process and a wait helper.

The BLE server needs dbus-python + PyGObject. find_dbus_python() locates an interpreter that has them; the BLE test modules
are skipped when there is none (run_all_tests.sh runs them with that interpreter)."""
import json
import os
import queue
import shutil
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PI = os.path.join(HERE, "..", "..", "Raspberry_Pi")


def find_dbus_python():
    for cand in (sys.executable, "/usr/bin/python3", "python3", "/usr/bin/python3.12", "/usr/bin/python3.11"):
        exe = shutil.which(cand) or cand
        try:
            r = subprocess.run([exe, "-c", "import dbus, gi; from gi.repository import GLib"], capture_output=True, timeout=20)
        except (OSError, subprocess.SubprocessError):
            continue
        if r.returncode == 0:
            return exe
    return None


DBUS_PYTHON = find_dbus_python()
HAVE_DBUS_DAEMON = shutil.which("dbus-daemon") is not None
CAN_RUN_BLE_TESTS = DBUS_PYTHON is not None and HAVE_DBUS_DAEMON
# the in-process server tests must run in an interpreter that has dbus
IN_PROCESS_DBUS = CAN_RUN_BLE_TESTS and os.path.realpath(DBUS_PYTHON) == os.path.realpath(sys.executable)


class PrivateBus:
    """A throw-away dbus-daemon the fake BlueZ and the server under test talk over (set as the *system* bus)."""

    def __init__(self):
        self.proc = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address=1"],
                                     stdout=subprocess.PIPE, text=True)
        self.address = self.proc.stdout.readline().strip()
        if not self.address:
            raise RuntimeError("dbus-daemon did not start")

    def env(self):
        e = dict(os.environ)
        e["DBUS_SYSTEM_BUS_ADDRESS"] = self.address
        return e

    def close(self):
        self.proc.terminate()
        try:
            self.proc.wait(5)
        except subprocess.TimeoutExpired:
            self.proc.kill()


class FakeBluez:
    """Drives tests/python/fake_bluez.py (fake bluetoothd + simulated phone)."""

    def __init__(self, bus: PrivateBus):
        self.proc = subprocess.Popen([DBUS_PYTHON, os.path.join(HERE, "fake_bluez.py")], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=bus.env(), text=True, bufsize=1)
        self._next = 1
        self._replies = {}
        self._cv = threading.Condition()
        self.stderr = []
        threading.Thread(target=self._rd, daemon=True).start()
        threading.Thread(target=self._rd_err, daemon=True).start()
        self._wait_reply(0, 15)

    def _rd(self):
        for line in self.proc.stdout:
            try:
                m = json.loads(line)
            except ValueError:
                continue
            with self._cv:
                self._replies[m["id"]] = m
                self._cv.notify_all()

    def _rd_err(self):
        for line in self.proc.stderr:
            self.stderr.append(line)

    def _wait_reply(self, rid, timeout):
        end = time.monotonic() + timeout
        with self._cv:
            while rid not in self._replies:
                left = end - time.monotonic()
                if left <= 0:
                    raise AssertionError(f"fake bluez: no reply to {rid}; stderr: {''.join(self.stderr[-5:])}")
                self._cv.wait(left)
            return self._replies.pop(rid)

    def cmd(self, command, *, timeout=10, expect_ok=True, **kw):
        rid = self._next
        self._next += 1
        self.proc.stdin.write(json.dumps({"id": rid, "cmd": command, **kw}) + "\n")
        self.proc.stdin.flush()
        rep = self._wait_reply(rid, timeout)
        if expect_ok and not rep["ok"]:
            raise AssertionError(f"fake bluez {command} failed: {rep['result']}")
        return rep["result"] if expect_ok else rep

    def state(self):
        return self.cmd("state")

    def close(self):
        try:
            self.cmd("quit", timeout=3, expect_ok=False)
        except Exception:  # noqa: BLE001
            pass
        self.proc.terminate()
        try:
            self.proc.wait(3)
        except subprocess.TimeoutExpired:
            self.proc.kill()


def wait_until(pred, timeout=8.0, interval=0.02, what="condition"):
    end = time.monotonic() + timeout
    last = None
    while time.monotonic() < end:
        try:
            last = pred()
        except Exception as exc:  # noqa: BLE001
            last = exc
            time.sleep(interval)
            continue
        if last:
            return last
        time.sleep(interval)
    raise AssertionError(f"timeout waiting for {what} (last={last!r})")


def drain(q: "queue.Queue"):
    out = []
    while True:
        try:
            out.append(q.get_nowait())
        except queue.Empty:
            return out
