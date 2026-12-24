# Development notes

## Build
- `scripts/build.sh` builds the dependencies once (a stamp per stage in `build/stamps`), then Bomi every time.
  Changing a stage: also change its name at the bottom of the file, so it runs again.
- Nothing is built in `source`. It is copied to `build/work` (only changed files) and compiled there.
- Makefiles and translations are only made again when something else than `.cpp`, `.qml` or `.glsl` files changed.
- The dependencies' `.pc` files hold absolute paths. `relocate_deps` rewrites them when the repo or MSYS2 moved.
- `scripts/patches/mpv-d3d11-standalone.patch` gives mpv's `vf_d3d11vpp` its own D3D11 device on the NVIDIA GPU, because
  an OpenGL renderer has none. Remove it (block in `s_libmpv` + file) if Bomi ever gets a Direct3D renderer.
- That device needs `SetMultithreadProtected`: decoder threads and the filter share it, else it gets lost (`887a0005`).
- `mpv-hdr-rtx.patch`: with RTX Video, HDR stays in its own 10-bit format, whatever `format=` says. With `format=bgra` the
  device gets lost (`887a0005`) on an iPhone's 1080p60 HLG video, also with the thread protection. A test with a still
  picture and no decoder did not show it. It is also enlarged at least 1.5x: at 1x the driver only copies 10-bit video, without RTX.
- The same patch turns sideways videos (phones) in a step of their own before RTX Video, so that the driver's logo is
  upright in the top right corner. Costs 0.4 ms at 1080p. Turning and scaling in one step took 14 ms instead of 9, and
  RTX Video changed the picture much less. `crop-aspect` is for exports: `video-crop` counts in scaled pixels.
- mpv 0.42 forgets `d3d11_helpers.c` when only `d3d-hwaccel` is on; `s_libmpv` adds it to `meson.build`.
- GCC 15+: keep `-fzero-init-padding-bits=all` (unions initialised with `{0}`).
- `vapoursynth.pc` must not use a `prefix` variable: pkgconf on Windows replaces it.
- Don't ship `QtQuick/Controls` next to the exe: it is embedded, and the copy on disk breaks it.

## Code pitfalls
- Never `const auto x = a % b;` with strings. QStringBuilder keeps references to temporaries; write `const QString x`.
- AMD's OpenGL driver deadlocks if a context is deleted while it is still initialising. `warmUpOpenGLDriver()` in
  `source/src/bomi/player/main.cpp` creates one first, never deletes it, and waits 0.4 s. Nothing may touch OpenGL before it.
- mpv only applies the video margins (subtitles in the black bars) with `keepaspect=yes`, so Bomi forces the aspect
  of its own video box. Read a video's size from `video-dec-params`, never from the output params: those contain
  the forced aspect, which then sticks to the next file.
- `VideoRenderer` keeps showing the last image while the window changes its size, with the video's part of it moved to
  the right place (`updateFrameCoords`), and draws in the new size when that has settled (`commit`). mpv centers the
  video itself; it only gets margins for zoom, offset and crop, because options reach it later than the new size.
- `vo-passes` needs advanced control, which can block the render thread. GPU times come from `GL_TIMESTAMP` queries.

## Hardware decoding
- Auto: `dxva2, d3d11va-copy, nvdec-copy` when AMD renders, `nvdec, d3d11va-copy, dxva2-copy` when NVIDIA renders.
- The AMD driver in use lacks `WGL_NV_DX_interop`, so DXVA2 without a copy is not possible there.
- The render GPU is Windows' per-app setting in `HKCU\Software\Microsoft\DirectX\UserGpuPreferences`, stored per exe
  path. It is lost when the exe moves.

## Frame generation
- `PlayEngine::updateFrameGen` writes a VapourSynth script for mpv's `vapoursynth` filter.
- With RTX Video: RIFE at source size, then upload to D3D11, then `d3d11vpp`.
- TensorRT needs one engine per model and video size. A hidden `python.exe` builds it (`trt-engines`, with a
  lock file per engine and an `.ok` marker); Vulkan is used until then. Playback must ask for exactly the same engine,
  so both use `trtHelper()`.
