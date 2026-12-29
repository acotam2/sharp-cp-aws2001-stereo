#!/bin/bash
# Compiles savetree and puttree for the speaker, without any libraries. Needs zig (pip install ziglang).
set -e
cd "$(dirname "$0")"
for t in savetree puttree; do
  ${ZIG:-python3 -m ziglang} cc -target arm-linux-musleabihf -mcpu=cortex_a53 -Os -Wall -static -s -o $t $t.c
done
