#!/usr/bin/env python3
"""Stage 3 - protocol validation against the STM32 (or tools/fake_stm32_pty.py).

Cases: valid frame, invalid magic, invalid version, invalid length, incorrect CRC, duplicate sequence,
missing sequence, partial frame, multiple consecutive frames, random noise between frames.
Uses HMI command SET_INDICATOR_MODE(auto) as the probe (harmless) and the STM32's DIAGNOSTIC counters."""
import argparse
import random
import sys
import time

from _common import MSG_ERROR, Session, acks, add_port_args, enc
from protocol import CMD_SET_INDICATOR_MODE, Command, ERR_BAD_CRC, ST_OK


def probe(seq):
    return enc.encode_command(seq, Command(CMD_SET_INDICATOR_MODE, arg0=3), 0)


class Suite:
    def __init__(self, s):
        self.s, self.results = s, []

    def check(self, name, cond, detail=""):
        self.results.append((name, bool(cond)))
        print(f"  [{'PASS' if cond else 'FAIL'}] {name} {detail}")

    def acked(self, seq, timeout=1.0, start=0):
        return self.s.wait(lambda f: f.header.msg_type == 0x20 and f.decode().acked_seq == seq, timeout, start) is not None

    def no_ack(self, seq, start, timeout=0.4):
        time.sleep(timeout)
        return not acks(self.s.since(start), seq)


def main():
    p = argparse.ArgumentParser()
    add_port_args(p)
    a = p.parse_args()
    s = Session(a.port, a.baud)
    T = Suite(s)
    rnd = random.Random(1)
    try:
        s.send(enc.encode_host_ack(s.next_seq(), 0, 0, 0)); time.sleep(0.2)
        base = s.diag()
        T.check("STM32 reachable (DIAGNOSTIC received)", base is not None)
        if base is None:
            return 2

        i = s.count(); q = s.next_seq(); s.write_raw(probe(q))
        T.check("valid frame -> ACK(OK)", T.acked(q, start=i) and acks(s.since(i), q)[0].status == ST_OK)

        i = s.count(); f = bytearray(probe(s.next_seq())); f[0] = 0x45; s.write_raw(f)
        T.check("invalid magic -> ignored (no ACK)", T.no_ack(s.seq - 1, i))
        i = s.count(); q = s.next_seq(); s.write_raw(probe(q))
        T.check("  ... and the stream is still alive", T.acked(q, start=i))

        i = s.count(); f = bytearray(probe(s.next_seq())); f[2] = 2; s.write_raw(f)
        T.check("invalid version -> not executed", T.no_ack(s.seq - 1, i))
        i = s.count(); f = bytearray(probe(s.next_seq())); f[6:8] = (255).to_bytes(2, "little"); s.write_raw(f)
        T.check("invalid length -> not executed", T.no_ack(s.seq - 1, i))

        time.sleep(0.1)
        i = s.count(); bad = s.next_seq(); f = bytearray(probe(bad)); f[20] ^= 0x01; s.write_raw(f)
        e = s.wait(lambda fr: fr.header.msg_type == MSG_ERROR, 1.0, i)
        T.check("incorrect CRC -> ERROR(BAD_CRC) naming the sequence",
                e is not None and e.decode().error_code == ERR_BAD_CRC and e.decode().offending_seq == bad)

        s.seq = (s.seq + 1) & 0xFFFF; i = s.count(); q = s.next_seq()    # skip one number: MISSING sequence
        s.write_raw(probe(q))
        T.check("missing sequence -> still executed (ACK), counted", T.acked(q, start=i))
        i = s.count(); s.write_raw(probe(q)); time.sleep(0.4)             # DUPLICATE
        T.check("duplicate sequence -> not executed again", len(acks(s.since(i), q)) == 0)

        i = s.count(); q1 = s.next_seq(); q2 = s.next_seq()
        s.write_raw(probe(q1)[:100]); time.sleep(0.05); s.write_raw(probe(q2))
        T.check("partial frame followed by a complete frame -> complete frame executed", T.acked(q2, start=i))

        i = s.count(); qs = [s.next_seq() for _ in range(10)]
        s.write_raw(b"".join(probe(q) for q in qs))
        T.check("10 back-to-back frames in one write -> 10 ACKs",
                s.wait(lambda fr: False, 0.8, i) is None and all(len(acks(s.since(i), q)) == 1 for q in qs))

        i = s.count(); qs = []
        for _ in range(5):
            noise = bytes(rnd.choice([0x44, 0x43, 0x01, rnd.randrange(256)]) for _ in range(rnd.randint(1, 200)))
            q = s.next_seq(); qs.append(q); s.write_raw(noise + probe(q))
        time.sleep(0.8)
        T.check("random noise before each frame -> all 5 frames executed", all(len(acks(s.since(i), q)) == 1 for q in qs))

        end = s.diag()
        T.check("STM32 counted the bad CRC", end.crc_errors >= base.crc_errors + 1, f"({base.crc_errors} -> {end.crc_errors})")
        T.check("STM32 counted sequence errors", end.seq_errors >= base.seq_errors + 2, f"({base.seq_errors} -> {end.seq_errors})")
        T.check("no UART hardware errors", end.spi_errors == base.spi_errors, f"(USART errors {end.spi_errors})")
    finally:
        s.close()
    bad = [n for n, ok in T.results if not ok]
    print(f"\n{len(T.results) - len(bad)}/{len(T.results)} checks passed")
    print("RESULT:", "PASS" if not bad else "FAIL")
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
