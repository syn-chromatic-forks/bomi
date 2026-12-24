#!/bin/bash
# Puts the finished, portable player into bomi-build. Called by build.sh.
# Never touches your settings (bomi.ini, config, advanced-color.ini) or the TensorRT engines (vapoursynth/trt-engines).
set -e
qt=/ucrt64/qt5-static/share/qt5/qml
mkdir -p "$OUT/vapoursynth/vs-plugins" "$OUT/QtQuick"
if ! cp -f "$WORK/build/bomi.exe" "$OUT/bomi.exe" || ! cp -f "$WORK/build/bomi.exe" "$OUT/bomi-console.exe"; then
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
# frame generation: VapourSynth + Python + RIFE, and TensorRT (~4 GB, so only copy what changed)
rsync -a "$DEPS/vapoursynth/runtime/" "$OUT/vapoursynth/"
rsync -a "$DEPS/vsmlrt/out/" "$OUT/vapoursynth/vs-plugins/"
# bomi.exe without debug info; bomi-console.exe keeps it for gdb and shows log output
strip --strip-debug "$OUT/bomi.exe"
python - "$(cygpath -m "$OUT/bomi-console.exe")" <<'EOF'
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
