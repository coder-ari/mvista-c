"""BleGattServer against the fake BlueZ (tests/python/fake_bluez.py) on a private D-Bus.

Proves: GATT application + advertisement registration (async, as BlueZ requires), connection / subscription state machine,
navigation writes + validation, vehicle read/notify and rate limiting, disconnect/re-advertise/reconnect, advertisement
fallback, bluetoothd restart, clean shutdown.  Does NOT prove anything about real radios or Android - see the guide.
Must run in an interpreter that has dbus-python + PyGObject (see ble_test_support.find_dbus_python)."""
import json
import os
import queue
import sys
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "..", "Raspberry_Pi"))

import ble_test_support as ts  # noqa: E402

BUS = None


def setUpModule():
    global BUS
    if not ts.IN_PROCESS_DBUS:
        return
    BUS = ts.PrivateBus()
    os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = BUS.address


def tearDownModule():
    if BUS:
        BUS.close()


@unittest.skipUnless(ts.IN_PROCESS_DBUS, "needs dbus-python + PyGObject + dbus-daemon in this interpreter")
class ServerTests(unittest.TestCase):
    def setUp(self):
        import ble_gatt_server as gs
        import ble_protocol as bp
        self.gs, self.bp = gs, bp
        self.fake = ts.FakeBluez(BUS)
        self.events = queue.Queue()
        self.server = None

    def tearDown(self):
        if self.server is not None:
            self.server.stop()
        self.fake.close()

    def start(self, **kw):
        self.server = self.gs.BleGattServer(self.events, **kw)
        self.server.start()
        return self.server

    def state(self):
        return self.server.status()["state"]

    def wait_state(self, state, timeout=8.0):
        ts.wait_until(lambda: self.state() == state, timeout, what=f"BLE state {state} (now {self.server.status()})")

    def wait_adv(self):
        self.start()
        self.wait_state("advertising")

    def connect_and_subscribe(self, addr="AA:BB:CC:DD:EE:01", name="Pixel 8", mtu=247):
        self.fake.cmd("connect", address=addr, name=name, mtu=mtu)
        self.wait_state("connected")
        self.fake.cmd("subscribe")
        self.wait_state("ready")

    def live(self, speed=50.0, fuel=70.0, batt=13.8):
        return self.bp.build_vehicle_payload({"speed_kph": speed, "fuel_percent": fuel, "battery_voltage": batt}, True)

    def notifications(self):
        return [json.loads(n) for n in self.fake.cmd("notifications")]

    # ---- registration / advertising --------------------------------------------------------------------------
    def test_registers_gatt_application_and_advertises(self):
        self.wait_adv()
        st = self.fake.state()
        self.assertTrue(st["app_registered"])
        self.assertTrue(st["adv_registered"])
        self.assertEqual(st["adv_props"]["Type"], "peripheral")
        self.assertEqual(st["adv_props"]["ServiceUUIDs"], ["12345678-1234-5678-1234-56789abcdef0"])
        self.assertEqual(st["adv_props"]["LocalName"], "MVistaPi")
        self.assertEqual(st["alias"], "MVistaPi")
        s = self.server.status()
        self.assertTrue(s["advertising"])
        self.assertFalse(s["connected"])
        self.assertFalse(s["subscribed"])
        self.assertFalse(s["ready"])                     # advertising alone is NEVER "connected"

    def test_gatt_object_tree_has_exact_uuids_and_flags(self):
        self.wait_adv()
        objs = self.fake.cmd("state")
        self.assertTrue(objs["app_registered"])
        import dbus
        # NO main loop on purpose: a DBusGMainLoop would attach this connection to the *default* GLib context that the
        # server's own thread is running, and the two threads would then race inside libdbus (heap corruption).
        bus = dbus.SystemBus(private=True)
        bus.set_exit_on_disconnect(False)       # libdbus default would exit(1) this whole test process on close()
        # ask the registered application directly (this is what BlueZ does)
        app = bus.get_object(self.fake.state()["app_sender"], "/org/mvista/app")
        managed = dbus.Interface(app, "org.freedesktop.DBus.ObjectManager").GetManagedObjects()
        chars = {str(v["org.bluez.GattCharacteristic1"]["UUID"]): [str(f) for f in v["org.bluez.GattCharacteristic1"]["Flags"]]
                 for v in managed.values() if "org.bluez.GattCharacteristic1" in v}
        svc = [v for v in managed.values() if "org.bluez.GattService1" in v][0]["org.bluez.GattService1"]
        self.assertEqual(str(svc["UUID"]), "12345678-1234-5678-1234-56789abcdef0")
        self.assertTrue(bool(svc["Primary"]))
        self.assertEqual(sorted(chars["12345678-1234-5678-1234-56789abcdef1"]), ["write", "write-without-response"])
        self.assertEqual(sorted(chars["12345678-1234-5678-1234-56789abcdef2"]), ["notify", "read"])
        bus.close()

    def test_advertisement_falls_back_to_smaller_packets(self):
        self.fake.cmd("reject_adv", count=2)
        self.start()
        self.wait_state("advertising")
        props = self.fake.state()["adv_props"]
        self.assertNotIn("LocalName", props)                 # 3rd variant: UUID only
        self.assertEqual(props["ServiceUUIDs"], ["12345678-1234-5678-1234-56789abcdef0"])

    def test_unavailable_when_bluez_is_not_running_then_recovers(self):
        self.fake.cmd("bluez_down")
        self.start()
        self.wait_state("unavailable")
        self.assertIn("bluetoothd", self.server.status()["detail"])
        self.fake.cmd("bluez_up")
        self.wait_state("advertising", timeout=12)

    def test_survives_bluetoothd_restart(self):
        self.wait_adv()
        self.connect_and_subscribe()
        self.fake.cmd("bluez_down")
        self.wait_state("unavailable")
        st = self.server.status()
        self.assertFalse(st["connected"])
        self.assertFalse(st["ready"])
        self.fake.cmd("bluez_up")
        self.wait_state("advertising", timeout=12)
        self.assertTrue(self.fake.state()["app_registered"])

    # ---- connection state machine ------------------------------------------------------------------------------
    def test_connect_then_subscribe_states(self):
        self.wait_adv()
        self.fake.cmd("connect", address="AA:BB:CC:DD:EE:01", name="Pixel 8")
        self.wait_state("connected")
        s = self.server.status()
        self.assertTrue(s["connected"])
        self.assertFalse(s["subscribed"])
        self.assertFalse(s["ready"])                          # connected but CCCD not written yet
        self.assertEqual(s["phone_name"], "Pixel 8")
        self.assertEqual(s["phone_address"], "AA:BB:CC:DD:EE:01")
        self.fake.cmd("subscribe")
        self.wait_state("ready")
        s = self.server.status()
        self.assertTrue(s["connected"] and s["subscribed"] and s["ready"])

    def test_status_events_are_emitted_in_order(self):
        self.wait_adv()
        self.connect_and_subscribe()
        states = [e["status"]["state"] for e in ts.drain(self.events) if e["kind"] == "status"]
        for a, b in zip(["advertising", "connected", "ready"], [s for s in states if s in ("advertising", "connected", "ready")]):
            self.assertEqual(a, b)

    def test_unsubscribe_leaves_connected(self):
        self.wait_adv()
        self.connect_and_subscribe()
        self.fake.cmd("unsubscribe")
        self.wait_state("connected")
        self.assertFalse(self.server.status()["subscribed"])

    def test_disconnect_reports_disconnected_and_readvertises(self):
        self.wait_adv()
        self.connect_and_subscribe()
        regs = self.fake.state()["adv_registrations"]
        self.fake.cmd("disconnect")
        self.wait_state("disconnected")
        s = self.server.status()
        self.assertFalse(s["connected"])
        self.assertFalse(s["subscribed"])
        self.assertFalse(s["ready"])
        self.assertEqual(s["phone_address"], "")
        self.wait_state("advertising", timeout=6)
        self.assertGreater(self.fake.state()["adv_registrations"], regs)    # advertising was restarted
        self.assertTrue(self.fake.state()["adv_registered"])

    def test_disconnect_when_bluez_also_sends_stopnotify(self):
        self.fake.cmd("stop_notify_on_disconnect", on=True)
        self.wait_adv()
        self.connect_and_subscribe()
        self.fake.cmd("disconnect")
        self.wait_state("disconnected")

    def test_reconnect_resubscribes_and_gets_current_state_immediately(self):
        self.wait_adv()
        self.connect_and_subscribe()
        self.server.publish_vehicle(self.live(speed=33.0))
        ts.wait_until(lambda: len(self.notifications()) >= 1, what="first notification")
        self.fake.cmd("disconnect")
        self.wait_state("advertising", timeout=6)
        self.fake.cmd("clear_notifications")
        self.connect_and_subscribe()
        got = ts.wait_until(lambda: self.notifications(), what="notification after reconnect")
        self.assertEqual(got[0]["speed_kmh"], 33.0)

    def test_second_central_does_not_steal_the_phone(self):
        self.wait_adv()
        self.fake.cmd("connect", address="AA:BB:CC:DD:EE:01", name="Phone A")
        self.wait_state("connected")
        self.fake.cmd("connect", address="AA:BB:CC:DD:EE:02", name="Keyboard")
        time.sleep(0.3)
        self.assertEqual(self.server.status()["phone_name"], "Phone A")

    # ---- vehicle characteristic --------------------------------------------------------------------------------
    def test_read_before_any_data_is_stale(self):
        self.wait_adv()
        self.fake.cmd("connect")
        self.wait_state("connected")
        v = json.loads(self.fake.cmd("read_vehicle"))
        self.assertEqual(v, {"type": "vehicle_data", "stm32_connected": False, "stale": True})

    def test_read_returns_latest_values(self):
        self.wait_adv()
        self.fake.cmd("connect")
        self.wait_state("connected")
        self.server.publish_vehicle(self.live(speed=61.0, fuel=44.0, batt=12.9))
        v = json.loads(self.fake.cmd("read_vehicle"))
        self.assertEqual((v["speed_kmh"], v["fuel_percent"], v["battery_voltage"]), (61.0, 44.0, 12.9))

    def test_no_notifications_before_subscription(self):
        self.wait_adv()
        self.fake.cmd("connect")
        self.wait_state("connected")
        self.server.publish_vehicle(self.live())
        time.sleep(0.9)
        self.assertEqual(self.notifications(), [])

    def test_notification_carries_the_published_values(self):
        self.wait_adv()
        self.connect_and_subscribe()
        self.server.publish_vehicle(self.live(speed=65.0, fuel=72.0, batt=13.8))
        got = ts.wait_until(lambda: [n for n in self.notifications() if n.get("fuel_percent") == 72.0], what="notification")
        self.assertEqual(got[0], {"type": "vehicle_data", "speed_kmh": 65.0, "fuel_percent": 72.0, "battery_voltage": 13.8,
                                  "stm32_connected": True, "stale": False})

    def test_notification_rate_is_limited(self):
        self.wait_adv()
        self.connect_and_subscribe()
        self.fake.cmd("clear_notifications")
        t0 = time.monotonic()
        i = 0
        while time.monotonic() - t0 < 3.0:                     # 3 s of a 100 Hz changing input
            i += 1
            self.server.publish_vehicle(self.live(speed=float(i % 200)))
            time.sleep(0.01)
        n = len(self.notifications())
        self.assertLessEqual(n, 9, f"{n} notifications in 3 s")       # <= ~2 Hz (+ the immediate one)
        self.assertGreaterEqual(n, 4)

    def test_stale_marker_is_notified_when_stm32_goes_away(self):
        self.wait_adv()
        self.connect_and_subscribe()
        self.server.publish_vehicle(self.live(speed=80.0))
        ts.wait_until(lambda: any(n.get("speed_kmh") == 80.0 for n in self.notifications()), what="live notification")
        self.server.publish_vehicle(self.bp.build_vehicle_payload(None, False))
        ts.wait_until(lambda: self.notifications()[-1].get("stale") is True, what="stale notification")
        last = self.notifications()[-1]
        self.assertNotIn("speed_kmh", last)
        self.assertFalse(last["stm32_connected"])

    def test_small_mtu_never_sends_truncated_json(self):
        self.wait_adv()
        self.fake.cmd("connect", mtu=23)
        self.wait_state("connected")
        self.fake.cmd("write_nav", text=json.dumps({"type": "navigation", "instruction": "x", "distance_to_maneuver_m": 1}),
                      mtu=23)                                    # BlueZ reports the MTU with every write/read
        self.fake.cmd("subscribe")
        self.server.publish_vehicle(self.live())
        time.sleep(0.8)
        self.assertEqual(self.notifications(), [])
        errors = [e for e in ts.drain(self.events) if e["kind"] == "error"]
        self.assertTrue(any(e["code"] == "ble_mtu_too_small" for e in errors))

    # ---- navigation characteristic ------------------------------------------------------------------------------
    def nav_text(self, **kw):
        m = {"type": "navigation", "instruction": "Turn left", "maneuver_type": "turn", "modifier": "left", "icon": "left",
             "road_name": "Park Street", "distance_to_maneuver_m": 250, "remaining_distance_m": 4800, "eta_minutes": 12,
             "step_index": 2, "total_steps": 8, "destination": "Park Street"}
        m.update(kw)
        return json.dumps(m, separators=(",", ":"))

    def navigation_events(self):
        return [e["message"] for e in ts.drain(self.events) if e["kind"] == "navigation"]

    def test_valid_navigation_write_reaches_the_backend_queue(self):
        self.wait_adv()
        self.fake.cmd("connect")
        self.wait_state("connected")
        ts.drain(self.events)
        self.fake.cmd("write_nav", text=self.nav_text())
        evs = ts.wait_until(self.navigation_events, what="navigation event")
        n = evs[0]
        self.assertEqual((n["instruction"], n["icon"], n["road_name"]), ("Turn left", "left", "Park Street"))
        self.assertEqual((n["distance_to_maneuver_m"], n["remaining_distance_m"], n["eta_minutes"]), (250, 4800, 12))

    def test_write_without_response_is_accepted(self):
        self.wait_adv()
        self.fake.cmd("connect")
        self.wait_state("connected")
        ts.drain(self.events)
        self.fake.cmd("write_nav", text=self.nav_text(), response=False)
        self.assertTrue(ts.wait_until(self.navigation_events, what="navigation event"))

    def test_invalid_json_is_rejected_with_a_gatt_error_and_reported(self):
        self.wait_adv()
        self.fake.cmd("connect")
        self.wait_state("connected")
        ts.drain(self.events)
        rep = self.fake.cmd("write_nav", text="{not json", expect_ok=False)
        self.assertFalse(rep["ok"])
        self.assertIn("org.bluez.Error.Failed", rep["result"])
        evs = ts.drain(self.events)
        self.assertFalse([e for e in evs if e["kind"] == "navigation"])
        self.assertTrue([e for e in evs if e["kind"] == "error" and e["code"] == "ble_invalid_navigation"])

    def test_oversized_write_is_rejected_with_invalid_value_length(self):
        self.wait_adv()
        self.fake.cmd("connect")
        self.wait_state("connected")
        rep = self.fake.cmd("write_nav", text="x" * 700, expect_ok=False)
        self.assertIn("InvalidValueLength", rep["result"])

    def test_bad_values_are_rejected_not_forwarded(self):
        self.wait_adv()
        self.fake.cmd("connect")
        self.wait_state("connected")
        ts.drain(self.events)
        for bad in (self.nav_text(icon="rocket"), self.nav_text(distance_to_maneuver_m=-5),
                    self.nav_text(instruction=""), '{"type":"vehicle_data"}'):
            rep = self.fake.cmd("write_nav", text=bad, expect_ok=False)
            self.assertFalse(rep["ok"], bad)
        self.assertFalse(self.navigation_events())
        # the server is still healthy afterwards
        self.fake.cmd("write_nav", text=self.nav_text())
        self.assertTrue(ts.wait_until(self.navigation_events, what="navigation event"))

    def test_navigation_write_binds_the_phone_without_a_connected_signal(self):
        """BlueZ passes options['device'] with every write: that alone identifies the phone."""
        self.wait_adv()
        self.fake.cmd("connect", address="AA:BB:CC:DD:EE:09", name="")
        self.wait_state("connected")
        self.fake.cmd("write_nav", text=self.nav_text())
        self.assertEqual(self.server.status()["phone_address"], "AA:BB:CC:DD:EE:09")

    # ---- shutdown ----------------------------------------------------------------------------------------------------
    def test_clean_shutdown_unregisters_everything(self):
        self.wait_adv()
        self.connect_and_subscribe()
        t0 = time.monotonic()
        self.server.stop()
        self.assertLess(time.monotonic() - t0, 4.0)
        st = self.fake.state()
        self.assertFalse(st["app_registered"])
        self.assertFalse(st["adv_registered"])
        self.assertEqual(self.server.status()["state"], "unavailable")
        self.assertEqual(self.server.status()["detail"], "stopped")
        self.assertIsNone(self.server._thread)
        self.server = None

    def test_stop_right_after_start_does_not_hang(self):
        self.start()
        self.server.stop()
        self.server = None

    def test_stop_is_idempotent(self):
        self.wait_adv()
        self.server.stop()
        self.server.stop()
        self.server = None


class NoDbusTests(unittest.TestCase):
    def test_null_server_reports_disabled(self):
        import ble_gatt_server as gs
        q = queue.Queue()
        s = gs.NullBleServer(q)
        s.start()
        s.publish_vehicle({"type": "vehicle_data"})
        s.stop()
        ev = q.get_nowait()
        self.assertEqual(ev["status"]["state"], "disabled")


if __name__ == "__main__":
    unittest.main()
