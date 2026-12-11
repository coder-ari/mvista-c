"""TEST-ONLY fake backend: prints `hello`, then writes the `command` string of every received command to stdout verbatim.
Lets the C++ tests inject arbitrary IPC lines (ble_status, navigation, malformed ...) through the real QProcess plumbing."""
import json
import sys


def out(s):
    sys.stdout.write(s + "\n")
    sys.stdout.flush()


out(json.dumps({"type": "hello", "ipc_version": 1, "pid": 1}))
for line in sys.stdin:
    try:
        out(json.loads(line)["command"])
    except Exception:
        pass
