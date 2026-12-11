#!/bin/sh
# Command-line build of the firmware with arm-none-eabi-gcc (same sources, include paths, defines and
# linker script as the STM32CubeIDE "Debug" configuration). Use it to check that the tree builds
# without the IDE:    sh Tools/build_cli.sh [Debug|Release]      -> build_cli/<cfg>/CockpitDomainController.elf
# It always compiles from the CURRENT sources (the IDE's Debug/ folder is generated and is not used).
set -e
cd "$(dirname "$0")/.."
CFG=${1:-Debug}
OUT=build_cli/$CFG
rm -rf "$OUT"; mkdir -p "$OUT"
OPT="-O0 -g3"; [ "$CFG" = Release ] && OPT="-Os"
CPU="-mcpu=cortex-m4 -mfpu=fpv4-sp-d16 -mfloat-abi=hard -mthumb"
INC="-ICore/Inc -IApp/Inc -IDrivers/STM32F4xx_HAL_Driver/Inc -IDrivers/STM32F4xx_HAL_Driver/Inc/Legacy
 -IDrivers/CMSIS/Device/ST/STM32F4xx/Include -IDrivers/CMSIS/Include
 -IMiddlewares/Third_Party/FreeRTOS/Source/include -IMiddlewares/Third_Party/FreeRTOS/Source/portable/GCC/ARM_CM4F"
CFLAGS="$CPU -std=gnu11 -DUSE_HAL_DRIVER -DSTM32F446xx $OPT -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fdata-sections -fstack-usage $INC"
OBJS=""
for f in $(find App Core Drivers Middlewares -name '*.c' | sort) ; do
  o="$OUT/$(echo "$f" | tr '/' '_' ).o"
  arm-none-eabi-gcc $CFLAGS -c "$f" -o "$o"
  OBJS="$OBJS $o"
done
arm-none-eabi-gcc $CPU -x assembler-with-cpp -c Core/Startup/startup_stm32f446retx.s -o "$OUT/startup.o"
arm-none-eabi-gcc $CPU -T STM32F446RETX_FLASH.ld --specs=nosys.specs --specs=nano.specs -Wl,--gc-sections \
  -Wl,-Map="$OUT/CockpitDomainController.map" -Wl,--print-memory-usage $OBJS "$OUT/startup.o" -lc -lm \
  -o "$OUT/CockpitDomainController.elf"
arm-none-eabi-size "$OUT/CockpitDomainController.elf"
