#!/usr/bin/env python3
"""END-TO-END (simulated radio) test of the whole Pi stack, with screenshots of the real QML dashboard.

    mock STM32 --UART frames--> backend_service.py --BLE notify--> [fake phone]
    [fake phone] --BLE write--> BleGattServer --> backend_service.py --IPC--> SpiBackend (C++) --> MotorcycleDataModel --> QML

SIMULATED: STM32 (tests/python/mock_stm32_link.py) and the whole BLE radio/BlueZ/phone (tests/python/fake_bluez.py).
REAL: motorcycle_cockpit (Qt 6, offscreen platform), backend_service.py, ble_gatt_server.py (D-Bus), SpiBackend, model, QML.
Nothing here ran on a Raspberry Pi or with a physical phone / STM32.

usage:  python3.12 e2e_ble_pipeline.py <build_dir> <output_dir> [python_with_dbus]
Writes PNG screenshots + a log; exit code 0 only if every check passed."""
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "python"))
import ble_test_support as ts  # noqa: E402

BUILD = os.path.abspath(sys.argv[1])
OUT = os.path.abspath(sys.argv[2])
PY = sys.argv[3] if len(sys.argv) > 3 else ts.DBUS_PYTHON
os.makedirs(OUT, exist_ok=True)
FAILS = []
LOG = open(os.path.join(OUT, "e2e_log.txt"), "w")


def log(msg):
    print(msg)
    LOG.write(msg + "\n")
    LOG.flush()


def check(cond, msg):
    log(("PASS  " if cond else "FAIL  ") + msg)
    if not cond:
        FAILS.append(msg)


NAV = {"type": "navigation", "instruction": "Turn right", "maneuver_type": "turn", "modifier": "right", "icon": "right",
       "road_name": "Park Street", "distance_to_maneuver_m": 250, "remaining_distance_m": 4800, "eta_minutes": 12,
       "step_index": 2, "total_steps": 8, "destination": "City Hall"}


def launch_app(bus, shot, delay_ms, extra=()):
    env = bus.env()
    env.update({"QT_QPA_PLATFORM": "offscreen", "PYTHONPATH": os.path.join(HERE, "..", "python"),
                "QT_LOGGING_RULES": "*.debug=false"})
    cmd = [os.path.join(BUILD, "motorcycle_cockpit"), "--windowed", "--size", "1280x720", "--source", "hardware",
           "--python", PY, "--backend-dir", os.path.join(BUILD, "backend"),
           "--backend-arg=--link-factory", "--backend-arg=mock_stm32_link:create",
           "--screenshot", shot, "--delay", str(delay_ms), *extra]
    return subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def run_scenario(name, script, delay_ms):
    """Start a fresh fake BlueZ + app, run `script(fake)` once the app advertises, wait for the screenshot."""
    bus = ts.PrivateBus()
    fake = ts.FakeBluez(bus)
    shot = os.path.join(OUT, name + ".png")
    if os.path.exists(shot):
        os.remove(shot)
    app = launch_app(bus, shot, delay_ms)
    t0 = time.monotonic()
    try:
        ts.wait_until(lambda: fake.state()["adv_registered"], 20, what="advertising")
        check(True, f"[{name}] backend advertising 'MVistaPi' via fake BlueZ ({time.monotonic() - t0:.1f}s after app start)")
        script(fake)
        out, _ = app.communicate(timeout=60)
        check(os.path.exists(shot) and os.path.getsize(shot) > 5000, f"[{name}] screenshot written ({os.path.basename(shot)})")
        LOG.write(f"--- app output [{name}] ---\n{out}\n")
        return fake.state(), out
    finally:
        if app.poll() is None:
            app.kill()
        fake.close()
        bus.close()


def s_waiting(fake):
    time.sleep(1.0)


def s_connected_only(fake):
    fake.cmd("connect", address="DC:A6:32:12:34:56", name="Pixel 8")
    time.sleep(0.8)


def s_ready_no_nav(fake):
    fake.cmd("connect", address="DC:A6:32:12:34:56", name="Pixel 8")
    fake.cmd("subscribe")
    time.sleep(0.5)


def s_ready_with_nav(fake):
    fake.cmd("connect", address="DC:A6:32:12:34:56", name="Pixel 8")
    fake.cmd("subscribe")
    time.sleep(0.5)
    fake.cmd("write_nav", text=json.dumps(NAV, separators=(",", ":")))
    ts.wait_until(lambda: len(fake.cmd("notifications")) >= 1, 8, what="vehicle notification")
    n = json.loads(fake.cmd("notifications")[-1])
    check(n.get("fuel_percent") == 80.0 and n.get("battery_voltage") == 13.8 and n.get("stale") is False,
          f"[ready_with_nav] BLE vehicle notification carries STM32 mock telemetry: {n}")


def s_arrived(fake):
    s_ready_with_nav(fake)
    a = dict(NAV, status="arrived", instruction="You have arrived", icon="none", distance_to_maneuver_m=0,
             remaining_distance_m=0, eta_minutes=0)
    fake.cmd("write_nav", text=json.dumps(a, separators=(",", ":")))
    time.sleep(0.4)


def s_disconnected_after_ready(fake):
    s_ready_with_nav(fake)
    time.sleep(2.2)            # let the pairing -> cockpit transition finish
    fake.cmd("disconnect")
    time.sleep(0.8)


def main():
    log(f"build={BUILD} python={PY}")
    run_scenario("1_pairing_waiting", s_waiting, 3500)
    run_scenario("2_pairing_phone_connected", s_connected_only, 3500)
    run_scenario("3_cockpit_waiting_for_navigation", s_ready_no_nav, 6000)
    run_scenario("4_cockpit_live_navigation", s_ready_with_nav, 6500)
    run_scenario("5_cockpit_arrived", s_arrived, 6500)
    run_scenario("6_cockpit_phone_disconnected", s_disconnected_after_ready, 7500)
    log("\nRESULT: " + ("ALL CHECKS PASSED" if not FAILS else f"{len(FAILS)} FAILED: {FAILS}"))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
