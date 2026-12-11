"""Host-side protocol tests (no hardware needed). Run:  python3 -m unittest -v  (from Tests/)"""
import os
import struct
import sys
import unittest
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "Raspberry_Pi"))

import packet_encoder as enc  # noqa: E402
from canonical_cases import canonical_frames  # noqa: E402
from communication_monitor import CommunicationMonitor  # noqa: E402
from crc32 import crc32  # noqa: E402
from packet_decoder import (BadCrc, BadLengthFrame, BadMagic, BadPayloadLength, BadVersion,  # noqa: E402
                            decode_frame)
from protocol import *  # noqa: E402,F401,F403
from vehicle_state import VehicleSnapshot, VehicleState  # noqa: E402
import main as app_main  # noqa: E402


class FakeClock:
    def __init__(self):
        self.t = 100.0

    def __call__(self):
        return self.t


def hdr(seq, ts=1000, flags=0):
    return Header(MAGIC, VERSION, MSG_VEHICLE_TELEMETRY, seq, 28, flags, ts)


class CrcTests(unittest.TestCase):
    VECTORS = [(b"", 0x00000000), (b"123456789", 0xCBF43926), (b"a", 0xE8B7BE43),
               (b"The quick brown fox jumps over the lazy dog", 0x414FA339),
               (bytes(256), 0x0D968558), (bytes(range(256)), 0x29058C73)]

    def test_known_vectors(self):
        for data, expect in self.VECTORS:
            self.assertEqual(crc32(data), expect, data[:10])

    def test_matches_zlib(self):
        import random
        rnd = random.Random(1)
        for n in (0, 1, 7, 64, 252, 1000):
            d = bytes(rnd.randrange(256) for _ in range(n))
            self.assertEqual(crc32(d), zlib.crc32(d))

    def test_incremental(self):
        self.assertEqual(crc32(b"56789", crc32(b"1234")), 0xCBF43926)


class HeaderTests(unittest.TestCase):
    def test_sizes(self):
        self.assertEqual(HEADER_SIZE + PAYLOAD_MAX + CRC_SIZE, FRAME_SIZE)
        self.assertEqual(HEADER_STRUCT.size, 16)

    def test_header_bytes(self):
        f = enc.encode_frame(MSG_REQUEST_FULL_STATE, 0xBEEF, b"", flags=0x0105, timestamp_ms=0x01020304)
        self.assertEqual(f[0:2], b"\x44\x43")          # magic 0x4344 little endian
        self.assertEqual(f[2], 1)                        # version
        self.assertEqual(f[3], 0x12)                     # message type
        self.assertEqual(f[4:6], b"\xEF\xBE")            # sequence LE
        self.assertEqual(f[6:8], b"\x00\x00")            # payload length
        self.assertEqual(f[8:10], b"\x05\x01")           # flags LE
        self.assertEqual(f[10:14], b"\x04\x03\x02\x01")  # timestamp LE
        self.assertEqual(f[14:16], b"\x00\x00")          # reserved
        self.assertEqual(len(f), 256)
        self.assertEqual(struct.unpack_from("<I", f, 252)[0], zlib.crc32(f[:252]))

    def test_padding_is_zero(self):
        f = enc.encode_frame(MSG_ACK, 1, Ack(1, 2, 3, 4).pack())
        self.assertEqual(f[16 + 8:252], bytes(252 - 24))


class PayloadTests(unittest.TestCase):
    def test_telemetry_layout(self):
        t = Telemetry(1250, 4200, 780, -50, 95, 6, 2, 1, 0x11223344, 0x55667788, 13800, 3, 0xAABBCCDD)
        p = t.pack()
        self.assertEqual(len(p), 28)
        self.assertEqual(struct.unpack_from("<H", p, 0)[0], 1250)
        self.assertEqual(struct.unpack_from("<H", p, 2)[0], 4200)
        self.assertEqual(struct.unpack_from("<h", p, 6)[0], -50)
        self.assertEqual((p[8], p[9], p[10], p[11]), (95, 6, 2, 1))
        self.assertEqual(struct.unpack_from("<I", p, 12)[0], 0x11223344)
        self.assertEqual(struct.unpack_from("<I", p, 16)[0], 0x55667788)
        self.assertEqual(struct.unpack_from("<H", p, 20)[0], 13800)
        self.assertEqual(p[22], 3)
        self.assertEqual(struct.unpack_from("<I", p, 24)[0], 0xAABBCCDD)
        self.assertEqual(Telemetry.unpack(p), t)

    def test_roundtrips(self):
        for obj in (TelltaleStatus(0x7FF, 0x7F, 1000, 1),
                    DiagStatus(*range(1, 14)), Ack(0x10, 0, 5, 6), ErrorMsg(4, 0x10, 9, 0xDEADBEEF),
                    Command(3, 2, 0x1234, 0xCAFEBABE), Config(1, 20)):
            self.assertEqual(type(obj).unpack(obj.pack()), obj)

    def test_sizes(self):
        self.assertEqual(len(TelltaleStatus().pack()), 12)
        self.assertEqual(len(DiagStatus().pack()), 48)
        for o in (Ack(), ErrorMsg(), Command(), Config()):
            self.assertEqual(len(o.pack()), 8)

    def test_short_payload_rejected(self):
        with self.assertRaises(ValueError):
            Telemetry.unpack(bytes(27))

    def test_command_builders(self):
        self.assertEqual(enc.cmd_set_scenario(3).pack()[:2], bytes([CMD_SET_SCENARIO, 3]))
        self.assertEqual(struct.unpack_from("<H", enc.cmd_set_speed_target(150).pack(), 2)[0], 150)
        self.assertEqual(enc.cmd_set_hazard_mode(1).arg0, 1)
        self.assertEqual(enc.cmd_set_indicator_mode(2).cmd, CMD_SET_INDICATOR_MODE)


