#!/bin/bash
# Puts the finished, portable player into bomi-build. Called by build.sh.
# Never touches your settings (bomi.ini, config, advanced-color.ini) or your downloads (downloads, older builds: vapoursynth).
set -e
qt=/ucrt64/qt5-static/share/qt5/qml
mkdir -p "$OUT/tools"
# without symbols. Not stripped in place: a virus scanner may still have the new file open
strip --strip-all -o "$BUILD/bomi.exe" "$WORK/build/bomi.exe"
if ! cp -f "$BUILD/bomi.exe" "$OUT/bomi.exe" || ! rm -f "$OUT/bomi-console.exe"; then
  echo "!!! Bomi is still running. Close it and start BUILD.bat again."; exit 1
fi
rm -rf "$OUT"/{shaders,QtQuick,QtQuick.2,skins,imports,translations}
mkdir -p "$OUT/QtQuick"
cp -r "$ROOT"/source/src/bomi/{skins,imports,shaders} "$OUT/"
cp -f "$DEPS"/shaders/* "$OUT/shaders/"             # downloaded: FSR, FSRCNNX, Anime4K
cp -r "$WORK/build/translations" "$OUT/"
# QtQuick.Controls 1 is embedded in static Qt 5.15; copying it to disk breaks its plugin lookup
cp -r $qt/QtQuick/{Layouts,Window.2} "$OUT/QtQuick/"
cp -r $qt/QtQuick.2 "$OUT/"
find "$OUT/QtQuick" "$OUT/QtQuick.2" \( -name '*.a' -o -name '*.prl' \) -delete
# unpacks the optional downloads
cp -f "$DEPS/7zip/x64/7za.exe" "$OUT/tools/"
cp -f "$DEPS/7zip/License.txt" "$OUT/tools/7-Zip-License.txt"
# keeps the symbols for gdb and shows log output; only DEBUG.bat uses it
cp -f "$WORK/build/bomi.exe" "$BUILD/bomi-console.exe"
python - "$(cygpath -m "$BUILD/bomi-console.exe")" <<'EOF'
import struct, sys
b = bytearray(open(sys.argv[1], 'rb').read())
struct.pack_into('<H', b, struct.unpack_from('<I', b, 0x3c)[0] + 24 + 68, 3)   # PE subsystem = console
open(sys.argv[1], 'wb').write(b)
EOF
# keep settings next to the exe, separate from any other bomi
[ -f "$OUT/bomi.ini" ] || printf '[app]\r\nuse-local-config=true\r\n\r\n[global]\r\nuse-local-config=true\r\n' > "$OUT/bomi.ini"
# portable means: only DLLs that Windows itself has
bad=$(objdump -p "$OUT/bomi.exe" | sed -n 's/^\s*DLL Name: //p' | sort -u | while read -r dll; do
  if [ -f "/ucrt64/bin/$dll" ]; then echo "$dll"; fi
done)
if [ -n "$bad" ]; then echo "!!! bomi.exe needs DLLs from MSYS2, it would not run on another PC: $bad"; exit 1; fi
