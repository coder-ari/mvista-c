#!/usr/bin/env python3
"""Stage 1 - basic UART test (100 consecutive exchanges required).

  --mode text   (default) raw ASCII: Pi sends "HELLO STM32\\n", STM32 answers "HELLO PI\\n".
                Needs a firmware built with -DCDC_UART_BRINGUP_TEXT=1 (see docs/UART_MIGRATION.md).
  --mode frame  production firmware: Pi sends heartbeat frames, every one must be followed by valid STM32
                frames (telemetry streams on its own); also prints the STM32 UART/DMA error counters.

Exit code 0 only if ALL exchanges succeed."""
import argparse
import sys
import time

from _common import Session, acks, add_port_args, enc


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_port_args(p)
    p.add_argument("--mode", choices=("text", "frame"), default="text")
    p.add_argument("--count", type=int, default=100)
    p.add_argument("--timeout", type=float, default=0.5, help="per-exchange timeout (s)")
    a = p.parse_args()
    try:
        s = Session(a.port, a.baud)
    except Exception as e:  # noqa: BLE001
        print(f"FAIL cannot open {a.port}: {e}")
        return 2
    ok = 0
    t0 = time.monotonic()
    try:
        for i in range(a.count):
            if a.mode == "text":
                mark = len(s.raw)
                s.write_raw(b"HELLO STM32\n")
                end = time.monotonic() + a.timeout
                good = False
                while time.monotonic() < end:
                    if b"HELLO PI\n" in bytes(s.raw[mark:]):
                        good = True
                        break
                    time.sleep(0.002)
            else:
                n0 = s.count()
                s.send(enc.encode_host_ack(s.next_seq(), 0, 0, 0))
                good = s.wait(lambda f: True, a.timeout, n0) is not None
            ok += good
            print(f"exchange {i + 1:3d}/{a.count}: {'ok' if good else 'MISSING'}")
        st = s.driver.stats()
        print(f"\nbaud={a.baud} exchanges ok={ok}/{a.count} bytes_rx={st['bytes_rx']} bytes_tx={st['bytes_tx']} "
              f"decoder crc_errors={s.decoder.crc_errors} noise_bytes={s.decoder.noise_bytes} "
              f"elapsed={time.monotonic() - t0:.2f}s")
        if a.mode == "frame":
            d = s.diag()
            if d:
                print(f"STM32 counters: uart_errors(ORE/FE/NE)={d.spi_errors} dma_errors(+rx_overflow+tx_queue_overflow)="
                      f"{d.dma_errors} resyncs={d.incomplete_txn} crc_errors={d.crc_errors} seq_errors={d.seq_errors}")
                if d.spi_errors:
                    print("WARNING: USART errors reported - check wiring/baud error (docs/UART_MIGRATION.md)")
    finally:
        s.close()
    print("RESULT:", "PASS" if ok == a.count else "FAIL")
    return 0 if ok == a.count else 1


if __name__ == "__main__":
    sys.exit(main())
