"""Pure-Python tests of the MVISTA BLE application protocol (no D-Bus, no BlueZ)."""
import json
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "Raspberry_Pi"))

import ble_protocol as bp  # noqa: E402


def nav(**kw):
    base = {"type": "navigation", "instruction": "Turn left", "maneuver_type": "turn", "modifier": "left", "icon": "left",
            "road_name": "Park Street", "distance_to_maneuver_m": 250, "remaining_distance_m": 4800, "eta_minutes": 12,
            "step_index": 2, "total_steps": 8, "destination": "Park Street"}
    base.update(kw)
    return json.dumps({k: v for k, v in base.items() if v is not None}, separators=(",", ":")).encode()


class UuidTests(unittest.TestCase):
    def test_uuids_match_the_android_client(self):
        self.assertEqual(bp.SERVICE_UUID, "12345678-1234-5678-1234-56789abcdef0")
        self.assertEqual(bp.NAVIGATION_CHAR_UUID, "12345678-1234-5678-1234-56789abcdef1")
        self.assertEqual(bp.VEHICLE_CHAR_UUID, "12345678-1234-5678-1234-56789abcdef2")
        self.assertEqual(bp.DEVICE_NAME, "MVistaPi")


class IconTests(unittest.TestCase):
    TABLE = [("turn", "left", "left"), ("turn", "sharp left", "left"), ("turn", "slight left", "slight-left"),
             ("turn", "right", "right"), ("turn", "sharp right", "right"), ("turn", "slight right", "slight-right"),
             ("turn", "straight", "straight"), ("turn", "uturn", "uturn"), ("continue", "straight", "straight"),
             ("depart", "right", "straight"), ("arrive", "left", "none"), ("new name", "", "straight"),
             ("roundabout", "right", "right"), ("end of road", "left", "left"), ("fork", "slight right", "slight-right"),
             ("", "", "straight"), ("turn", "LEFT", "left")]

    def test_table(self):
        for t, m, icon in self.TABLE:
            with self.subTest(type=t, modifier=m):
                self.assertEqual(bp.icon_for(t, m), icon)

    def test_vocabulary_is_closed(self):
        for t, m, icon in self.TABLE:
            self.assertIn(icon, bp.ICONS)


class NavigationParseTests(unittest.TestCase):
    def test_full_message(self):
        n = bp.parse_navigation(nav())
        self.assertEqual(n["type"], "navigation")
        self.assertTrue(n["active"])
        self.assertEqual(n["status"], "active")
        self.assertEqual(n["instruction"], "Turn left")
        self.assertEqual(n["icon"], "left")
        self.assertEqual(n["road_name"], "Park Street")
        self.assertEqual(n["distance_to_maneuver_m"], 250)
        self.assertEqual(n["remaining_distance_m"], 4800)
        self.assertEqual(n["eta_minutes"], 12)
        self.assertEqual((n["step_index"], n["total_steps"]), (2, 8))

    def test_minimal_message_and_icon_derivation(self):
        raw = json.dumps({"type": "navigation", "instruction": "Keep right", "maneuver_type": "fork",
                          "modifier": "slight right", "distance_to_maneuver_m": 80}).encode()
        n = bp.parse_navigation(raw)
        self.assertEqual(n["icon"], "slight-right")
        self.assertEqual(n["road_name"], "")
        self.assertEqual(n["remaining_distance_m"], 0)

    def test_idle_clears_navigation(self):
        n = bp.parse_navigation(b'{"type":"navigation","status":"idle"}')
        self.assertFalse(n["active"])
        self.assertEqual(n["status"], "idle")

    def test_arrived(self):
        n = bp.parse_navigation(nav(status="arrived", instruction="You have arrived", icon=None, distance_to_maneuver_m=0))
        self.assertTrue(n["active"])
        self.assertEqual(n["status"], "arrived")
        self.assertEqual(n["icon"], "none")

    def test_floats_are_rounded(self):
        n = bp.parse_navigation(nav(distance_to_maneuver_m=249.6, remaining_distance_m=4800.4))
        self.assertEqual((n["distance_to_maneuver_m"], n["remaining_distance_m"]), (250, 4800))

    def test_text_is_sanitised_and_truncated(self):
        n = bp.parse_navigation(nav(road_name="A\x00B\nC" + "x" * 200))
        self.assertNotIn("\x00", n["road_name"])
        self.assertNotIn("\n", n["road_name"])
        self.assertLessEqual(len(n["road_name"]), bp.MAX_TEXT_CHARS)

    def test_unicode_road_names(self):
        n = bp.parse_navigation(json.dumps({"type": "navigation", "instruction": "Turn right",
                                            "road_name": "MG Road – कल्याण",
                                            "distance_to_maneuver_m": 10}, ensure_ascii=False).encode("utf-8"))
        self.assertIn("क", n["road_name"])

    def test_rejections(self):
        bad = {
            "empty": b"", "not json": b"{nope", "binary": b"\xff\xfe\x00", "array": b"[1,2]", "scalar": b"42",
            "wrong type": nav(type="vehicle_data"), "no type": b'{"instruction":"x","distance_to_maneuver_m":1}',
            "no instruction": nav(instruction=None), "empty instruction": nav(instruction="   "),
            "instruction type": nav(instruction=5), "no distance": nav(distance_to_maneuver_m=None),
            "negative distance": nav(distance_to_maneuver_m=-1), "string distance": nav(distance_to_maneuver_m="250"),
            "bool distance": nav(distance_to_maneuver_m=True), "huge distance": nav(distance_to_maneuver_m=10 ** 12),
            "bad icon": nav(icon="teleport"), "bad status": nav(status="paused"),
            "nan": b'{"type":"navigation","instruction":"x","distance_to_maneuver_m":NaN}',
            "too long": b'{"type":"navigation","instruction":"' + b"a" * 600 + b'","distance_to_maneuver_m":1}',
            "road not string": nav(road_name=7), "negative eta": nav(eta_minutes=-3),
        }
        for name, raw in bad.items():
            with self.subTest(name):
                with self.assertRaises(bp.ProtocolError):
                    bp.parse_navigation(raw)

    def test_too_long_message_wording(self):
        with self.assertRaises(bp.ProtocolError) as cm:
            bp.parse_navigation(b"x" * 600)
        self.assertIn("too long", str(cm.exception))      # the GATT layer maps this to InvalidValueLength


