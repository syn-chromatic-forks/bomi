#!/bin/bash
# Builds Bomi into bomi-build. Started by BUILD.bat; can also be run from an MSYS2 UCRT64 shell.
#   (nothing)  build what is missing or changed
#   deps       only the dependencies
#   force      everything again from scratch (downloads are kept if their checksum matches)
# Everything else goes into build/, nothing is written to source/: Bomi compiles in a copy of it, build/work.
# Dependency stages run once: each leaves a stamp in build/stamps.
# To redo one, delete its stamp; when changing a stage, also change its name at the bottom of this file.
set -o pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); cd "$ROOT" || exit 1
case "$ROOT" in *\ *) echo "!!! The folder path must not contain spaces: $ROOT"; exit 1;; esac
[ "$MSYSTEM" = UCRT64 ] || { echo "!!! Run this through BUILD.bat or in an MSYS2 UCRT64 shell"; exit 1; }
BUILD=$ROOT/build; DEPS=$BUILD/deps; STAMPS=$BUILD/stamps; WORK=$BUILD/work; OUT=$ROOT/bomi-build
export ROOT BUILD DEPS WORK OUT
mkdir -p "$STAMPS" "$BUILD/logs" "$DEPS"

fail() { echo; echo "!!! '$1' FAILED, see build/logs/build.log"; exit 1; }
run() { # name, function
  echo; echo "=================== [$1] $(date +%T) ==================="
  ( set -e; $2 )   # not "( ... ) || fail": bash ignores set -e inside an || list
  [ $? = 0 ] || fail "$1"
}
stage() { # like run, but only once
  if [ -f "$STAMPS/$1.done" ]; then echo "--- [$1] already done, skipping"; return; fi
  run "$1" "$2" && touch "$STAMPS/$1.done"
}

# download $2 to $1 unless it is already there with the right sha256 ($3); verify either way
get() { [ -f "$1" ] && echo "$3  $1" | sha256sum -c - >/dev/null 2>&1 && return 0; curl -fL --retry 3 -o "$1" "$2" && echo "$3  $1" | sha256sum -c - ; }

# The .pc files of the built dependencies contain absolute paths. If this folder or MSYS2 moved, fix them.
relocate_deps() {
  local now old i f
  now=("$DEPS" "$(cygpath -m "$DEPS")" "$(cygpath -m / | sed 's#/*$##')")
  if [ -f "$DEPS/.location" ]; then
    mapfile -t old < "$DEPS/.location"
    if [ "${old[*]}" != "${now[*]}" ]; then
      echo "--- moved from ${old[1]}, fixing paths in the dependencies"
      for f in "$DEPS"/lib/pkgconfig/*.pc; do
        for i in 0 1 2; do sed -i "s#${old[i]}\([/[:space:]]\|\$\)#${now[i]}\1#g" "$f"; done
      done
    fi
  fi
  printf '%s\n' "${now[@]}" > "$DEPS/.location"
}

s_update() { pacman -Syuu --noconfirm --disable-download-timeout; pacman -Syuu --noconfirm --disable-download-timeout; }

s_packages() {
  pacman -S --needed --noconfirm --disable-download-timeout base-devel git rsync unzip perl patch autoconf automake libtool
  P=mingw-w64-ucrt-x86_64
  for p in toolchain pkgconf meson ninja dav1d ffnvcodec-headers qt5-static libass libdvdread libdvdnav libbluray x264 libvorbis libvpx lame nasm yasm fribidi freetype harfbuzz fontconfig python 7zip; do
    pacman -S --needed --noconfirm --disable-download-timeout $P-$p
  done
}

FFVER=7.1.4; PLVER=v7.387.0; MPVVER=v0.42.0
depenv() { export PKG_CONFIG_PATH=$DEPS/lib/pkgconfig:/ucrt64/lib/pkgconfig; export PKG_CONFIG="pkg-config --static"; }

s_chardet() {
  mkdir -p $DEPS/src; cd $DEPS/src
  if [ ! -d libchardet-1.0.4 ]; then
    get libchardet.tar.gz https://github.com/Joungkyun/libchardet/archive/refs/tags/1.0.4.tar.gz dcd388b2b885c338ddf0c83afa8b99cc9d9e55b1106cd0be03eb9d327fb73374
    tar xf libchardet.tar.gz && rm libchardet.tar.gz
  fi
  cd libchardet-1.0.4
  for f in config.guess config.sub; do   # the bundled ones don't know UCRT64
    find . -name $f -exec cp -f "$(ls /usr/share/automake-*/$f | tail -1)" {} \;
  done
  sed -i 's/__declspec(dllexport)//g; s/__declspec(dllimport)//g' src/chardet.h
  make distclean 2>/dev/null || true
  [ -x ./configure ] || autoreconf -fi
  CXXFLAGS="-O2 -DHAVE_DLL_EXPORT" ./configure --prefix=$DEPS --disable-shared --enable-static
  make -j$(nproc) && make install
  test -f $DEPS/lib/libchardet.a
}

