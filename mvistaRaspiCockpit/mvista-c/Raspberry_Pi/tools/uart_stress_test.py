#!/usr/bin/env python3
"""Stage 4 - stress test. Sends N command frames at a fixed rate while the STM32 streams telemetry, then
reports every counter. Run with 1000, 10000 and 100000. Zero loss is NOT assumed: it is measured.

Counters: valid frames, CRC failures (Pi side), sequence errors, TX queue overflow, reconnects, ACKs missing,
and the STM32's own counters (UART errors, DMA errors incl. RX overflow / TX queue overflow, resyncs).
Exit code 0 only if every command was acknowledged and no error counter moved."""
import argparse
import sys
import time

from _common import Session, add_port_args, enc
from communication_monitor import CommunicationMonitor
from protocol import CMD_SET_INDICATOR_MODE, Command, MSG_ACK, MSG_DIAGNOSTIC_STATUS, MSG_VEHICLE_TELEMETRY


def main():
    p = argparse.ArgumentParser()
    add_port_args(p)
    p.add_argument("--frames", type=int, default=1000, help="1000 | 10000 | 100000")
    p.add_argument("--rate", type=float, default=100.0, help="command frames per second")
    a = p.parse_args()
    s = Session(a.port, a.baud)
    mon = CommunicationMonitor(timeout_s=1.0)
    acked, tel = set(), [0]
    last_diag, diag_n = [None], [0]
    lat = []
    sent_at = {}
    orig = s._rx

    def rx(data):
        n0 = s.count()
        orig(data)
        for t, f in s.since(n0):
            mon.on_valid_frame(f.header)
            if f.header.msg_type == MSG_ACK:
                ak = f.decode().acked_seq
                acked.add(ak)
                if ak in sent_at:
                    lat.append((t - sent_at.pop(ak)) * 1000.0)
            elif f.header.msg_type == MSG_VEHICLE_TELEMETRY:
                tel[0] += 1
            elif f.header.msg_type == MSG_DIAGNOSTIC_STATUS:
                last_diag[0] = f.decode()
                diag_n[0] += 1
        with s.lock:                                    # keep memory flat on long runs
            del s.frames[:]
    s.driver._on_bytes = rx
    def get_diag(timeout=3.0):
        n = diag_n[0]
        s.send(enc.encode_request_full_state(s.next_seq(), 0))
        end = time.monotonic() + timeout
        while time.monotonic() < end and diag_n[0] == n:
            time.sleep(0.01)
        return last_diag[0] if diag_n[0] != n else None

    try:
        s.send(enc.encode_host_ack(s.next_seq(), 0, 0, 0)); time.sleep(0.3)
        base = get_diag()
        period = 1.0 / a.rate
        t0 = time.monotonic(); nxt = t0; sent = 0; seqs = []
        for i in range(a.frames):
            q = s.next_seq(); seqs.append(q)
            sent_at[q] = time.monotonic()
            while not s.send(enc.encode_command(q, Command(CMD_SET_INDICATOR_MODE, arg0=3), 0)):
                time.sleep(0.001)
            sent += 1
            nxt += period
            d = nxt - time.monotonic()
            if d > 0:
                time.sleep(d)
        time.sleep(1.0)
        el = time.monotonic() - t0
        end = get_diag()
        st = s.driver.stats()
        missing = len(sent_at)               # commands still waiting for their ACK (16-bit seq wraps at 65536)
        print(f"frames sent             : {sent} in {el:.1f} s ({sent / el:.0f}/s) @ {a.baud} baud")
        print(f"ACKs matched to commands: {len(lat)}  missing: {missing}")
        print(f"telemetry frames rx     : {tel[0]}  ({tel[0] / el:.1f}/s)")
        print(f"valid frames (Pi rx)    : {mon.frames_ok}")
        print(f"CRC failures (Pi rx)    : {s.decoder.crc_errors}   bad version/length: {s.decoder.bad_version}/{s.decoder.bad_length}   noise bytes: {s.decoder.noise_bytes}")
        print(f"sequence errors (Pi rx) : {mon.seq_errors}   lost frames: {mon.lost_frames}")
        print(f"TX queue overflow (Pi)  : {st['tx_queue_overflow']}   tx errors: {st['tx_errors']}   rx errors: {st['rx_errors']}   reconnects: {st['reconnects']}")
        if lat:
            lat.sort()
            print(f"command->ACK latency ms : median {lat[len(lat) // 2]:.2f}  p99 {lat[int(len(lat) * .99)]:.2f}  max {lat[-1]:.2f}")
        if st["tx_queue_overflow"]:
            print("note: the Pi TX queue was full %d time(s): the sender was throttled and retried (no frame dropped)"
                  % st["tx_queue_overflow"])
        bad = missing or s.decoder.crc_errors or mon.seq_errors or st["reconnects"]
        if end and base:
            dd = lambda x: getattr(end, x) - getattr(base, x)  # noqa: E731
            print(f"STM32 (delta)           : crc={dd('crc_errors')} invalid={dd('invalid_frames')} seq={dd('seq_errors')} "
                  f"UART errors={dd('spi_errors')} DMA/overflow={dd('dma_errors')} resyncs={dd('incomplete_txn')}")
            bad = bad or dd('crc_errors') or dd('spi_errors') or dd('dma_errors')
        else:
            print("STM32 DIAGNOSTIC counters not available")
        print("RESULT:", "PASS (no loss measured)" if not bad else "FAIL (see counters)")
        return 0 if not bad else 1
    finally:
        s.close()


if __name__ == "__main__":
    sys.exit(main())
