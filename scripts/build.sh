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
  for p in toolchain pkgconf meson ninja dav1d ffnvcodec-headers qt5-static libass libdvdread libdvdnav libbluray x264 libvorbis libvpx lame gnutls nasm yasm fribidi freetype harfbuzz fontconfig python 7zip; do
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
  depenv; mkdir -p $DEPS/src; cd $DEPS/src
  if [ ! -d ffmpeg-$FFVER ]; then get ff.tar.xz https://ffmpeg.org/releases/ffmpeg-$FFVER.tar.xz 71f4aac3573ed9060489cb62526a6c7dda815ae10993789611acd7be9fa9fbf4 && tar xf ff.tar.xz && rm ff.tar.xz; fi
  cd ffmpeg-$FFVER
  make distclean 2>/dev/null || true
  ./configure --prefix=$DEPS --enable-gpl --disable-debug --disable-shared --enable-static \
    --enable-runtime-cpudetect --disable-doc --disable-programs --disable-avdevice --disable-devices \
    --enable-gnutls --enable-libdav1d --enable-libx264 --enable-libvorbis --enable-libmp3lame \
    --enable-d3d11va --enable-dxva2 --enable-ffnvcodec --enable-nvdec --disable-vulkan --disable-vaapi --disable-vdpau \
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
  git checkout -- video/hwdec.c video/mp_image_pool.c && patch -p1 < "$ROOT/scripts/patches/mpv-d3d11-standalone.patch"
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

# frame generation runtime (portable VapourSynth R73 + embedded Python 3.12 + RIFE ncnn-Vulkan plugin + RIFE 4.6 model)
# runtime goes to bomi-build/vapoursynth (mpv loads VSScript.dll at run time, bomi sets VSSCRIPT_PATH + DLL dir)
s_vapoursynth() {
  d=$DEPS/vapoursynth; mkdir -p $d/dl; cd $d/dl
  get vs.zip https://github.com/vapoursynth/vapoursynth/releases/download/R73/VapourSynth64-Portable-R73.zip 3326f10d0fdcdec45649a474cbc9810795ab3da422634d0f134bca6089afbb91
  get py.zip https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip 4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3
  get librife_windows_x86-64.dll https://github.com/styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/releases/download/r9_mod_v33/librife_windows_x86-64.dll 36a25b471be88e6f915320c818022dc8657dd9beac22a8c3158bd7f4260cc410
  get flownet.bin https://raw.githubusercontent.com/styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/r9_mod_v33/models/rife-v4.6_ensembleFalse/flownet.bin 03393cf14fe6d0af015d24d93bae1e5925f2828cb3b6555300a132643c617aa5
  # VCOMP140.DLL (OpenMP runtime needed by the RIFE plugin), Microsoft VC++ redistributable from the msvc-runtime wheel
  get msvcrt.whl https://files.pythonhosted.org/packages/98/33/be9ef68901200813fc174a06758b4ae48ca4eb58fa783280dd879d5fd048/msvc_runtime-14.51.36231-cp312-cp312-win_amd64.whl 89f70d1a37bb64164cdb09d02dd82d6b1400e1310be2995b4ed5a9f23efe2222
  get flownet.param https://raw.githubusercontent.com/styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/r9_mod_v33/models/rife-v4.6_ensembleFalse/flownet.param ae9b08af43fba97e27aa2c40c04c35b1a75f637b2d2b01a941fa94361ab25cbd
  rm -rf vs whl ../sdk ../runtime
  unzip -q -o vs.zip -d vs
  unzip -q -o vs/wheel/vapoursynth-73-cp312-abi3-win_amd64.whl -d whl
  cp -r vs/sdk ../sdk
  mkdir -p ../runtime && cp -r vs/vs-coreplugins ../runtime/
  m=../runtime/vs-plugins/models/rife-v4.6_ensembleFalse; mkdir -p $m
  unzip -q -o py.zip -d ../runtime
  cp -f vs/VSScript.dll vs/portable.vs vs/msvcp140*.dll vs/vcruntime140*.dll vs/concrt140.dll ../runtime/
  cp -f whl/vapoursynth.pyd whl/vapoursynth-73.data/data/Lib/site-packages/vapoursynth.dll ../runtime/
  cp -f librife_windows_x86-64.dll ../runtime/vs-plugins/
  rm -rf msvcrt && unzip -q -o msvcrt.whl -d msvcrt && cp -f msvcrt/msvc_runtime-*.data/data/vcomp140.dll ../runtime/
  cp -f flownet.bin flownet.param $m/
  mkdir -p $DEPS/lib/pkgconfig
  for n in vapoursynth vapoursynth-script; do
    # no 'prefix' variable: pkgconf on Windows relocates prefix to the .pc file's folder
    printf 'sdkdir=%s\nName: %s\nDescription: VapourSynth SDK (headers only; mpv loads VSScript.dll at run time)\nVersion: 73\nCflags: -I${sdkdir}/include/vapoursynth\nLibs:\n' "$d/sdk" "$n" > $DEPS/lib/pkgconfig/$n.pc
  done
  test -f ../runtime/vcomp140.dll && test -f ../runtime/VSScript.dll && test -f ../runtime/python312.dll && test -f ../runtime/vapoursynth.dll && test -f $m/flownet.bin
}

