"""backend_service.py (real subprocess, mock STM32 UART link) + the real BLE GATT server + fake BlueZ/phone.

Chain under test:  mock STM32 frames -> UART worker -> VehicleState -> publisher -> BLE notification  (fake phone receives)
                   fake phone write -> BLE server validation -> queue -> IPC `navigation` on stdout
SIMULATED: the STM32 (mock link) and the BLE radio/BlueZ/phone (fake_bluez). REAL: backend_service, protocol decoding,
ble_gatt_server, D-Bus object model, IPC."""
import json
import os
import sys
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ble_test_support as ts  # noqa: E402
from test_backend_service import Proc  # noqa: E402

BUS = None


def setUpModule():
    global BUS
    if ts.CAN_RUN_BLE_TESTS:
        BUS = ts.PrivateBus()


def tearDownModule():
    if BUS:
        BUS.close()


NAV = {"type": "navigation", "instruction": "Turn right", "maneuver_type": "turn", "modifier": "right", "icon": "right",
       "road_name": "Park Street", "distance_to_maneuver_m": 250, "remaining_distance_m": 4800, "eta_minutes": 12,
       "step_index": 2, "total_steps": 8, "destination": "City Hall"}


@unittest.skipUnless(ts.CAN_RUN_BLE_TESTS, "needs python3 with dbus-python + PyGObject and dbus-daemon")
class BackendBleTests(unittest.TestCase):
    def setUp(self):
        self.fake = ts.FakeBluez(BUS)
        self.pr = Proc(ble=True, python=ts.DBUS_PYTHON, env=BUS.env())
        self.pr.p.args  # noqa: B018

    def tearDown(self):
        try:
            self.pr.stop()
        finally:
            self.fake.close()

    def ble_state(self, state, timeout=10):
        return self.pr.wait_for(lambda m: m["type"] == "ble_status" and m["state"] == state, timeout)

    def notifications(self):
        return [json.loads(n) for n in self.fake.cmd("notifications")]

    def test_full_flow_pairing_vehicle_data_and_navigation(self):
        pr, fake = self.pr, self.fake
        # 1. advertising, not connected
        adv = self.ble_state("advertising")
        self.assertTrue(adv["advertising"])
        self.assertFalse(adv["connected"] or adv["subscribed"] or adv["ready"])
        self.assertEqual(adv["device_name"], "MVistaPi")
        # 2. phone connects: connected but NOT ready
        fake.cmd("connect", address="11:22:33:44:55:66", name="Pixel 8")
        con = self.ble_state("connected")
        self.assertTrue(con["connected"])
        self.assertFalse(con["ready"])
        self.assertEqual(con["phone_name"], "Pixel 8")
        self.assertEqual(con["phone_address"], "11:22:33:44:55:66")
        # 3. CCCD subscription -> ready
        fake.cmd("subscribe")
        rdy = self.ble_state("ready")
        self.assertTrue(rdy["ready"] and rdy["subscribed"])
        # 4. fuel / battery / speed notifications equal the decoded STM32 telemetry (mock profile: 51 km/h, 80 %, 13.8 V)
        got = ts.wait_until(lambda: [n for n in self.notifications() if n.get("stale") is False], what="live notification")
        n = got[-1]
        self.assertEqual(n["type"], "vehicle_data")
        self.assertEqual((n["speed_kmh"], n["fuel_percent"], n["battery_voltage"]), (51.0, 80.0, 13.8))
        self.assertTrue(n["stm32_connected"])
        tel = pr.latest("telemetry")
        self.assertEqual((tel["speed_kph"], tel["fuel_percent"], tel["battery_voltage"]), (51.0, 80.0, 13.8))
        # rate limited (<= ~2 Hz + keepalive) even though telemetry arrives at 50 Hz
        fake.cmd("clear_notifications")
        time.sleep(3.0)
        self.assertLessEqual(len(self.notifications()), 8)
        # 5. speed change on the STM32 is visible on BLE
        pr.send({"type": "command", "id": 7, "command": "speed 120"})
        ts.wait_until(lambda: any(x.get("speed_kmh") == 120.0 for x in self.notifications()), 8,
                      what="commanded speed over BLE")
        # 6. navigation write -> IPC navigation message
        fake.cmd("write_nav", text=json.dumps(NAV, separators=(",", ":")))
        m = pr.wait_for(lambda m: m["type"] == "navigation")
        self.assertEqual((m["instruction"], m["icon"], m["road_name"]), ("Turn right", "right", "Park Street"))
        self.assertEqual((m["distance_to_maneuver_m"], m["remaining_distance_m"], m["eta_minutes"]), (250, 4800, 12))
        self.assertTrue(m["active"])
        # 7. invalid navigation: GATT error to the phone, IPC error, no navigation forwarded
        n_before = len([x for x in pr.history if x["type"] == "navigation"])
        rep = fake.cmd("write_nav", text="{broken", expect_ok=False)
        self.assertFalse(rep["ok"])
        pr.wait_for(lambda m: m["type"] == "error" and m["code"] == "ble_invalid_navigation")
        self.assertEqual(len([x for x in pr.history if x["type"] == "navigation"]), n_before)
        # 8. phone disconnects
        fake.cmd("disconnect")
        dis = self.ble_state("disconnected")
        self.assertFalse(dis["connected"] or dis["subscribed"] or dis["ready"])
        self.ble_state("advertising")
        self.assertEqual(pr.bad_stdout, [], "stdout must stay JSON-only")

    def test_stm32_unplugged_is_reported_as_stale_over_ble(self):
        """Live values first, then the STM32 goes silent (mute file = 'cable unplugged'): BLE must say stale, not replay."""
        import tempfile
        mute = os.path.join(tempfile.mkdtemp(), "mute")
        self.pr.stop()
        self.pr = Proc(ble=True, python=ts.DBUS_PYTHON, env={**BUS.env(), "MOCK_STM32_MUTE_FILE": mute})
        self.ble_state("advertising")
        self.fake.cmd("connect")
        self.ble_state("connected")
        self.fake.cmd("subscribe")
        self.ble_state("ready")
        ts.wait_until(lambda: any(n.get("stale") is False for n in self.notifications()), what="live data")
        open(mute, "w").close()
        ts.wait_until(lambda: self.notifications()[-1].get("stale") is True, 10, what="stale notification")
        last = self.notifications()[-1]
        self.assertFalse(last["stm32_connected"])
        self.assertNotIn("fuel_percent", last)
        os.remove(mute)                                          # plugged back in -> live again
        ts.wait_until(lambda: self.notifications()[-1].get("stale") is False, 10, what="live again")

    def test_no_stm32_means_stale_from_the_start(self):
        """A backend whose UART never delivers telemetry must never present values as live over BLE."""
        self.pr.stop()
        self.pr = Proc(ble=True, python=ts.DBUS_PYTHON, env={**BUS.env(), "MOCK_STM32_MUTE_FILE": __file__})
        self.ble_state("advertising")
        self.fake.cmd("connect")
        self.ble_state("connected")
        self.fake.cmd("subscribe")
        self.ble_state("ready")
        n = ts.wait_until(lambda: self.notifications(), what="a notification")[-1]
        self.assertTrue(n["stale"])
        self.assertFalse(n["stm32_connected"])
        self.assertNotIn("fuel_percent", n)

    def test_shutdown_unregisters_with_bluez_and_reports_stopped(self):
        pr, fake = self.pr, self.fake
        self.ble_state("advertising")
        self.assertTrue(fake.state()["adv_registered"])
        rc = pr.stop()
        self.assertEqual(rc, 0)
        st = fake.state()
        self.assertFalse(st["app_registered"])
        self.assertFalse(st["adv_registered"])
        self.assertEqual(pr.history[-1]["type"], "shutdown")
        self.assertTrue(any(m["type"] == "ble_status" and m["detail"] == "stopped" for m in pr.history))
        self.assertEqual(pr.bad_stdout, [])


class NoBleTests(unittest.TestCase):
    def test_no_ble_flag_reports_disabled_and_uart_still_works(self):
        pr = Proc(ble=False)
        try:
            st = pr.wait_for(lambda m: m["type"] == "ble_status")
            self.assertEqual(st["state"], "disabled")
            self.assertFalse(st["ready"])
            tel = pr.wait_for(lambda m: m["type"] == "telemetry" and m["connected"])
            self.assertEqual(tel["fuel_percent"], 80.0)
        finally:
            self.assertEqual(pr.stop(), 0)

    @unittest.skipIf(ts.CAN_RUN_BLE_TESTS, "only meaningful without a system bus")
    def test_missing_dbus_degrades_to_unavailable_not_a_crash(self):
        pr = Proc(ble=True)
        try:
            st = pr.wait_for(lambda m: m["type"] == "ble_status")
            self.assertEqual(st["state"], "unavailable")
            pr.wait_for(lambda m: m["type"] == "telemetry" and m["connected"])
        finally:
            self.assertEqual(pr.stop(), 0)


if __name__ == "__main__":
    unittest.main()