class VehiclePayloadTests(unittest.TestCase):
    TEL = {"speed_kph": 65.04, "fuel_percent": 72.26, "battery_voltage": 13.84, "rpm": 3000}

    def test_live_payload_comes_from_telemetry(self):
        p = bp.build_vehicle_payload(self.TEL, True)
        self.assertEqual(p, {"type": "vehicle_data", "speed_kmh": 65.0, "fuel_percent": 72.3, "battery_voltage": 13.8,
                             "stm32_connected": True, "stale": False})

    def test_no_telemetry_is_stale(self):
        p = bp.build_vehicle_payload(None, False)
        self.assertEqual(p, {"type": "vehicle_data", "stm32_connected": False, "stale": True})
        self.assertNotIn("fuel_percent", p)

    def test_disconnected_never_replays_old_values(self):
        p = bp.build_vehicle_payload(self.TEL, False)
        self.assertTrue(p["stale"])
        self.assertNotIn("speed_kmh", p)
        self.assertNotIn("battery_voltage", p)

    def test_payload_fits_the_mtu_we_require(self):
        self.assertLessEqual(bp.worst_case_vehicle_payload_len(), 128)
        self.assertLessEqual(bp.worst_case_vehicle_payload_len() + 3, 247)


class NotifierTests(unittest.TestCase):
    def setUp(self):
        self.t = [100.0]
        self.n = bp.VehicleNotifier(0.5, 2.0, clock=lambda: self.t[0])

    def live(self, speed=10.0):
        return bp.build_vehicle_payload({"speed_kph": speed, "fuel_percent": 70, "battery_voltage": 13.8}, True)

    def test_nothing_until_offered(self):
        self.assertIsNone(self.n.poll())

    def test_first_offer_is_sent_immediately_then_rate_limited(self):
        self.n.offer(self.live(1))
        self.assertIsNotNone(self.n.poll())
        self.n.offer(self.live(2))
        self.t[0] += 0.2
        self.assertIsNone(self.n.poll())            # changed, but < 0.5 s since the last one
        self.t[0] += 0.4
        got = self.n.poll()
        self.assertIsNotNone(got)
        self.assertIn(b'"speed_kmh":2.0', got)

    def test_only_the_newest_value_is_kept(self):
        self.n.offer(self.live(1))
        self.n.poll()
        for s in range(2, 50):
            self.n.offer(self.live(s))
        self.t[0] += 0.6
        self.assertIn(b'"speed_kmh":49.0', self.n.poll())
        self.t[0] += 0.6
        self.assertIsNone(self.n.poll())            # unchanged -> nothing until keep-alive

    def test_keepalive(self):
        self.n.offer(self.live(1))
        self.n.poll()
        self.t[0] += 1.9
        self.assertIsNone(self.n.poll())
        self.t[0] += 0.2
        self.assertIsNotNone(self.n.poll())

    def test_reset_resends_current_state(self):
        self.n.offer(self.live(1))
        self.n.poll()
        self.n.reset()
        self.assertIsNotNone(self.n.poll())

    def test_rate_over_ten_seconds_at_50hz_input(self):
        sent = 0
        for i in range(500):                         # 10 s of 50 Hz telemetry with a changing speed
            self.n.offer(self.live(i % 7))
            self.t[0] += 0.02
            if self.n.poll():
                sent += 1
        self.assertLessEqual(sent, 22)               # <= ~2 Hz
        self.assertGreaterEqual(sent, 15)


if __name__ == "__main__":
    unittest.main()
