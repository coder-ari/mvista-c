"""TEST-ONLY fake backend that exits immediately with a non-zero code (crash loop) or code 2 (config error)."""
import json, sys
sys.stdout.write(json.dumps({"type": "hello", "ipc_version": 1, "pid": 1}) + "\n"); sys.stdout.flush()
sys.exit(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
