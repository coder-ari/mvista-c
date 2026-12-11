"""TEST-ONLY fake backend that says hello and then hangs (no output, ignores stdin) -> watchdog test."""
import json, sys, time
sys.stdout.write(json.dumps({"type": "hello", "ipc_version": 1, "pid": 1}) + "\n"); sys.stdout.flush()
time.sleep(600)
