"""Test A: backend_service.py as a real subprocess (hardware independent).

The serial layer is replaced by tests/python/mock_stm32_link.py through the hidden --link-factory test hook,
so these tests prove the service logic and the IPC contract, NOT real UART hardware behaviour."""
import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PI = os.path.join(HERE, "..", "..", "Raspberry_Pi")
sys.path.insert(0, PI)
sys.path.insert(0, HERE)

import backend_service as bs  # noqa: E402
from communication_monitor import CommunicationMonitor  # noqa: E402
from protocol import *  # noqa: E402,F401,F403
from vehicle_state import VehicleState  # noqa: E402


class Proc:
    """Runs backend_service.py, collects stdout lines (must all be JSON) and stderr text."""

    def __init__(self, mock=True, env=None, extra=(), ble=False, python=None):
        e = dict(os.environ)
        e["PYTHONPATH"] = HERE + os.pathsep + e.get("PYTHONPATH", "")
        e.update(env or {})
        args = [python or sys.executable, os.path.join(PI, "backend_service.py")]
        if mock:
            args += ["--link-factory", "mock_stm32_link:create"]
        if not ble:
            args.append("--no-ble")        # these tests are about UART/IPC; BLE has its own test modules
        args += list(extra)
        self.p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  env=e, cwd=PI, text=True, bufsize=1)
        self.raw_lines, self.msgs, self.stderr = [], queue.Queue(), []
        self.bad_stdout = []
        threading.Thread(target=self._rd_out, daemon=True).start()
        threading.Thread(target=self._rd_err, daemon=True).start()
        self.history = []

    def _rd_out(self):
        for line in self.p.stdout:
            self.raw_lines.append(line)
            try:
                m = json.loads(line)
                assert isinstance(m, dict)
                self.history.append(m)
                self.msgs.put(m)
            except Exception:
                self.bad_stdout.append(line)

    def _rd_err(self):
        for line in self.p.stderr:
            self.stderr.append(line)

    def send(self, obj):
        self.p.stdin.write((obj if isinstance(obj, str) else json.dumps(obj)) + "\n")
        self.p.stdin.flush()

    def wait_for(self, pred, timeout=5.0, since=0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for m in list(self.history)[since:]:
                if pred(m):
                    return m
            time.sleep(0.01)
        raise AssertionError(f"timeout; last messages: {self.history[-5:]}")

    def latest(self, mtype):
        for m in reversed(list(self.history)):
            if m.get("type") == mtype:
                return m
        return None

    def stop(self, via="shutdown"):
        if self.p.poll() is None:
            try:
                if via == "shutdown":
                    self.send({"type": "shutdown"})
                else:
                    self.p.stdin.close()
            except Exception:
                pass
        try:
            self.p.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.p.kill()
            raise
        return self.p.returncode


class ServiceProcessTests(unittest.TestCase):
    def test_start_stream_and_clean_shutdown(self):
        pr = Proc()
        try:
            hello = pr.wait_for(lambda m: m["type"] == "hello")
            self.assertEqual(hello["ipc_version"], 1)
            tel = pr.wait_for(lambda m: m["type"] == "telemetry" and m["connected"])
            self.assertEqual(tel["speed_kph"], 51.0)
            self.assertEqual(tel["rpm"], 3800)
            self.assertEqual(tel["fuel_percent"], 80.0)
            self.assertEqual(tel["coolant_temp_c"], 89.0)
            self.assertEqual(tel["battery_voltage"], 13.8)
            self.assertEqual(tel["gear_protocol_code"], 4)
            self.assertEqual(tel["gear_label"], "2")
            self.assertEqual(tel["scenario"], 1)
            # publication rate ~50 Hz (mock paces at 20 ms)
            n0 = len([m for m in pr.history if m["type"] == "telemetry"])
            time.sleep(1.0)
            n1 = len([m for m in pr.history if m["type"] == "telemetry"])
            self.assertTrue(40 <= n1 - n0 <= 60, f"telemetry rate {n1 - n0}/s")
            self.assertTrue(pr.wait_for(lambda m: m["type"] == "status" and m.get("connected"))["connected"])   # first status may predate the link
            pr.wait_for(lambda m: m["type"] == "diagnostics")
        finally:
            rc = pr.stop()
        self.assertEqual(rc, 0)
        self.assertEqual(pr.bad_stdout, [], "stdout must contain only JSON lines")
        self.assertTrue(pr.history[-1]["type"] == "shutdown")
        err = "".join(pr.stderr)
        self.assertIn("USING TEST LINK FACTORY", err)      # logs are on stderr
        self.assertIn("UART link worker started", err)

    def test_stdout_only_json_even_if_libraries_print(self):
        pr = Proc()
        try:
            pr.wait_for(lambda m: m["type"] == "telemetry")
            time.sleep(0.3)
        finally:
            pr.stop()
        for line in pr.raw_lines:
            json.loads(line)                                # raises if any non-JSON line leaked

    def test_commands_ack_and_effect(self):
        pr = Proc()
        try:
            pr.wait_for(lambda m: m["type"] == "telemetry")
            pr.send({"type": "command", "id": 11, "command": "scenario warnings"})
            sent = pr.wait_for(lambda m: m["type"] == "command_status" and m["id"] == 11 and m["state"] == "sent")
            self.assertEqual(sent["command"], "scenario warnings")
            ack = pr.wait_for(lambda m: m["type"] == "command_status" and m["id"] == 11 and m["state"] == "ack")
            self.assertEqual(ack["result"], "ACK OK")
            t = pr.wait_for(lambda m: m["type"] == "telemetry" and m["scenario"] == 3)
            self.assertTrue(t["overheat_warning"] and t["oil_warning"] and t["abs_warning"])
            self.assertTrue(t["engine_warning"] and t["low_fuel_warning"] and t["seatbelt_warning"])
            self.assertTrue(t["battery_warning"] and t["coolant_level_warning"])
            pr.send({"type": "command", "id": 12, "command": "speed 120"})
            pr.wait_for(lambda m: m.get("id") == 12 and m.get("state") == "ack")
            t = pr.wait_for(lambda m: m["type"] == "telemetry" and m["scenario"] == 4 and m["speed_kph"] == 120.0)
            pr.send({"type": "command", "id": 13, "command": "hazard on"})
            pr.wait_for(lambda m: m.get("id") == 13 and m.get("state") == "ack")
            pr.wait_for(lambda m: m["type"] == "telemetry" and m["hazard"])
            for cmd in ("start", "stop", "full", "indicator left", "hazard auto"):
                cid = abs(hash(cmd)) % 1000 + 100
                pr.send({"type": "command", "id": cid, "command": cmd})
                pr.wait_for(lambda m, cid=cid: m.get("id") == cid and m.get("state") == "ack")
        finally:
            self.assertEqual(pr.stop(), 0)
        self.assertEqual(pr.bad_stdout, [])

    def test_rejected_and_invalid_input_do_not_kill_service(self):
        pr = Proc()
        try:
            pr.wait_for(lambda m: m["type"] == "telemetry")
            pr.send("this is not json")
            pr.wait_for(lambda m: m["type"] == "error" and m["code"] == "invalid_json")
            pr.send({"type": "command", "id": 1, "command": "speed 999"})
            r = pr.wait_for(lambda m: m.get("id") == 1 and m.get("state") == "rejected")
            self.assertIn("0..220", r["message"])
            pr.send({"type": "command", "id": 2, "command": "frobnicate"})
            pr.wait_for(lambda m: m.get("id") == 2 and m.get("state") == "rejected")
            pr.send({"type": "command", "id": 3, "command": 5})
            pr.wait_for(lambda m: m.get("id") == 3 and m.get("state") == "rejected")
            pr.send({"type": "weird"})
            pr.wait_for(lambda m: m["type"] == "error" and m["code"] == "unknown_message")
            pr.send({"type": "ping", "id": 9})
            pr.wait_for(lambda m: m["type"] == "pong" and m["id"] == 9)
        finally:
            self.assertEqual(pr.stop(), 0)

    def test_stm32_loss_and_recovery(self):
        mute = os.path.join(tempfile.mkdtemp(), "mute")
        pr = Proc(env={"MOCK_STM32_MUTE_FILE": mute})
        try:
            pr.wait_for(lambda m: m["type"] == "status" and m["connected"])
            open(mute, "w").close()
            idx = len(pr.history)
            st = pr.wait_for(lambda m: m["type"] == "status" and not m["connected"], timeout=4, since=idx)
            self.assertIn(st["stm32_status"], ("NO RESPONSE (TIMEOUT)", "CONNECTED", "WAITING FOR STM32"))
            n = len(pr.history)
            time.sleep(0.5)
            self.assertFalse([m for m in pr.history[n:] if m["type"] == "telemetry"], "no stale telemetry republished")
            os.remove(mute)
            idx = len(pr.history)
            pr.wait_for(lambda m: m["type"] == "status" and m["connected"] and m["recoveries"] >= 1, timeout=5, since=idx)
            self.assertTrue(pr.wait_for(lambda m: m["type"] == "telemetry" and m["connected"], since=idx))
        finally:
            self.assertEqual(pr.stop(), 0)

    def test_stdin_eof_triggers_clean_shutdown(self):
        pr = Proc()
        pr.wait_for(lambda m: m["type"] == "telemetry")
        self.assertEqual(pr.stop(via="eof"), 0)
        self.assertEqual(pr.history[-1]["type"], "shutdown")

    def test_link_unavailable_reported_without_crash(self):
        pr = Proc(env={"MOCK_STM32_OPEN_FAIL": "1"})        # SPI open fails every time
        try:
            err = pr.wait_for(lambda m: m["type"] == "error" and m["code"] == "link_open_failed")
            self.assertIn("unavailable", err["message"])
            st = pr.wait_for(lambda m: m["type"] == "status" and m["backend_state"] == "link_unavailable", timeout=4)
            self.assertFalse(st["connected"])
            pr.send({"type": "command", "id": 5, "command": "start"})
            r = pr.wait_for(lambda m: m.get("id") == 5)
            self.assertEqual(r["state"], "rejected")
            self.assertIsNone(pr.p.poll(), "service must stay alive (no restart loop)")
        finally:
            self.assertEqual(pr.stop(), 0)

    def test_real_link_without_uart_device(self):
        """No mock: this PC has no /dev/ttyAMA0 -> the real SerialLink fails to open and is reported, not crashed."""
        pr = Proc(mock=False)
        try:
            err = pr.wait_for(lambda m: m["type"] == "error" and m["code"] == "link_open_failed")
            self.assertTrue(err["message"])
        finally:
            self.assertEqual(pr.stop(), 0)
        self.assertEqual(pr.bad_stdout, [])


class MessageBuilderTests(unittest.TestCase):
    def _snap(self, **kw):
        st = VehicleState()
        st.update_telemetry(Telemetry(**kw))
        return st.snapshot()

    def test_conversions(self):
        s = self._snap(speed_dkmh=1275, rpm=4200, fuel_pm=785, coolant_dc=845, coolant_level=95, gear=GEAR_N,
                       ignition=2, sim_running=1, battery_mv=13812, scenario=2, sim_time_ms=9000)
        m = bs.build_telemetry_message(s, CommunicationMonitor().snapshot(), True)
        self.assertEqual((m["speed_kph"], m["rpm"], m["fuel_percent"], m["coolant_temp_c"]), (127.5, 4200, 78.5, 84.5))
        self.assertEqual((m["battery_voltage"], m["gear_label"], m["gear_protocol_code"]), (13.812, "N", 2))
        self.assertEqual((m["scenario"], m["sim_time_ms"], m["simulation_running"], m["ignition"]), (2, 9000, True, 2))

    def test_gear_labels(self):
        labels = []
        for g in range(9):
            labels.append(bs.build_telemetry_message(self._snap(gear=g), CommunicationMonitor().snapshot(), True)["gear_label"])
        self.assertEqual(labels, ["P", "R", "N", "1", "2", "3", "4", "5", "6"])

    def test_bitmaps(self):
        s = self._snap(telltale_bitmap=TT_LEFT | TT_HIGH_BEAM | TT_HAZARD | TT_ABS, warning_bitmap=WARN_OIL | WARN_ABS)
        m = bs.build_telemetry_message(s, CommunicationMonitor().snapshot(), True)
        self.assertTrue(m["left_indicator"] and m["high_beam"] and m["hazard"])
        self.assertFalse(m["right_indicator"])
        self.assertTrue(m["oil_warning"] and m["abs_warning"] and m["engine_warning"])
        self.assertFalse(m["overheat_warning"] or m["low_fuel_warning"] or m["battery_warning"])
        for bit, key in ((WARN_OVERHEAT, "overheat_warning"), (WARN_COOLANT_LEVEL, "coolant_level_warning"),
                         (WARN_LOW_FUEL, "low_fuel_warning"), (WARN_BATTERY, "battery_warning"),
                         (WARN_SEATBELT, "seatbelt_warning")):
            m = bs.build_telemetry_message(self._snap(warning_bitmap=bit), CommunicationMonitor().snapshot(), True)
            self.assertTrue(m[key], key)
            self.assertEqual(m["engine_warning"], bit in (WARN_OVERHEAT, WARN_COOLANT_LEVEL), key)

    def test_telltale_status_is_fallback_source(self):
        st = VehicleState()
        st.update_telltale(TelltaleStatus(TT_RIGHT, WARN_OIL, 1, 1))
        self.assertIsNone(bs.build_telemetry_message(st.snapshot(), CommunicationMonitor().snapshot(), True))
        st.update_telemetry(Telemetry(telltale_bitmap=0, warning_bitmap=0))
        m = bs.build_telemetry_message(st.snapshot(), CommunicationMonitor().snapshot(), True)
        self.assertFalse(m["right_indicator"])                # telemetry bitmap is primary

    def test_messages_are_strict_json(self):
        s = self._snap(speed_dkmh=100)
        json.dumps(bs.build_telemetry_message(s, CommunicationMonitor().snapshot(), True), allow_nan=False)
        json.dumps(bs.build_status_message(CommunicationMonitor().snapshot(), False, "running"), allow_nan=False)

    def test_vehicle_state_listeners(self):
        st = VehicleState()
        seen = []
        st.add_listener(seen.append)
        st.add_listener(lambda k: 1 / 0)                       # faulty listener must not break updates
        st.update_telemetry(Telemetry())
        st.update_telltale(TelltaleStatus())
        st.update_diag(DiagStatus())
        self.assertEqual(seen, ["telemetry", "telltale", "diag"])
        self.assertEqual((st.telemetry_count, st.telltale_count, st.diag_count), (1, 1, 1))


if __name__ == "__main__":
    unittest.main(verbosity=2)
