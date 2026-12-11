#!/bin/sh
# Host (PC) tests for the ADC integration. NOT hardware tests.
#  1. test_adc_conv      : App/Src/cdc_adc.c   (conversion maths, filter, fault tracking)
#  2. test_state_coexist : App/Src/vehicle_state.c + cdc_sim.c with a FreeRTOS stub (threads, real-time ticks):
#                          ADC values are never overwritten by the simulation, warnings/hysteresis follow the ADC.
set -e
cd "$(dirname "$0")"; R=../..
OUT=${TMPDIR:-/tmp}/cdc_adc_host
mkdir -p "$OUT"
CF="-std=gnu11 -Wall -Wextra -Wno-unused-parameter -g -O1 -pthread"
gcc $CF -I$R/App/Inc $R/App/Src/cdc_adc.c test_adc_conv.c -o "$OUT/conv"
gcc $CF -Iinc -I$R/App/Inc test_state_coexist.c $R/App/Src/vehicle_state.c $R/App/Src/cdc_sim.c $R/App/Src/cdc_protocol.c -o "$OUT/coexist"
echo "== conversion / filter / fault tracking =="; "$OUT/conv"
echo "== simulation coexistence + warnings =="; "$OUT/coexist"