class DecodeTests(unittest.TestCase):
    def setUp(self):
        self.good = enc.encode_frame(MSG_VEHICLE_TELEMETRY, 9, Telemetry(speed_dkmh=500).pack(), 0, 77)

    def test_valid(self):
        f = decode_frame(self.good)
        self.assertEqual(f.header.sequence, 9)
        self.assertEqual(f.header.timestamp_ms, 77)
        self.assertEqual(f.decode().speed_dkmh, 500)

    def test_invalid_magic(self):
        b = bytearray(self.good)
        b[0] ^= 0xFF
        with self.assertRaises(BadMagic):
            decode_frame(bytes(b))

    def test_invalid_version(self):
        b = bytearray(self.good)
        b[2] = 2
        with self.assertRaises(BadVersion):
            decode_frame(bytes(b))

    def test_invalid_payload_length(self):
        b = bytearray(self.good)
        struct.pack_into("<H", b, 6, 237)
        with self.assertRaises(BadPayloadLength):
            decode_frame(bytes(b))

    def test_invalid_crc(self):
        for idx in (20, 100, 251, 252, 255):
            b = bytearray(self.good)
            b[idx] ^= 0x01
            with self.assertRaises(BadCrc, msg=f"byte {idx}"):
                decode_frame(bytes(b))

    def test_wrong_frame_size(self):
        with self.assertRaises(BadLengthFrame):
            decode_frame(self.good[:255])

    def test_idle_bus_patterns_rejected(self):
        for fill in (0x00, 0xFF):
            with self.assertRaises(BadMagic):
                decode_frame(bytes([fill]) * 256)

    def test_max_payload_ok(self):
        f = enc.encode_frame(MSG_ACK, 1, bytes(range(236)))
        self.assertEqual(len(decode_frame(f).payload), 236)
        with self.assertRaises(ValueError):
            enc.encode_frame(MSG_ACK, 1, bytes(237))


