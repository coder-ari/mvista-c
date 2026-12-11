#!/bin/sh
# Host (PC) simulation of the real App/Src/{uart_transport,cdc_stream_parser,cdc_protocol,cdc_comm}.c against a
# model of USART1/DMA2 and a stub of the FreeRTOS notification API. NOT a hardware test. Needs gcc + pthreads.
# Usage: sh run.sh            (all scenarios, several seeds)        CDC_STRESS_FRAMES=100000 sh run.sh
set -e
cd "$(dirname "$0")"; R=../..
OUT=${TMPDIR:-/tmp}/cdc_uart_sim
gcc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -g -O1 -pthread -Iinc -I$R/App/Inc \
    sim.c $R/App/Src/uart_transport.c $R/App/Src/cdc_comm.c $R/App/Src/cdc_stream_parser.c $R/App/Src/cdc_protocol.c -o "$OUT"
rc=0
for seed in 1 2 3; do for n in 1 2 3 4 5 6 7 8 9 10; do "$OUT" $n $seed || rc=1; done; done
[ $rc -eq 0 ] && echo "ALL SCENARIOS PASSED" || echo "SOME SCENARIOS FAILED"
exit $rc
