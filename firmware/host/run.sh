#!/usr/bin/env bash
# The game on the PC: autopilot + checks.  Needs plain gcc.
set -e
cd "$(dirname "$0")"
mkdir -p out
gcc -std=c11 -O2 -Wall -Wextra -I.. -I../lib -o out/test_jumper \
    test_jumper.c ../jumper.c ../screens.c ../lib/oled.c ../lib/proto.c ../lib/mirror.c
./out/test_jumper