s_ffmpeg7() {
  # AMD's encoder: only headers, the driver has the rest
  AMF=--disable-amf; pacman -S --needed --noconfirm mingw-w64-ucrt-x86_64-amf-headers && AMF=--enable-amf
  depenv; mkdir -p $DEPS/src; cd $DEPS/src
  if [ ! -d ffmpeg-$FFVER ]; then get ff.tar.xz https://ffmpeg.org/releases/ffmpeg-$FFVER.tar.xz 71f4aac3573ed9060489cb62526a6c7dda815ae10993789611acd7be9fa9fbf4 && tar xf ff.tar.xz && rm ff.tar.xz; fi
  cd ffmpeg-$FFVER
  make distclean 2>/dev/null || true
  ./configure --prefix=$DEPS --enable-gpl --disable-debug --disable-shared --enable-static \
    --enable-runtime-cpudetect --disable-doc --disable-programs --disable-avdevice --disable-devices \
    --disable-gnutls --enable-schannel --enable-libdav1d --enable-libx264 --enable-libvorbis --enable-libmp3lame \
    --enable-d3d11va --enable-dxva2 --enable-ffnvcodec --enable-nvdec --enable-nvenc $AMF --disable-vulkan --disable-vaapi --disable-vdpau \
    --disable-pthreads --enable-w32threads --target-os=mingw32 --pkg-config-flags=--static \
    --extra-cflags="-fzero-init-padding-bits=all -Wno-error=incompatible-pointer-types -Wno-error=int-conversion"
  make -j$(nproc) && make install
  test -f $DEPS/lib/libavcodec.a
}

s_libplacebo() {
  depenv; mkdir -p $DEPS/src; cd $DEPS/src
  [ -d libplacebo-$PLVER ] || git clone --depth 1 --branch $PLVER --recursive https://code.videolan.org/videolan/libplacebo.git libplacebo-$PLVER
  cd libplacebo-$PLVER; rm -rf build
  meson setup build --prefix=$DEPS --buildtype=release --default-library=static \
    -Dvulkan=disabled -Dopengl=enabled -Dd3d11=disabled -Dglslang=disabled -Dshaderc=disabled \
    -Dlcms=disabled -Dlibdovi=disabled -Dxxhash=disabled -Dunwind=disabled -Ddemos=false -Dtests=false
  ninja -C build && ninja -C build install
  test -f $DEPS/lib/libplacebo.a
}

