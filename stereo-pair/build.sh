#!/bin/bash
# Builds stereod and speakerd for the speaker: 32-bit ARM hard-float, glibc 2.23. Needs zig
# (pip install ziglang) and a static alsa-lib 1.2.12 in $PFX (see README.md).
set -e
cd "$(dirname "$0")"
PFX=${PFX:-/tmp/pfx} ZIG=${ZIG:-python3 -m ziglang} OUT=${1:-speaker}
CC="$ZIG cc -target arm-linux-gnueabihf.2.23 -mcpu=cortex_a53+neon -O2 -fno-sanitize=undefined -s"
$CC -ffast-math -DHAVE_ALSA -I"$PFX/include" -o "$OUT/stereod" src/stereod.c "$PFX/lib/libasound.a" -lm -lpthread -ldl -lrt
$CC -o "$OUT/speakerd" src/speakerd/*.c
