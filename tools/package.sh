#!/bin/sh
# Makes the zip for a GitHub release: program, manual, licences and launcher file. Run build.sh first.
# Usage: tools/package.sh 1.1.0
set -e
cd "$(dirname "$0")/.."; v=${1:?version, for example 1.1.0}; z=gx068-pc-$v-windows-x64.zip; d=dist/gx068-pc; mkdir -p $d
cp build/win/gx068-pc.exe LICENSES.txt recomplauncher.json $d/; sed 's/$/\r/' tools/README.txt > $d/README.txt
{ printf '=== gx068-pc itself ===\n'; cat LICENSE; printf '\n\n'; cat LICENSES.txt; } > $d/LICENSES.txt
cd dist; rm -f $z; python3 -m zipfile -c $z gx068-pc/