s_libmpv() {
  depenv; mkdir -p $DEPS/src; cd $DEPS/src
  [ -d mpv-$MPVVER ] || git clone --depth 1 --branch $MPVVER https://github.com/mpv-player/mpv.git mpv-$MPVVER
  cd mpv-$MPVVER; rm -rf build
  rm -f $DEPS/lib/libmpv.a   # a failed build must not leave the old library behind
  # mpv 0.42 bug: vf_d3d11vpp (built with d3d-hwaccel) needs d3d11_helpers.c, which meson only
  # compiles when the d3d11 VO is on -> also compile it for d3d-hwaccel (idempotent)
  python - <<'PYEOF'
s = open('meson.build').read()
key = "features += {'d3d-hwaccel': d3d_hwaccel.allowed()}\n"
add = ("if features['d3d-hwaccel'] and not (features['d3d11'] or features['egl-angle-win32'] or (features['vulkan'] and win32))\n"
       "    sources += files('video/out/gpu/d3d11_helpers.c')\n"
       "    features += {'dxgi-debug-d3d11': cc.has_header_symbol('d3d11sdklayers.h', 'DXGI_DEBUG_D3D11')}\n"
       "endif\n")
assert key in s, 'mpv meson.build changed: d3d-hwaccel line not found'
if add not in s:
    s = s.replace(key, key + add, 1)
    open('meson.build', 'w', newline='\n').write(s)
PYEOF
  # bomi mpv patch (REMOVABLE for a D3D11/Qt 6 renderer: delete this block + the patch file, bump the stage):
  # standalone D3D11 device on the NVIDIA GPU for vf_d3d11vpp (RTX Video Super Resolution)
  git checkout -- video/hwdec.c video/mp_image_pool.c video/out/vo_libmpv.c video/filter/vf_d3d11vpp.c video/out/gpu/video.c
  patch -p1 < "$ROOT/scripts/patches/mpv-d3d11-standalone.patch"
  # for exporting (source/src/bomi/export): don't skip slow frames, and tell the time of each frame
  patch -p1 < "$ROOT/scripts/patches/mpv-offline-render.patch"
  # RTX Video: HDR in 10 bit, else NVIDIA's driver gets lost (and no assertion then); sideways videos are turned first
  patch -p1 < "$ROOT/scripts/patches/mpv-hdr-rtx.patch"
  grep -q 'add_standalone_d3d11' video/hwdec.c
  meson setup build --prefix=$DEPS --buildtype=release --default-library=static --prefer-static \
    -Dlibmpv=true -Dcplayer=false -Dlua=disabled -Djavascript=disabled -Dcplugins=disabled \
    -Dmanpage-build=disabled -Dhtml-build=disabled -Dpdf-build=disabled \
    -Dvulkan=disabled -Dshaderc=disabled -Dspirv-cross=disabled -Dd3d11=disabled \
    -Dgl=enabled -Dgl-win32=enabled -Dgl-dxinterop=enabled -Dd3d-hwaccel=enabled \
    -Duchardet=disabled -Dlibarchive=disabled -Drubberband=disabled -Dzimg=disabled \
    -Dvapoursynth=enabled -Dlcms2=disabled -Djpeg=disabled -Dsdl2-audio=disabled -Dsdl2-video=disabled \
    -Dlibbluray=enabled -Ddvdnav=enabled -Dvaapi=disabled -Dvdpau=disabled -Dcaca=disabled -Dsixel=disabled \
    -Dc_args="-fzero-init-padding-bits=all"
  ninja -C build && ninja -C build install
  test -f $DEPS/lib/libmpv.a
  pkg-config --static --libs mpv
}