class MonitorTests(unittest.TestCase):
    def setUp(self):
        self.clk = FakeClock()
        self.m = CommunicationMonitor(timeout_s=0.5, clock=self.clk)

    def test_sequence_ok_and_wrap(self):
        for s in (65533, 65534, 65535, 0, 1):
            self.assertTrue(self.m.on_valid_frame(hdr(s, ts=s + 1000 if s < 100 else 1000)).seq_ok)
        self.assertEqual(self.m.seq_errors, 0)

    def test_sequence_gap(self):
        self.m.on_valid_frame(hdr(10))
        v = self.m.on_valid_frame(hdr(14))
        self.assertFalse(v.seq_ok)
        self.assertEqual(v.lost_frames, 3)
        self.assertEqual((self.m.seq_errors, self.m.lost_frames), (1, 3))

    def test_duplicate_and_out_of_order(self):
        self.m.on_valid_frame(hdr(10))
        self.assertFalse(self.m.on_valid_frame(hdr(10)).seq_ok)
        self.m.on_valid_frame(hdr(11))
        self.assertFalse(self.m.on_valid_frame(hdr(9)).seq_ok)
        self.assertEqual(self.m.lost_frames, 0)

    def test_reset_by_boot_flag(self):
        self.m.on_valid_frame(hdr(500, ts=50000))
        v = self.m.on_valid_frame(hdr(0, ts=20, flags=FLAG_BOOT))
        self.assertTrue(v.reset_detected)
        self.assertEqual(self.m.stm32_resets, 1)
        self.assertEqual(self.m.seq_errors, 0)           # resync, not an error
        self.assertTrue(self.m.on_valid_frame(hdr(1, ts=40, flags=FLAG_BOOT)).seq_ok)
        self.assertEqual(self.m.stm32_resets, 1)          # BOOT flag still set: not a second reset

    def test_reset_by_timestamp_regression(self):
        self.m.on_valid_frame(hdr(500, ts=90000))
        self.assertTrue(self.m.on_valid_frame(hdr(501, ts=100)).reset_detected)

    def test_first_frame_with_boot_flag_is_not_a_reset(self):
        self.assertFalse(self.m.on_valid_frame(hdr(0, ts=10, flags=FLAG_BOOT)).reset_detected)

    def test_timeout_and_recovery(self):
        self.assertEqual(self.m.stm32_status(), "WAITING FOR STM32")
        self.m.on_valid_frame(hdr(1))
        self.assertEqual(self.m.stm32_status(), "CONNECTED")
        self.clk.t += 1.0
        self.assertEqual(self.m.stm32_status(), "NO RESPONSE (TIMEOUT)")
        self.assertEqual(self.m.spi_status(), "FAULT")
        self.m.on_timeout()
        self.m.on_valid_frame(hdr(2))
        self.assertEqual(self.m.recoveries, 1)
        self.assertEqual(self.m.consecutive_timeouts, 0)
        self.assertTrue(self.m.is_connected())

    def test_rate_and_error_status(self):
        for i in range(50):
            self.m.on_valid_frame(hdr(i))
            self.clk.t += 0.02
        self.assertAlmostEqual(self.m.rate_hz(), 50, delta=2)
        self.assertEqual(self.m.spi_status(), "HEALTHY")
        self.m.on_crc_error()
        self.assertEqual(self.m.spi_status(), "DEGRADED")
        self.clk.t += 6
        self.m.on_valid_frame(hdr(50))
        self.assertEqual(self.m.spi_status(), "HEALTHY")


class BitmapTests(unittest.TestCase):
    def test_all_telltale_bits(self):
        names = decode_bitmap(0x7FF, TELLTALE_NAMES)
        self.assertEqual(len(names), 11)
        self.assertEqual(decode_bitmap(TT_LEFT | TT_ABS, TELLTALE_NAMES), ["LEFT_INDICATOR", "ABS"])
        self.assertEqual(decode_bitmap(0, TELLTALE_NAMES), [])

    def test_all_warning_bits(self):
        self.assertEqual(len(decode_bitmap(0x7F, WARNING_NAMES)), 7)

    def test_bits_are_distinct(self):
        self.assertEqual(len(set(TELLTALE_NAMES)), 11)
        for bit in TELLTALE_NAMES:
            self.assertEqual(bin(bit).count("1"), 1)

    def test_gear_names(self):
        self.assertEqual([gear_name(i) for i in range(9)], ["P", "R", "N", "1", "2", "3", "4", "5", "6"])

    def test_snapshot_helpers_and_dashboard(self):
        st = VehicleState()
        st.update_telemetry(Telemetry(1250, 4200, 780, 840, 95, 6, 2, 1, TT_RIGHT | TT_ABS, WARN_OIL, 13800, 1, 5000))
        snap = st.snapshot()
        self.assertTrue(snap.telltale_on(TT_RIGHT))
        self.assertFalse(snap.telltale_on(TT_LEFT))
        self.assertTrue(snap.engine_warning)
        m = CommunicationMonitor()
        m.on_valid_frame(hdr(1024))
        text = app_main.format_dashboard(snap, m.snapshot())
        for needle in ("SPEED              : 125 km/h", "ENGINE RPM         : 4200 RPM", "GEAR               : 4",
                       "FUEL               : 78 %", "COOLANT            : 84 C", "BATTERY VOLTAGE    : 13.8 V",
                       "RIGHT INDICATOR    : ON", "LEFT INDICATOR     : OFF", "ABS                : ON",
                       "ENGINE WARNING     : ON", "LAST SEQUENCE      : 1024"):
            self.assertIn(needle, text)

    def test_dashboard_without_data_is_safe(self):
        text = app_main.format_dashboard(VehicleState().snapshot(), CommunicationMonitor().snapshot())
        self.assertIn("no telemetry received yet", text)


class GoldenTests(unittest.TestCase):
    def test_golden_frames_decode(self):
        for name, raw in canonical_frames().items():
            f = decode_frame(raw)
            self.assertEqual(len(raw), 256, name)
            f.decode()


if __name__ == "__main__":
    unittest.main(verbosity=2)
