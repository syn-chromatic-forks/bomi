#include "exportsettings.hpp"
#include "misc/addons.hpp"
#include "os/gpuinfo.hpp"
#include "video/framegen.hpp"
#include "video/upscalershaders.hpp"

auto ExportSettings::resolutions() -> QStringList
{
    return { qApp->translate("ExportSettings", "Same as the video"), u"1.5x"_q, u"2x"_q, u"3x"_q, u"4x"_q,
             u"720p"_q, u"1080p"_q, u"1440p"_q, u"2160p (4K)"_q };
}

auto ExportSettings::cropped(const Encoder::Input &source) const -> QSize
{
    QSizeF size = source.size;
    if (rotation % 180)
        size.transpose();
    if (crop > 0) {
        if (size.width() / size.height() > crop)
            size.setWidth(size.height() * crop);
        else
            size.setHeight(size.width() / crop);
    }
    return QSize(qRound(size.width()) & ~1, qRound(size.height()) & ~1);
}

auto ExportSettings::outputSize(const Encoder::Input &source) const -> QSize
{
    static const double scales[] = { 1, 1.5, 2, 3, 4 };
    static const int heights[] = { 720, 1080, 1440, 2160 };
    const QSizeF size = cropped(source);
    if (size.isEmpty())
        return QSize();
    const double scale = resolution < 5 ? scales[qMax(0, resolution)]
                                        : heights[qMin(resolution - 5, 3)] / qMin(size.width(), size.height());
    return QSize(qRound(size.width() * scale) & ~1, qRound(size.height() * scale) & ~1);
}

auto ExportSettings::outputFps(const Encoder::Input &source) const -> double
{
    const double target = frameGen == 1 ? source.fps * 2 : frameGen == 2 ? 60 : frameGen == 3 ? fps : source.fps;
    return qMax(target, source.fps);
}

auto ExportOptions::write(const QByteArray &text, const char *ext) -> QByteArray
{
    auto &path = m_files[text];
    if (path.isEmpty()) {
        const QString name = m_folder % '/'_q % QString::number(m_files.size()) % _L(ext);
        QFile file(name);
        if (file.open(QFile::WriteOnly))
            file.write(text);
        path = QDir::toNativeSeparators(name).toUtf8();
    }
    return path;
}

auto ExportOptions::geometry(const ExportSettings &s, const Encoder::Input &source) const -> MpvOptions
{
    MpvOptions o;
    o["video-rotate"] = QByteArray::number(s.rotation);
    o["deinterlace"] = s.deinterlace == 0 ? "auto" : s.deinterlace == 1 ? "yes" : "no";
    QByteArray crop;
    if (s.crop > 0 && !source.coded.isEmpty()) {
        // mpv crops before it rotates
        const bool turned = (s.rotation + source.rotation) % 180;
        QSizeF shown = source.size;
        if (source.rotation % 180)
            shown.transpose();
        const double ratio = turned ? 1 / s.crop : s.crop;
        double w = 1, h = 1; // parts of the picture that remain
        if (shown.width() / shown.height() > ratio)
            w = shown.height() * ratio / shown.width();
        else
            h = shown.width() / ratio / shown.height();
        const int cw = qRound(source.coded.width() * w) & ~1, ch = qRound(source.coded.height() * h) & ~1;
        crop = QByteArray::number(cw) + 'x' + QByteArray::number(ch) + '+' + QByteArray::number((source.coded.width() - cw) / 2)
                + '+' + QByteArray::number((source.coded.height() - ch) / 2);
    }
    o["video-crop"] = crop;
    return o;
}

auto ExportOptions::makeOriginal(const ExportSettings &s, const Encoder::Input &source) const -> MpvOptions
{
    auto o = geometry(s, source);
    o["sid"] = "no";
    o["hwdec"] = "no";
    o["scale"] = "bilinear";
    return o;
}

// height of the exported picture before it is rotated
static auto outputHeight(const ExportSettings &s, const Encoder::Input &source) -> int
{
    const auto size = s.outputSize(source);
    return (s.rotation + source.rotation) % 180 ? size.width() : size.height();
}

