#!/bin/sh
# Builds gx068-pc.exe on Linux. Debian/Ubuntu packages: build-essential cmake curl g++-mingw-w64-x86-64
set -e
cd "$(dirname "$0")"
sh tools/get_sdl.sh; sh tools/gen.sh
cmake -S . -B build/win -DCMAKE_TOOLCHAIN_FILE=mingw.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/win -j4
echo "Done: build/win/gx068-pc.exe"
