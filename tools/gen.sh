#!/bin/sh
set -e
cd "$(dirname "$0")/.."; mkdir -p gen
cc -o gen/m68kmake third_party/Musashi/m68kmake.c
gen/m68kmake gen third_party/Musashi/m68k_in.c >/dev/null