- While it is on, `video-sync=display-resample` with the real refresh rate.

## Optional downloads
- `misc/addons.cpp` has the pinned files (URL, SHA-256, size), and downloads (Windows' `curl.exe`), checks, unpacks
  (`tools/7za.exe`) and installs them in one background thread. `widget/addonwidget.cpp` is the page in Preferences.
- Files are in `<folder>/frame-generation`, unfinished downloads in `<folder>/frame-generation.download`. What is
  installed is read from the disk every time, nothing is remembered. The folder is in `addons.ini` in the config folder.
- Once used, `VSScript.dll` and Python stay loaded until Bomi exits. So removing files needs a restart, and a changed
  folder is applied at the next start.
- Engine names don't contain the path: moving the folder doesn't rebuild them.

## Equalizer
- `EqualizerState` (`config/equalizer.json`) has the presets, the bypass switch and unsaved changes. The gains that play
  are `MrlState::audio_equalizer`, so Preferences > Playback decides if they are remembered per file.
- New settings belong in `_WritablePath(Location::Config)`, never next to the exe: that folder is what people back up.

## Updater
- `dialog/updatedialog.cpp`, only on demand. Asks GitHub's API for the latest release that is not a pre-release. Needs a
  tag like `v2.1` and a zip `Bomi-*-win64.zip` with everything in a `Bomi` folder, as `RELEASE.bat` makes it.
- The running exe can be renamed, not overwritten: old files go to `update/old`, new ones in place, back again on errors.
  The next start deletes `update`. `config`, `downloads` and `bomi.ini` are never touched.

## Export
- `export/exporter.cpp` renders with its own mpv, untimed, and `export/encoder.cpp` encodes in a second thread. Runs as
  `bomi.exe --export...`, a process of its own on the same graphics card as the player.
- `scripts/patches/mpv-offline-render.patch`: mpv must not skip frames when rendering takes long, and tells each frame's time.
- The picture is converted to NV12 on the graphics card and read back with four buffers in flight.
- `bomi-export.exe` (`source/src/bomi-export/main.c`) only starts `bomi.exe` with `BOMI_EXPORT_WINDOW` set, see
  `export/exportapp.cpp`. Windows stores the graphics card per exe, so the work has to stay in `bomi.exe`.
- `export/exportsettings.cpp` turns the panel's settings into mpv options, `dialog/exportdialog.cpp` is the panel. It talks to
  `export/worker.cpp` in JSON lines: `--export job.json` (pause, resume, cancel on stdin) and `--export-preview`.
- The log has the time per frame for decoding, drawing, copying and encoding after each export.
- Colors, frame generation and sound filters are shared with the player: `video/colorgrade.cpp`, `video/framegen.cpp`,
  `audio/audiofilters.hpp`.

## Loops and playlists
- Repeat with one file: mpv's `loop-file`, files up to 1.5 GB kept in RAM.
- Next local file: appended to mpv's playlist (`prefetch-playlist`). `Mpv::holdFrame` keeps the last picture until the
  new file has one.

## Known limits
- RTX Video's output goes through RAM, because the renderer is OpenGL. Needs a Direct3D renderer (Qt 6).
- RIFE reloads on every seek (mpv's filter restarts the script).
- No HDR output: HDR is always shown (and exported) as SDR. Also needs a Direct3D renderer.
- NV12 output for RTX Video: not confirmed that NVIDIA's super resolution still runs.
- Opening takes 2.5 to 4 s; 1.3 to 2 s of that is the graphics driver loading.
- No audio visualizer, no DVD menus, snapshots always include subtitles.
- The packaging files for Linux and macOS in `source` (`debian`, `arch`, `rpm`, ...) are from the original and don't work here.
