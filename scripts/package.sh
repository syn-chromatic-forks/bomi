#!/bin/bash
# Puts the finished, portable player into bomi-build. Called by build.sh.
# Never touches your settings (bomi.ini, config) or your downloads (downloads, older builds: vapoursynth).
set -e
qt=/ucrt64/qt5-static/share/qt5/qml
mkdir -p "$OUT/tools"
if [ ! -f "$BUILD/bomi.exe" ] || [ "$WORK/build/bomi.exe" -nt "$BUILD/bomi.exe" ]; then
  # portable means: only DLLs that Windows itself has
  bad=$(objdump -p "$WORK/build/bomi.exe" | sed -n 's/^\s*DLL Name: //p' | sort -u | while read -r dll; do
    if [ -f "/ucrt64/bin/$dll" ]; then echo "$dll"; fi
  done)
  if [ -n "$bad" ]; then echo "!!! bomi.exe needs DLLs from MSYS2, it would not run on another PC: $bad"; exit 1; fi
  # without symbols. Not stripped in place: a virus scanner may still have the new file open
  strip --strip-all -o "$BUILD/bomi.exe" "$WORK/build/bomi.exe"
fi
if ! cmp -s "$BUILD/bomi.exe" "$OUT/bomi.exe" && ! cp -f "$BUILD/bomi.exe" "$OUT/bomi.exe"; then
  echo "!!! Bomi is still running. Close it and start BUILD.bat again."; exit 1
fi
# opens only the export window, by starting bomi.exe
src="$ROOT/source/src/bomi-export/main.c"
if [ ! -f "$BUILD/bomi-export.exe" ] || [ "$src" -nt "$BUILD/bomi-export.exe" ]; then
  echo '1 ICON "bomi.ico"' > "$BUILD/bomi-export.rc"
  windres --include-dir "$ROOT/source/icons" "$BUILD/bomi-export.rc" -O coff -o "$BUILD/bomi-export.res"
  gcc -Os -s -static -municode -mwindows -o "$BUILD/bomi-export.exe" "$src" "$BUILD/bomi-export.res" -lshell32
fi
cmp -s "$BUILD/bomi-export.exe" "$OUT/bomi-export.exe" || cp -f "$BUILD/bomi-export.exe" "$OUT/bomi-export.exe"
# only copy what changed, and delete what is gone. Shaders: Bomi's own and the downloaded FSR, FSRCNNX, Anime4K
sync() { rsync -rt --delete "$@"; }
for d in skins imports; do sync "$ROOT/source/src/bomi/$d/" "$OUT/$d/"; done
sync "$ROOT/source/src/bomi/shaders/" "$DEPS/shaders/" "$OUT/shaders/"
sync "$WORK/build/translations/" "$OUT/translations/"
# QtQuick.Controls 1 is embedded in static Qt 5.15; copying it to disk breaks its plugin lookup
sync --exclude='*.a' --exclude='*.prl' $qt/QtQuick/Layouts $qt/QtQuick/Window.2 "$OUT/QtQuick/"
sync --exclude='*.a' --exclude='*.prl' $qt/QtQuick.2/ "$OUT/QtQuick.2/"
# unpacks the optional downloads
cp -f "$DEPS/7zip/x64/7za.exe" "$OUT/tools/"
cp -f "$DEPS/7zip/License.txt" "$OUT/tools/7-Zip-License.txt"
# keep settings next to the exe, separate from any other bomi
[ -f "$OUT/bomi.ini" ] || printf '[app]\r\nuse-local-config=true\r\n\r\n[global]\r\nuse-local-config=true\r\n' > "$OUT/bomi.ini"