# upscaler shaders (pinned + sha256-checked): FSR 1 port (MIT), FSRCNNX (LGPL), Anime4K v4.0.1 (MIT)
s_shaders() {
  d=$DEPS/shaders; mkdir -p $d/tmp; cd $d/tmp
  get FSR.glsl https://gist.githubusercontent.com/agyild/82219c545228d70c5604f865ce0b0ce5/raw/f69ed591614c72c75d1823d217aec5d743940183/FSR.glsl 9f178e6959025b4bf6cede2fab7c3bffd6c6893d1f0f445c0e0fb28def997442
  get FSRCNNX_x2_8-0-4-1.glsl https://github.com/igv/FSRCNN-TensorFlow/releases/download/1.1/FSRCNNX_x2_8-0-4-1.glsl e800dbc5c1c95185cc82216c597724533ff5f2880179f256eef600f03e8dc2ae
  get FSRCNNX_x2_16-0-4-1.glsl https://github.com/igv/FSRCNN-TensorFlow/releases/download/1.1/FSRCNNX_x2_16-0-4-1.glsl d5a24a271e5d9a3f7f7a053b150c460a44c25b3cf7f770857d57cc3a2e1c9965
  get a4k.zip https://github.com/bloc97/Anime4K/releases/download/v4.0.1/Anime4K_v4.0.zip 139cd282086457c5adc79caf7b75b8b825091d71c9b54958c18745fea62d7ed7
  unzip -o -q a4k.zip -d a4k
  curl -fL --retry 3 -o Anime4K-LICENSE.txt https://raw.githubusercontent.com/bloc97/Anime4K/master/LICENSE || true
  cp -f *.glsl a4k/*.glsl ..
  [ -f Anime4K-LICENSE.txt ] && cp -f Anime4K-LICENSE.txt ..
  cd .. && rm -rf tmp
  test -f FSR.glsl && test -f FSRCNNX_x2_16-0-4-1.glsl && test -f Anime4K_Upscale_CNN_x2_VL.glsl
  ls | wc -l
}

# VapourSynth headers for mpv. The runtime itself (frame generation) is an optional download inside Bomi:
# source/src/bomi/misc/addons.cpp
s_vapoursynth() {
  d=$DEPS/vapoursynth; mkdir -p $d/dl; cd $d/dl
  get vs.zip https://github.com/vapoursynth/vapoursynth/releases/download/R73/VapourSynth64-Portable-R73.zip 3326f10d0fdcdec45649a474cbc9810795ab3da422634d0f134bca6089afbb91
  rm -rf vs ../sdk; unzip -q -o vs.zip -d vs; cp -r vs/sdk ../sdk   # MSYS2's unzip: 'sdk/*' doesn't match subfolders
  mkdir -p $DEPS/lib/pkgconfig
  for n in vapoursynth vapoursynth-script; do
    # no 'prefix' variable: pkgconf on Windows relocates prefix to the .pc file's folder
    printf 'sdkdir=%s\nName: %s\nDescription: VapourSynth SDK (headers only; mpv loads VSScript.dll at run time)\nVersion: 73\nCflags: -I${sdkdir}/include/vapoursynth\nLibs:\n' "$d/sdk" "$n" > $DEPS/lib/pkgconfig/$n.pc
  done
  test -d ../sdk/include/vapoursynth
}

# Bomi unpacks its optional downloads with this (7-Zip, LGPL)
s_7zip() {
  d=$DEPS/7zip; mkdir -p $d; cd $d
  get 7z-extra.7z https://github.com/ip7z/7zip/releases/download/26.06/7z2606-extra.7z 396c180f12d2247c24b0b1fcd482c6fc2a2700f61211ffede1061dd971f5e104
  7z x -y -bd 7z-extra.7z x64/7za.exe License.txt >/dev/null
  test -f x64/7za.exe && test -f License.txt
}

s_bomi() {
  c=src/bomi/configure.pro; prep="$WORK/.prepare"   # .prepare: makefiles and translations have to be made (20 s)
  mkdir -p "$WORK"; cd "$WORK"
  # rsync keeps the file dates, so make only recompiles what changed
  changed=$(rsync -ai "$ROOT/source/" "$WORK/" | grep '^>f' || true)
  if [ ! -f src/bomi/Makefile.Release ] || grep -qvE '\.(cpp|qml|glsl)$' <<< "${changed:-none.cpp}"; then touch "$prep"; fi
  if [ -f build/bomi.exe ]; then
    if [ /var/lib/pacman/local -nt build/bomi.exe ]; then   # MSYS2 was updated, maybe the compiler too
      touch "$prep"; rm -rf build/bomi.exe src/bomi/release/stdafx.hpp.gch
    elif [ -n "$(find "$DEPS/lib" -name '*.a' -newer build/bomi.exe)" ]; then
      rm -f build/bomi.exe   # make doesn't know about the libraries
    fi
  fi
  export PKG_CONFIG_PATH="$DEPS/lib/pkgconfig:$PKG_CONFIG_PATH"
  # configure only when something it depends on changed: it rewrites configure.hpp, which recompiles a lot
  if [ ! -f $c ] || [ ! -f Makefile ] || [ -n "$(find configure Makefile.in $c.in "$DEPS/lib/pkgconfig" -newer $c)" ]; then
    touch "$prep"
    ./configure --release
    rm -rf src/bomi/release/stdafx.hpp.gch
  fi
  # GCC sometimes rejects its own precompiled header; then build that again and continue
  compile || { grep -q 'PCH files were found, but' "$BUILD/logs/build.log" && rm -rf src/bomi/release/stdafx.hpp.gch && compile; }
  test -f build/bomi.exe
}
compile() {
  if [ ! -f "$prep" ]; then make -C src/bomi -j$(nproc) release; return; fi
  make bomi; local result=$?
  if [ src/bomi/Makefile.Release -nt "$prep" ]; then rm -f "$prep"; fi   # prepared, even if the code has an error
  return $result
}

s_package() { bash scripts/package.sh; }

if [ "$1" = force ]; then rm -f "$STAMPS"/*.done; rm -rf "$WORK"; fi
stage update s_update
stage packages s_packages
relocate_deps
stage chardet s_chardet
stage ffmpeg7-r4 s_ffmpeg7
stage libplacebo-$PLVER s_libplacebo
stage vapoursynth-sdk-r1 s_vapoursynth
stage libmpv-$MPVVER-r17 s_libmpv
stage shaders-r1 s_shaders
stage 7zip-r1 s_7zip
[ "$1" = deps ] && { echo; echo "=== DEPENDENCIES READY $(date) ==="; exit 0; }
run bomi s_bomi
run package s_package
echo; echo "=== BOMI IS READY: $(cygpath -w "$OUT")\bomi.exe   $(date) ==="
