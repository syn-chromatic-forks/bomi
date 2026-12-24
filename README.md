<div align="center">

<img src="source/icons/bomi128.png" width="112" alt="Bomi">

# Bomi

**A portable video player for Windows, with upscaling, frame generation and video export.**

[![Release](https://img.shields.io/github/v/release/syn-chromatic-forks/bomi?label=release&color=e8833a)](https://github.com/syn-chromatic-forks/bomi/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/syn-chromatic-forks/bomi/total?color=e8833a)](https://github.com/syn-chromatic-forks/bomi/releases)
![Windows 10 and 11](https://img.shields.io/badge/Windows-10%20%7C%2011-555)
![GPL](https://img.shields.io/badge/license-GPL-555)

**[Download](https://github.com/syn-chromatic-forks/bomi/releases/latest)** ·
[Features](#features) ·
[Export](#export-a-video) ·
[Frame generation](#frame-generation) ·
[Settings](#settings-and-backup) ·
[Build](#build-it-yourself)

</div>

---

Bomi continues [bylee20/bomi](https://github.com/bylee20/bomi), which stopped with an mpv from 2016. This version runs on
**mpv 0.42** and **FFmpeg 7.1**, and adds what modern graphics cards can do.

## Get started

1. Download the zip from the [latest release](https://github.com/syn-chromatic-forks/bomi/releases/latest).
2. Unpack it anywhere. There is no installer, and your settings stay in the same folder.
3. Start `bomi.exe` and drop a video on it. **Right-click** opens the menu with everything in it.

> [!TIP]
> To update, use right-click > **Help > Check for Updates...** It keeps your settings and downloads.
> Bomi never checks by itself.

## Features

| | |
|---|---|
| **Upscaling** | FSR, FSRCNNX, Anime4K, sharpening and NVIDIA RTX Video Super Resolution |
| **Frame generation** | Smoother motion with RIFE: 2x, 60 fps, your screen's refresh rate or your own number |
| **Video export** | Save a video with the upscaling, frame rate, colors, sound and subtitles you chose |
| **Color editor** | Adjust the colors while you watch |
| **Graphics card choice** | See and choose which one decodes and which one draws |
| **Subtitle search** | Find and download subtitles from OpenSubtitles.com |
| **Smooth playlists** | No black frame between files or when a video repeats |

### Which upscaler?

Choose one in right-click > **Video > Upscaler**. **Show Upscaler Stats** in the same menu shows what it costs.

| You watch | Try |
|---|---|
| Movies and series | **FSRCNNX x2 Fast**, or **HQ** on a strong graphics card |
| Anime in 1080p | **Anime4K A** |
| Anime in 720p, or a soft picture | **Anime4K B** |
| Anime in 480p | **Anime4K C** |
| Anything, with an NVIDIA RTX card | **RTX Video Super Resolution** |
| Anything, on a weaker PC | **FSR 1** or **Sharp** |

### Subtitles

Right-click > **Tools > Find Subtitle** looks for subtitles made for your exact file, and then by its name. Tick only the
languages you want to see more results for them. OpenSubtitles.com allows 5 downloads a day.

## Export a video

Right-click > **Video > Export Video...** makes a new file from the open video. It starts with the settings you are
watching with, and changes there don't affect the player.

- **Preview:** drag the line to compare before and after. Wheel to zoom, drag to move, double-click for the whole picture.
- **Encoder:** chosen for your graphics card (NVIDIA, AMD or Intel), or the processor.
- **Without the player:** start `bomi-export.exe`, or drop a video on it.

> [!NOTE]
> An exported file already has the enhancements in it. To watch it as it is, turn on right-click >
> **Disable Enhancements**. It switches all of them off until you click it again or close Bomi.

## Frame generation

This is optional and needs a download. Bomi never downloads it by itself: open **Preferences > Downloads**, where you can
install, pause and remove each part and choose the folder.

| Part | For | Download |
|---|---|---|
| **RIFE** | Any graphics card with Vulkan | 43 MB |
| **TensorRT** | NVIDIA, faster; needs RIFE | 2.7 GB, and 7 GB free while installing |
| **More RIFE models** | TensorRT | About 20 MB each |

Then turn it on in right-click > **Video > Frame Generation (RIFE)**. With TensorRT, Bomi first prepares itself for each
new video size, and uses Vulkan until that is done.

<details>
<summary><b>Install without internet, or download the files yourself</b></summary>

<br>

1. In the download folder, create `frame-generation.download`, with one folder in it per part, as shown below.
2. Download the files into those folders. Don't rename or unpack them.
3. In **Preferences > Downloads**, click **Resume** on each part: RIFE first, then TensorRT, then the models.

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

Bomi checks every file and downloads only what is missing or damaged. It deletes the files after installing, so keep a copy
if you need them again.

**Folder `rife`**

| File | Size |
|---|---:|
| [VapourSynth64-Portable-R73.zip](https://github.com/vapoursynth/vapoursynth/releases/download/R73/VapourSynth64-Portable-R73.zip) | 14 MB |
| [python-3.12.10-embed-amd64.zip](https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip) | 11 MB |
| [librife_windows_x86-64.dll](https://github.com/styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/releases/download/r9_mod_v33/librife_windows_x86-64.dll) | 5 MB |
| [flownet.bin](https://raw.githubusercontent.com/styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/r9_mod_v33/models/rife-v4.6_ensembleFalse/flownet.bin) | 11 MB |
| [flownet.param](https://raw.githubusercontent.com/styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/r9_mod_v33/models/rife-v4.6_ensembleFalse/flownet.param) | 27 KB |
| [msvc_runtime-14.51.36231-cp312-cp312-win_amd64.whl](https://files.pythonhosted.org/packages/98/33/be9ef68901200813fc174a06758b4ae48ca4eb58fa783280dd879d5fd048/msvc_runtime-14.51.36231-cp312-cp312-win_amd64.whl) | 2 MB |

**Folder `tensorrt`** (needs RIFE, and already includes the model v4.6)

| File | Size |
|---|---:|
| [vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.001](https://github.com/AmusementClub/vs-mlrt/releases/download/v16.4.test1/vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.001) | 2.1 GB |
| [vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.002](https://github.com/AmusementClub/vs-mlrt/releases/download/v16.4.test1/vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.002) | 579 MB |
| [scripts.v16.4.test1.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/v16.4.test1/scripts.v16.4.test1.7z) | 18 KB |
| [ml_dtypes-0.7.0-cp312-cp312-win_amd64.whl](https://files.pythonhosted.org/packages/60/21/3ca0cb91c528d6250d356e62645d868dc3276cb701cc194a2ae40ca99a83/ml_dtypes-0.7.0-cp312-cp312-win_amd64.whl) | 463 KB |
| [numpy-2.5.5-cp312-cp312-win_amd64.whl](https://files.pythonhosted.org/packages/d1/71/b1ce51834c21020d189332979d38ba7350eb6cd7ca8c8ec424a663b0ca6f/numpy-2.5.5-cp312-cp312-win_amd64.whl) | 13 MB |
| [onnx-1.24.0-cp312-abi3-win_amd64.whl](https://files.pythonhosted.org/packages/42/77/2f0039edf0a058ae0c7fc4fdb6e1702c816e513fdab689750584c66bbedd/onnx-1.24.0-cp312-abi3-win_amd64.whl) | 3 MB |
| [onnxconverter_common-1.16.0-py2.py3-none-any.whl](https://files.pythonhosted.org/packages/4a/67/8dca1868a6e226f8d3f7d666cb6a48b79a60aad5267b16b24627cd8d9eb8/onnxconverter_common-1.16.0-py2.py3-none-any.whl) | 90 KB |
| [packaging-26.4-py3-none-any.whl](https://files.pythonhosted.org/packages/ba/7b/5504f91c9c2733f693d7759e50ede5d27119d4da7e5836c46d3b5ff81d56/packaging-26.4-py3-none-any.whl) | 140 KB |
| [protobuf-7.37.1-cp310-abi3-win_amd64.whl](https://files.pythonhosted.org/packages/42/58/ad17a11e101083565f338e9d21aa31bff4a10a81cbfec25f3dc6153bee11/protobuf-7.37.1-cp310-abi3-win_amd64.whl) | 474 KB |

**More models** (need TensorRT, each has its own folder)

| Folder | File | Size |
|---|---|---:|
| `rife_v4.22_lite` | [rife_v4.22_lite.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/external-models/rife_v4.22_lite.7z) | 17 MB |
| `rife_v4.25_lite` | [rife_v4.25_lite.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/external-models/rife_v4.25_lite.7z) | 21 MB |
| `rife_v4.25` | [rife_v4.25.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/external-models/rife_v4.25.7z) | 21 MB |
| `rife_v4.26` | [rife_v4.26.7z](https://github.com/AmusementClub/vs-mlrt/releases/download/external-models/rife_v4.26.7z) | 20 MB |

</details>

<details>
<summary><b>What the installed folder looks like</b></summary>

<br>

You can copy the whole `frame-generation` folder to another PC or another Bomi.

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

</details>

## Settings and backup

Everything you set up is in the `config` folder next to `bomi.exe`. **To back it up or move it, close Bomi and copy that
folder.** Besides your preferences, shortcuts, history and last playlist, it has:

| In `config` | What it is |
|---|---|
| `equalizer.json` | Equalizer presets |
| `export.json` | Export presets |
| `advanced-color.ini` | Colors |
| `skins` | Put your own skins here |

Not in there: the downloads, and two things Windows stores itself, the graphics card for drawing and the file associations.

## Build it yourself

You need Windows 10 or 11, [MSYS2](https://www.msys2.org) and about 10 GB of free space.

1. Clone this repo into a folder **without spaces** in its path.
2. Double-click `BUILD.bat`. It finds MSYS2, updates it and installs the packages it needs there.
3. Your player is `bomi-build\bomi.exe`. That folder is portable, so you can copy it anywhere.

The first build takes a while. Later ones only redo what changed.

<details>
<summary><b>All build commands</b></summary>

<br>

| Command | What it does |
|---|---|
| `BUILD.bat` | Build what is missing or changed |
| `BUILD.bat deps` | Only the dependencies |
| `BUILD.bat force` | Everything again |
| `DEBUG.bat` | Run Bomi and write a log to `build\logs` |
| `DEBUG.bat gdb` | The same in the debugger |
| `RELEASE.bat` | Make the zip for a release |

If MSYS2 is somewhere unusual, set the environment variable `MSYS2_ROOT` to its folder.

</details>

<details>
<summary><b>What is in this repo</b></summary>

<br>

| Folder | |
|---|---|
| `source` | Bomi itself; the player's code is in `source/src/bomi` |
| `scripts` | The build, and the `patches` for mpv |
| [`docs/NOTES.md`](docs/NOTES.md) | Design decisions, pitfalls and known limits |
| `bomi-build` | The finished player with your settings and downloads. Made by the build, not in git |
| `build` | Everything else that is built or downloaded. Not in git, safe to delete |

mpv is the official release with three small changes: a patch for RTX Video, a patch for exporting, and a build fix.

</details>

## License and credits

Bomi is free software under the GPL. See [COPYING](source/COPYING.txt), [GPL](source/GPL.txt) and
[CREDITS](source/CREDITS.txt). The original Bomi is by Lee, Byoung-young (xylosper).

It uses [mpv](https://mpv.io), [FFmpeg](https://ffmpeg.org) and [Qt](https://www.qt.io). The optional downloads have
their own licenses, among them NVIDIA TensorRT, so check those before you give a folder with them to anyone.
