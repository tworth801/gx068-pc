#!/bin/sh
# Downloads the official SDL2 development package for MinGW and checks it. Only the 64-bit part is kept.
set -e
cd "$(dirname "$0")/../third_party"; V=2.32.10
[ -d sdl2-mingw/x86_64-w64-mingw32 ] && exit 0
curl -fL -o sdl2.tar.gz "https://github.com/libsdl-org/SDL/releases/download/release-$V/SDL2-devel-$V-mingw.tar.gz"
echo "83a5d74012311edc3c0d40ea6faecbe57ad692aa033fa5dc273cc937e3938ff2  sdl2.tar.gz" | sha256sum -c -
mkdir -p sdl2-mingw
tar xzf sdl2.tar.gz -C sdl2-mingw --strip-components=1 "SDL2-$V/x86_64-w64-mingw32" "SDL2-$V/LICENSE.txt"
rm sdl2.tar.gz