auto ExportOptions::make(const ExportSettings &s, const Encoder::Input &source, bool preview) -> MpvOptions
{
    auto o = geometry(s, source);
    const bool rtx = s.upscaler == 13, rife = s.frameGen > 0 && !preview;
    // ---- scaling and shaders, in the same order as in the player ----
    o["scale"] = s.upscaler == 1 ? "lanczos" : s.upscaler >= 2 ? "ewa_lanczossharp" : "spline36";
    o["dscale"] = "mitchell";
    o["correct-downscaling"] = "yes";
    o["fbo-format"] = "rgba16f"; // no rounding between the steps
    QList<QByteArray> shaders;
    const auto color = makeColorShaders(s.values);
    if (!color.main.isEmpty())
        shaders << write(color.main, ".glsl");
    const auto basic = makeColorShader(s.color);
    if (!basic.isEmpty())
        shaders << write(basic, ".glsl");
    if (s.upscaler == 1 || s.upscaler == 3)
        shaders << QDir::toNativeSeparators(QCoreApplication::applicationDirPath()
                                            % (s.upscaler == 3 ? "/shaders/cas-strong.glsl"_a : "/shaders/cas.glsl"_a)).toUtf8();
    for (auto &path : upscalerShaders(s.upscaler))
        shaders << QDir::toNativeSeparators(path).toUtf8();
    if (!color.scaled.isEmpty())
        shaders << write(color.scaled, ".glsl");
    o["glsl-shaders"] = shaders.join(';');
    o["deband"] = color.deband > 0 ? "yes" : "no";
    o["deband-iterations"] = QByteArray::number(qMax(1, color.deband));
    // ---- subtitles ----
    o["sub-files"] = s.subtitleFile.isEmpty() ? QByteArray() : QDir::toNativeSeparators(s.subtitleFile).toUtf8();
    o["sid"] = !s.subtitleFile.isEmpty() ? QByteArray::number(source.subtitles.size() + 1)
             : s.subtitle >= 0 ? QByteArray::number(s.subtitle + 1) : "no";
    // ---- filters: RIFE at the source's size, then RTX Video ----
    QList<QByteArray> filters;
    if (rife) {
        FrameGenParams p;
        p.vsDir = Addons::instance()->runtimeDir();
        p.target = s.frameGen == 1 ? "src * 2" : s.frameGen == 2 ? "Fraction(60)" : "Fraction(" + QByteArray::number(s.fps) + ')';
        p.keepFormat = rtx;
        p.trt = s.backend == 1;
        p.plan = TrtPlan::make(s.trtModel, s.motion, source.coded.width(), source.coded.height());
        p.motion = s.motion;
        if (!p.trt && s.rifeGpu > 0) {
            const auto devices = Gpu::vulkanDevices();
            for (int i = 0; i < devices.size() && p.gpuArg.isEmpty(); ++i)
                if (devices[i].first == (s.rifeGpu == 1 ? 0x10DEu : 0x1002u))
                    p.gpuArg = ", gpu_id=" + QByteArray::number(i);
        }
        const auto script = write(frameGenScript(p), ".vpy");
        filters << "vapoursynth=file=%" + QByteArray::number(script.size()) + '%' + script
                   + ":buffered-frames=16:concurrent-frames=auto";
    }
    if (rtx) {
        const auto out = outputHeight(s, source);
        const double scale = qBound(1.0, qRound(2.0 * out / qMax(1, source.coded.height())) / 2.0, 4.0);
        if (rife)
            filters << "format=fmt=d3d11:convert=yes";
        auto filter = "d3d11vpp=scaling-mode=nvidia:format=bgra:scale=" + QByteArray::number(scale, 'f', 2);
        if (s.crop > 0) { // video-crop is in pixels, but of the scaled picture
            filter += ":crop-aspect=" + QByteArray::number(s.crop, 'f', 6);
            o["video-crop"] = QByteArray();
        }
        filters << filter;
    }
    o["vf"] = filters.join(',');
    o["hwdec"] = rtx ? (rife ? "nvdec-copy,d3d11va-copy" : "d3d11va,d3d11va-copy")
               : rife ? "nvdec-copy,d3d11va-copy,dxva2-copy" : "nvdec,dxva2,d3d11va-copy";
    if (!preview && rtx && !rife) // decoding in another thread can lock up NVIDIA's driver when RTX Video starts
        o["vd-queue-enable"] = "no";
    if (!preview) // frames that stay on the graphics card: there are only a few of them
        o["vd-queue-max-samples"] = rife ? "24" : "4";
    return o;
}

auto ExportOptions::makeJob(const ExportSettings &s, const Encoder::Input &source, const QString &input) -> ExportJob
{
    ExportJob job;
    job.input = input;
    job.size = s.outputSize(source);
    job.supersample = s.supersample;
    job.mpv = make(s, source, false);
    job.encoder = s.encoder;
    job.quality = s.quality;
    job.fps = s.outputFps(source);
    job.audioTrack = source.audio.isEmpty() ? -1 : s.audioTrack;
    job.audioFilter = s.audioFilter;
    if (s.frameGen > 0) {
        job.runtimeDir = Addons::instance()->runtimeDir();
        if (s.backend == 1) {
            const auto w = source.coded.width(), h = source.coded.height();
            const auto plan = TrtPlan::make(s.trtModel, s.motion, w, h);
            job.engineMarker = plan.marker(job.runtimeDir);
            job.engineScript = trtBuildScript(job.runtimeDir, plan.model, plan.scale, w + plan.padW, h + plan.padH, job.engineMarker);
        }
    }
    return job;
}
