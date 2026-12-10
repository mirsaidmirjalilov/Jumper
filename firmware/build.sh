#!/usr/bin/env bash
# JUMPER - standalone build (Linux / macOS).  Needs arm-none-eabi-gcc on PATH,
# or ARM_GCC_BIN set to its bin folder.
set -e
cd "$(dirname "$0")"
P="${ARM_GCC_BIN:+$ARM_GCC_BIN/}"
"${P}arm-none-eabi-gcc" -mcpu=cortex-m0plus -mthumb -mfloat-abi=soft -DSTM32C031xx \
    -Os -g3 -std=c11 -Wall -Wextra -ffunction-sections -fdata-sections \
    -I. -Ilib -Icmsis *.c lib/*.c startup/startup.c \
    --specs=nano.specs -Tstartup/link.ld -Wl,--gc-sections -Wl,-Map=Main.map \
    -Wl,--print-memory-usage -o Main.elf -lm
"${P}arm-none-eabi-objcopy" -O ihex Main.elf Main.hex
"${P}arm-none-eabi-objcopy" -O binary Main.elf Main.bin
echo "Build OK: Main.elf, Main.hex, Main.bin"
