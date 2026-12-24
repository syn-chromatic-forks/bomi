# Bomi

A Windows video player. This is a continuation of [bylee20/bomi](https://github.com/bylee20/bomi),
moved from its bundled 2016 mpv to current mpv.

## What's new compared to the original

- **mpv 0.42 and FFmpeg 7.1** as libraries. mpv is the official release with two small changes for RTX Video: a patch
  (`scripts/patches`) and a build fix (in `scripts/build.sh`)
- **GPU selection:** shows which GPU decodes and renders, and lets you choose
- **Upscalers:** FSR, FSRCNNX, Anime4K, CAS sharpening, NVIDIA RTX Video Super Resolution
- **Frame generation:** RIFE on Vulkan (any GPU) or TensorRT (NVIDIA), up to any frame rate
- **Advanced colour editor,** render scale, live statistics
- **Smooth loops and playlists** without a black frame between files

## Build

You need Windows 10/11, [MSYS2](https://www.msys2.org) and about 20 GB of free space.

1. Clone this repo into a folder without spaces in its path.
2. Double-click `BUILD.bat`. It finds MSYS2 by itself, updates it and installs the packages it needs there.
3. The finished player is `bomi-build\bomi.exe`. The `bomi-build` folder is portable: copy it anywhere.

The first build downloads about 3.5 GB, mostly NVIDIA TensorRT, and takes a while. Later builds only redo what changed.

| | |
|---|---|
| `BUILD.bat` | build what is missing or changed |
| `BUILD.bat deps` | only the dependencies |
| `BUILD.bat force` | everything again |
| `DEBUG.bat` | run Bomi and write a log to `build\logs` |
| `DEBUG.bat gdb` | the same in the debugger |

If MSYS2 is somewhere unusual, set the `MSYS2_ROOT` environment variable to its folder.

## Folders

| | |
|---|---|
| `source` | Bomi itself; the player's code is in `source/src/bomi` |
| `scripts` | the build, and `patches` for mpv |
| `docs/NOTES.md` | design decisions, pitfalls, known limits |
| `bomi-build` | the finished player with your settings; made by the build, not in git |
| `build` | everything else built or downloaded; not in git, safe to delete |

## License

GPL, see `COPYING.txt`, `GPL.txt` and `CREDITS.txt` in `source`. The build downloads software with its own licenses,
among it NVIDIA TensorRT. Check those before you give the `bomi-build` folder to anyone.
