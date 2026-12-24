#include "framegen.hpp"

auto TrtPlan::modelName(int model) -> QString
{
    static const char *const names[] = {"v4.6", "v4.22 lite", "v4.25 lite", "v4.25", "v4.26"};
    return _L(names[qBound(0, model, 4)]);
}

auto TrtPlan::make(int index, int motion, int w, int h) -> TrtPlan
{
    static const int ids[] = {46, 4221, 4251, 425, 426};
    TrtPlan plan;
    plan.model = ids[qBound(0, index, 4)];
    const bool half = motion == 2 || (motion == 0 && h >= 720);
    plan.scale = (plan.model == 46 && half) ? 0.5 : 1.0; // RIFE >= 4.7 only supports full-res flow here
    const int req = plan.model == 4251 ? 128 : plan.model == 426 ? 64 : 32;
    const int m = int(req / plan.scale);
    plan.padW = (m - w % m) % m;
    plan.padH = (m - h % m) % m;
    plan.key = modelName(index).replace(' '_q, '_'_q) % '-'_q % QString::number(w + plan.padW) % 'x'_q
            % QString::number(h + plan.padH) % (plan.scale < 1 ? "-half"_a : "-full"_a);
    return plan;
}

auto TrtPlan::marker(const QString &vsDir) const -> QString { return vsDir % "\\trt-engines\\"_a % key % ".ok"_a; }

// Same function for the background engine build and for playback, so both ask vs-mlrt for the same engine
static auto trtHelper(const QString &vsDir, int model, double scale) -> QByteArray
{
    const QByteArray dir = vsDir.toUtf8();
    return "import vapoursynth as vs\n"
        "def bomi_trt_rife(clip, multi):\n"
        "    import sys\n"
        "    core = vs.core\n"
        "    p = r\"" + dir + "\\vs-plugins\"\n"
        "    for q in (p, p + r'\\pylibs'):\n"            // vsmlrt.py, and onnx for the fp16 engine build
        "        if q not in sys.path:\n            sys.path.append(q)\n"
        "    if not hasattr(core, 'trt'):\n        core.std.LoadPlugin(path=p + r'\\vstrt.dll')\n"
        "    import vsmlrt\n"
        "    be = vsmlrt.Backend.TRT(fp16=True, num_streams=2, output_format=1, engine_folder=r\"" + dir + "\\trt-engines\")\n"
        "    return vsmlrt.RIFE(clip, multi=multi, scale=" + QByteArray::number(scale) + ", model=" + QByteArray::number(model)
        + ", backend=be, video_player=True)\n";
}

auto trtBuildScript(const QString &vsDir, int model, double scale, int w, int h, const QString &marker) -> QByteArray
{
    const QString eng = vsDir % "\\trt-engines"_a;
    return trtHelper(vsDir, model, scale)
        + "core = vs.core\n"
          "clip = core.std.BlankClip(width=" + QByteArray::number(w) + ", height=" + QByteArray::number(h)
        + ", format=vs.RGBH, length=8, fpsnum=24, fpsden=1)\n"
          "out = bomi_trt_rife(clip, 2)\n"
          "out.get_frame(1)\n"
          "open(r\"" + marker.toUtf8() + "\", 'w').write('ok')\n"
          "import glob, os\n" // the fp16 onnx copies are only needed while an engine is being built
          "for f in glob.glob(r\"" + eng.toUtf8() + "\\*.engine.onnx\"):\n"
          "    e = f[:-5]\n"
          "    if os.path.exists(e) and os.path.getsize(e) >= 1024:\n"
          "        os.remove(f)\n"
          "print('bomi: engine ready')\n";
}

auto frameGenScript(const FrameGenParams &p) -> QByteArray
{
    // mpv's vapoursynth filter only feeds YUV clips, so the script converts YUV -> RGB -> RIFE -> YUV
    QByteArray py =
        "import os\n"
        "from fractions import Fraction\n"
        "import vapoursynth as vs\n"
        "core = vs.core\n"
        "core.num_threads = os.cpu_count() or 8\n"
        "clip = video_in\n"
        "src = Fraction(container_fps if container_fps and container_fps > 0 else 24000 / 1001).limit_denominator(1001)\n"
        "clip = core.std.AssumeFPS(clip, fpsnum=src.numerator, fpsden=src.denominator)\n";
    py += "dst = " + p.target + "\n";
    py += "def bomi_fg(clip):\n"
          "  try:\n" // no interpolation across scene cuts
          "    clip = core.misc.SCDetect(clip, threshold=0.12)\n"
          "    sc = True\n"
          "  except (AttributeError, vs.Error):\n"
          "    sc = False\n"
          "  mat = '709' if clip.height > 576 else '170m'\n"
          // 4:4:4 out: no CPU chroma downsample (mpv's GPU renderer takes it as is);
          // before RTX VSR keep the source format so the D3D11 upload stays NV12
        + QByteArray(p.keepFormat ? "  fmt = clip.format.id\n"
                                    : "  fmt = core.query_video_format(vs.YUV, clip.format.sample_type, clip.format.bits_per_sample, 0, 0).id\n");
    if (p.trt) {
        py = trtHelper(p.vsDir, p.plan.model, p.plan.scale) + py; // defines bomi_trt_rife()
        py += "  pw, ph = " + QByteArray::number(p.plan.padW) + ", " + QByteArray::number(p.plan.padH) + "\n" // TensorRT needs mod-32/64/128 sizes
              "  if pw or ph:\n      clip = core.std.AddBorders(clip, right=pw, bottom=ph)\n"
              "  rgb = core.resize.Bilinear(clip, format=vs.RGBH, matrix_in_s=mat)\n"
              "  rgb = bomi_trt_rife(rgb, dst / src)\n"
              "  out = core.resize.Bilinear(rgb, format=fmt, matrix_s=mat, dither_type='none')\n"
              "  if pw or ph:\n      out = core.std.Crop(out, right=pw, bottom=ph)\n";
    } else {
        // half-resolution flow (~2x faster): always, never, or auto from 720p
        const QByteArray uhd = p.motion == 2 ? ", uhd=True" : p.motion == 1 ? "" : ", uhd=clip.height >= 720";
        py += "  if not hasattr(core, 'rife'):\n"
              "    core.std.LoadPlugin(path=r\"" + p.vsDir.toUtf8() + "\\vs-plugins\\librife_windows_x86-64.dll\")\n"
              "  rgb = core.resize.Bilinear(clip, format=vs.RGBS, matrix_in_s=mat)\n"
              // gpu_thread 4: overlap upload/inference/download so the GPU never waits on copies
              "  rgb = core.rife.RIFE(rgb, model=23, fps_num=dst.numerator, fps_den=dst.denominator, sc=sc, gpu_thread=4"
            + uhd + p.gpuArg + ")\n"
              "  out = core.resize.Bilinear(rgb, format=fmt, matrix_s=mat, dither_type='none')\n";
    }
    py += "  return out\n";
    py += "(bomi_fg(clip) if dst > src else clip).set_output()\n";
    return py;
}
