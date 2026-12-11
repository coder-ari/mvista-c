"""TEST-ONLY fake backend: prints non-JSON noise and broken JSON between valid messages."""
import json, sys, time
def out(s): sys.stdout.write(s + "\n"); sys.stdout.flush()
out(json.dumps({"type": "hello", "ipc_version": 1, "pid": 1}))
out("Traceback (most recent call last): this is noise")
out('{"type":"telemetry","speed_kph":')
out(json.dumps({"type": "telemetry", "connected": True, "speed_kph": 42.0, "rpm": 2500, "fuel_percent": 60.0,
                "coolant_temp_c": 90.0, "battery_voltage": 13.5, "gear_protocol_code": 5, "left_indicator": False,
                "right_indicator": True, "high_beam": False, "abs_warning": False, "oil_warning": False,
                "engine_warning": False, "low_fuel_warning": False}))
for line in sys.stdin:      # stay alive until the parent closes stdin
    pass