# RIFE on TensorRT (vs-mlrt): vstrt.dll + vsmlrt-cuda (TensorRT/CUDA runtime, trtexec) + vsmlrt.py + RIFE onnx
# models. Kept in deps/vsmlrt/out, merged into bomi-build/vapoursynth/vs-plugins by the package step.
VSMLRT=v16.4.test1
s_vsmlrt() {
  d=$DEPS/vsmlrt; mkdir -p $d/dl; cd $d/dl
  R=https://github.com/AmusementClub/vs-mlrt/releases/download
  get trt.7z.001 $R/$VSMLRT/vsmlrt-windows-x64-tensorrt.$VSMLRT.7z.001 8867be3dc722e19648ed562e8c39a98d6d77273f111dc2f09d2ad133536ff949
  get trt.7z.002 $R/$VSMLRT/vsmlrt-windows-x64-tensorrt.$VSMLRT.7z.002 0424c2fd84f30ea85355df354ee0b0882b2e663cc134cb491ee20490c50cecc6
  get scripts.7z $R/$VSMLRT/scripts.$VSMLRT.7z 781aae44361979bf377a1f7a544f070451dd1e7794b3997b931f624310308629
  get models.7z $R/$VSMLRT/models.$VSMLRT.7z a061ce553c6886a5cb31511ae869287c5b654f37ae80eaa3ae7a3c2d759246ef
  get rife_v4.22_lite.7z $R/external-models/rife_v4.22_lite.7z e7c3872fd217663911f0b89a5940bdc314f5a061fd5fa8639fd1674d31d2f1cf
  get rife_v4.25.7z $R/external-models/rife_v4.25.7z 172fe975c1775134bb87108e4ec6d1a89e861cc5d3be2ac23bf08afe5ed626b8
  get rife_v4.25_lite.7z $R/external-models/rife_v4.25_lite.7z 7d53e29fff5e67345b19f4ce97dfd1e34b490eedc752df2236904fda1a13842c
  get rife_v4.26.7z $R/external-models/rife_v4.26.7z dfdabd84a2a3db773f87604b8cc255e94a6a72f13550d910ccd3b4ee2606cd4f
  rm -rf x mx ../out; mkdir -p ../out/models
  7z x -y -bd trt.7z.001 -ox >/dev/null
  p=$(dirname "$(find x -iname vstrt.dll | head -1)"); test -f "$p/vstrt.dll"
  mv "$p"/* ../out/   # move, not copy: the runtime is ~4 GB
  rm -rf x
  7z x -y -bd scripts.7z -o../out >/dev/null
  7z x -y -bd models.7z -omx -r 'rife_v4.6.onnx' >/dev/null
  for v in rife rife_v2; do
    f=$(find mx -path "*/$v/rife_v4.6.onnx" | head -1)
    [ -n "$f" ] && mkdir -p ../out/models/$v && cp -f "$f" ../out/models/$v/
  done
  rm -rf mx
  for m in rife_v4.22_lite rife_v4.25 rife_v4.25_lite rife_v4.26; do 7z x -y -bd $m.7z -o../out/models >/dev/null; done
  ls ../out ../out/models/rife
  test -f ../out/vstrt.dll && test -f ../out/vsmlrt.py && test -f ../out/vsmlrt-cuda/trtexec.exe \
    && test -f ../out/models/rife/rife_v4.6.onnx && test -f ../out/models/rife/rife_v4.26.onnx
}

