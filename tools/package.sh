#!/bin/sh
# Makes the zip for a GitHub release: program, manual and licences. Run build.sh first.
set -e
cd "$(dirname "$0")/.."; d=dist/gx068-pc; mkdir -p $d
cp build/win/gx068-pc.exe LICENSES.txt $d/; sed 's/$/\r/' tools/README.txt > $d/README.txt
{ printf '=== gx068-pc itself ===\n'; cat LICENSE; printf '\n\n'; cat LICENSES.txt; } > $d/LICENSES.txt
cd dist; rm -f gx068-pc-windows.zip; python3 -m zipfile -c gx068-pc-windows.zip gx068-pc/
