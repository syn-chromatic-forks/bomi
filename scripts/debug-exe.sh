#!/bin/bash
# Makes build/bomi-console.exe for DEBUG.bat: Bomi with symbols for gdb, and as a console program to show log output.
cd "$(dirname "$0")/.." || exit 1
from=build/work/build/bomi.exe; to=build/bomi-console.exe
[ -f $from ] || { echo "Run BUILD.bat first."; exit 1; }
if [ ! -f $to ] || [ $from -nt $to ]; then
  echo "Preparing the debug version..."
  python - $from $to <<'EOF' || exit 1
import struct, sys
b = bytearray(open(sys.argv[1], 'rb').read())
struct.pack_into('<H', b, struct.unpack_from('<I', b, 0x3c)[0] + 24 + 68, 3)   # PE subsystem = console
open(sys.argv[2], 'wb').write(b)
EOF
fi
cp -f $to bomi-build/