# TensorRT 11 builds fp16 engines from an fp16 onnx, which vsmlrt.py converts with the onnx python packages
s_vsmlrt_pylibs() {
  d=$DEPS/vsmlrt; mkdir -p $d/dl/whl; cd $d/dl/whl
  F=https://files.pythonhosted.org/packages
  get ml_dtypes.whl $F/60/21/3ca0cb91c528d6250d356e62645d868dc3276cb701cc194a2ae40ca99a83/ml_dtypes-0.7.0-cp312-cp312-win_amd64.whl 0b1d09c91aaa6f38052521d5377cecb1523f50d4aee7783183a955a6544b8ad6
  get numpy.whl $F/d1/71/b1ce51834c21020d189332979d38ba7350eb6cd7ca8c8ec424a663b0ca6f/numpy-2.5.5-cp312-cp312-win_amd64.whl 919eb420662b0b4ba34889df503f3d5329775b0c1d5f7e5f5af4fba8315b1e30
  get onnx.whl $F/42/77/2f0039edf0a058ae0c7fc4fdb6e1702c816e513fdab689750584c66bbedd/onnx-1.24.0-cp312-abi3-win_amd64.whl 98c0b35d11f6d458467e133c577e8787333035b21ca43f3d8d39324e57ea4802
  get onnxconverter_common.whl $F/4a/67/8dca1868a6e226f8d3f7d666cb6a48b79a60aad5267b16b24627cd8d9eb8/onnxconverter_common-1.16.0-py2.py3-none-any.whl df39ee96f17fff119dff10dd245467651b60b9e8a96020eb93402239794852f7
  get packaging.whl $F/ba/7b/5504f91c9c2733f693d7759e50ede5d27119d4da7e5836c46d3b5ff81d56/packaging-26.4-py3-none-any.whl 81383611a09c1bc0b08b76e0fd5829d7c6824c65b27a6aee339da133f4233ea2
  get protobuf.whl $F/42/58/ad17a11e101083565f338e9d21aa31bff4a10a81cbfec25f3dc6153bee11/protobuf-7.37.1-cp310-abi3-win_amd64.whl 95e9203bdda228df098d4edee78602d00d31939189cddebd488e2c3990834cc8
  rm -rf ../../out/pylibs; mkdir -p ../../out/pylibs
  for w in *.whl; do unzip -q -o $w -d ../../out/pylibs; done
  test -d ../../out/pylibs/onnx && test -d ../../out/pylibs/onnxconverter_common && test -d ../../out/pylibs/numpy
}

s_bomi() {
  # rsync keeps the file dates, so make only recompiles what changed
  mkdir -p "$WORK"; rsync -a "$ROOT/source/" "$WORK/"; cd "$WORK"
  export PKG_CONFIG_PATH="$DEPS/lib/pkgconfig:$PKG_CONFIG_PATH"
  # configure only when something it depends on changed: it rewrites configure.hpp, which recompiles a lot
  c=src/bomi/configure.pro
  if [ ! -f $c ] || [ ! -f Makefile ] || [ -n "$(find configure Makefile.in $c.in "$DEPS/lib/pkgconfig" -newer $c)" ]; then
    ./configure --release
  fi
  rm -f build/bomi.exe   # always relink; a failed compile must not leave the old exe behind
  make bomi
  test -f build/bomi.exe
}

s_package() { bash scripts/package.sh; }

if [ "$1" = force ]; then rm -f "$STAMPS"/*.done; rm -rf "$WORK"; fi
stage update s_update
stage packages s_packages
relocate_deps
stage chardet s_chardet
stage ffmpeg7-r2 s_ffmpeg7
stage libplacebo-$PLVER s_libplacebo
stage vapoursynth-r4 s_vapoursynth
stage libmpv-$MPVVER-r7 s_libmpv
stage shaders-r1 s_shaders
stage vsmlrt-$VSMLRT s_vsmlrt
stage vsmlrt-pylibs-r1 s_vsmlrt_pylibs
[ "$1" = deps ] && { echo; echo "=== DEPENDENCIES READY $(date) ==="; exit 0; }
run bomi s_bomi
run package s_package
echo; echo "=== BOMI IS READY: $(cygpath -w "$OUT")\bomi.exe   $(date) ==="
