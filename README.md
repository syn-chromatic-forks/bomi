# Bomi

A Windows video player. This is a continuation of [bylee20/bomi](https://github.com/bylee20/bomi),
moved from its bundled 2016 mpv to current mpv.

## What's new compared to the original

- **mpv 0.42 and FFmpeg 7.1** as libraries. mpv is the official release with three small changes: patches for RTX
  Video and for exporting (`scripts/patches`) and a build fix (in `scripts/build.sh`)
- **GPU selection:** shows which GPU decodes and renders, and lets you choose
- **Upscalers:** FSR, FSRCNNX, Anime4K, CAS sharpening, NVIDIA RTX Video Super Resolution
- **Frame generation:** RIFE on Vulkan (any GPU) or TensorRT (NVIDIA), up to any frame rate.
  Optional: downloaded inside Bomi when you want it
- **Video export** with upscaling, frame generation, colors, sound and subtitles, and a preview to compare
- **Color editor,** render scale, live statistics
- **Smooth loops and playlists** without a black frame between files

## Build

You need Windows 10/11, [MSYS2](https://www.msys2.org) and about 10 GB of free space.

1. Clone this repo into a folder without spaces in its path.
2. Double-click `BUILD.bat`. It finds MSYS2 by itself, updates it and installs the packages it needs there.
3. The finished player is `bomi-build\bomi.exe`. The `bomi-build` folder is portable: copy it anywhere.

The first build takes a while. Later builds only redo what changed.

| | |
|---|---|
| `BUILD.bat` | build what is missing or changed |
| `BUILD.bat deps` | only the dependencies |
| `BUILD.bat force` | everything again |
| `DEBUG.bat` | run Bomi and write a log to `build\logs` |
| `DEBUG.bat gdb` | the same in the debugger |

If MSYS2 is somewhere unusual, set the `MSYS2_ROOT` environment variable to its folder.

## Updates

Right-click > **Check for Updates...** installs the newest release and keeps your settings and downloads. Bomi never
checks by itself.

## Export

Right-click > **Export Video...** makes a new file from the open video. It starts with the settings you are watching
with; changes there don't affect the player. While it exports, the player gives the graphics card free.

An exported file already has the enhancements in it. To play it as it is, turn on right-click > **Disable
Enhancements**: it switches off everything at once until you click it again or close Bomi.

`bomi-export.exe` opens the same window without the player. You can also drop a video on it.

- **Preview:** wheel to zoom, drag to move, double-click for the whole picture. Drag the line to compare.
- The encoder is chosen for your graphics card (NVIDIA, AMD, Intel) or the processor.

## Settings and backup

Everything you set up is in the `config` folder next to `bomi.exe`: preferences, shortcuts, equalizer presets
(`equalizer.json`), export presets (`export.json`), colors (`advanced-color.ini`), history and the last playlist. To back it up or move it to another
Bomi, close Bomi and copy that folder. Your own skins go into `config\skins`.

Not in there: the GPU you chose for rendering and file associations (Windows stores those), and the downloads.

## Frame generation downloads

Bomi works without them and never downloads anything by itself. **Preferences > Downloads** installs, removes and
pauses each one, and sets the folder they go to (default: `downloads` next to `bomi.exe`).

| | Download |
|---|---|
| RIFE (Vulkan, any GPU) | 43 MB |
| TensorRT (NVIDIA, needs RIFE) | 2.7 GB, 7 GB free while installing |
| More RIFE models for TensorRT | about 20 MB each |

### Downloading by hand

If you'd rather download the files yourself, for example for a PC without internet, let Bomi unpack them:

1. Create `frame-generation.download` in the download folder, with one folder in it per add-on (first column below).
2. Download the files into those folders. Don't rename or unpack them.
3. In **Preferences > Downloads**, click **Resume** on each one, RIFE first, then TensorRT, then the models.

Bomi checks every file and downloads only what is missing or damaged. The files are deleted after installing, so keep a
copy if you need them again. TensorRT needs RIFE, and the models need TensorRT, which already includes v4.6.

```
bomi-build
  bomi.exe
  downloads
    frame-generation.download
      rife               6 files
      tensorrt           9 files
      rife_v4.22_lite    1 file
      ...
```

| Folder | File | Size |
|---|---|---|
| `rife` | [VapourSynth64-Portable-R73.zip](https://github.com/vapoursynth/vapoursynth/releases/download/R73/VapourSynth64-Portable-R73.zip) | 14 MB |
| `rife` | [python-3.12.10-embed-amd64.zip](https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip) | 11 MB |
| `rife` | [librife_windows_x86-64.dll](https://github.com/styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/releases/download/r9_mod_v33/librife_windows_x86-64.dll) | 5 MB |
| `rife` | [flownet.bin](https://raw.githubusercontent.com/styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/r9_mod_v33/models/rife-v4.6_ensembleFalse/flownet.bin) | 11 MB |
| `rife` | [flownet.param](https://raw.githubusercontent.com/styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/r9_mod_v33/models/rife-v4.6_ensembleFalse/flownet.param) | 27 KB |
| `rife` | [msvc_runtime-14.51.36231-cp312-cp312-win_amd64.whl](https://files.pythonhosted.org/packages/98/33/be9ef68901200813fc174a06758b4ae48ca4eb58fa783280dd879d5fd048/msvc_runtime-14.51.36231-cp312-cp312-win_amd64.whl) | 2 MB |
| `tensorrt` | [vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.001](https://github.com/AmusementClub/vs-mlrt/releases/download/v16.4.test1/vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.001) | 2.1 GB |
| `tensorrt` | [vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.002](https://github.com/AmusementClub/vs-mlrt/releases/download/v16.4.test1/vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.002) | 579 MB |
| `tensorrt` | [scripts.v16.4.test1.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/v16.4.test1/scripts.v16.4.test1.7z) | 18 KB |
| `tensorrt` | [ml_dtypes-0.7.0-cp312-cp312-win_amd64.whl](https://files.pythonhosted.org/packages/60/21/3ca0cb91c528d6250d356e62645d868dc3276cb701cc194a2ae40ca99a83/ml_dtypes-0.7.0-cp312-cp312-win_amd64.whl) | 463 KB |
| `tensorrt` | [numpy-2.5.5-cp312-cp312-win_amd64.whl](https://files.pythonhosted.org/packages/d1/71/b1ce51834c21020d189332979d38ba7350eb6cd7ca8c8ec424a663b0ca6f/numpy-2.5.5-cp312-cp312-win_amd64.whl) | 13 MB |
| `tensorrt` | [onnx-1.24.0-cp312-abi3-win_amd64.whl](https://files.pythonhosted.org/packages/42/77/2f0039edf0a058ae0c7fc4fdb6e1702c816e513fdab689750584c66bbedd/onnx-1.24.0-cp312-abi3-win_amd64.whl) | 3 MB |
| `tensorrt` | [onnxconverter_common-1.16.0-py2.py3-none-any.whl](https://files.pythonhosted.org/packages/4a/67/8dca1868a6e226f8d3f7d666cb6a48b79a60aad5267b16b24627cd8d9eb8/onnxconverter_common-1.16.0-py2.py3-none-any.whl) | 90 KB |
| `tensorrt` | [packaging-26.4-py3-none-any.whl](https://files.pythonhosted.org/packages/ba/7b/5504f91c9c2733f693d7759e50ede5d27119d4da7e5836c46d3b5ff81d56/packaging-26.4-py3-none-any.whl) | 140 KB |
| `tensorrt` | [protobuf-7.37.1-cp310-abi3-win_amd64.whl](https://files.pythonhosted.org/packages/42/58/ad17a11e101083565f338e9d21aa31bff4a10a81cbfec25f3dc6153bee11/protobuf-7.37.1-cp310-abi3-win_amd64.whl) | 474 KB |
| `rife_v4.22_lite` | [rife_v4.22_lite.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/external-models/rife_v4.22_lite.7z) | 17 MB |
| `rife_v4.25_lite` | [rife_v4.25_lite.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/external-models/rife_v4.25_lite.7z) | 21 MB |
| `rife_v4.25` | [rife_v4.25.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/external-models/rife_v4.25.7z) | 21 MB |
| `rife_v4.26` | [rife_v4.26.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/external-models/rife_v4.26.7z) | 20 MB |

This is the result after installing. You can copy the whole `frame-generation` folder to another PC or Bomi:

```
downloads
  frame-generation
    VSScript.dll, vapoursynth.dll, python312.dll, ...   VapourSynth and Python
    vs-coreplugins
    vs-plugins
      librife_windows_x86-64.dll                        RIFE on Vulkan
      models
        rife-v4.6_ensembleFalse                         its model: flownet.bin, flownet.param
        rife                                            TensorRT models: rife_v4.6.onnx, rife_v4.26.onnx, ...
      vstrt.dll, vsmlrt.py                              RIFE on TensorRT
      vsmlrt-cuda                                       NVIDIA TensorRT and CUDA
      pylibs                                            Python packages: numpy, onnx, ...
    trt-engines                                         built by Bomi for your GPU and video sizes
```

## Folders

| | |
|---|---|
| `source` | Bomi itself; the player's code is in `source/src/bomi` |
| `scripts` | the build, and `patches` for mpv |
| `docs/NOTES.md` | design decisions, pitfalls, known limits |
| `bomi-build` | the finished player with your settings and downloads; made by the build, not in git |
| `build` | everything else built or downloaded; not in git, safe to delete |

## License

GPL, see `COPYING.txt`, `GPL.txt` and `CREDITS.txt` in `source`. The build and the downloads inside Bomi include software with its own licenses,
among it NVIDIA TensorRT. Check those before you give the `bomi-build` folder to anyone.
