#include "videoprocessor.hpp"
#include "motionintrploption.hpp"
#include "enum/deintmethod.hpp"
#include "enum/colorspace.hpp"
#include "enum/colorrange.hpp"
#include "player/mpv.hpp"
#include "misc/log.hpp"
#include <QTimer>

DECLARE_LOG_CONTEXT(Video)

struct VideoProcessor::Data {
    Mpv *mpv = nullptr;
    QTimer blackTimer;
    bool skip = false;
    double skipStart = -1;
    QString hwdec;
    MotionIntrplOption intrplOption;
    ColorSpace spaceIn = ColorSpace::Auto, spaceOut = ColorSpace::Auto, spaceOpt = ColorSpace::Auto;
    ColorRange rangeIn = ColorRange::Auto, rangeOut = ColorRange::Auto, rangeOpt = ColorRange::Auto;
    QByteArray chain;
    double rtx = 0;
    bool rtxFast = false;
    QByteArray frameGen;
};

// mpv 'video-params' names <-> bomi enums
static auto spaceName(ColorSpace s) -> QByteArray
{
    switch (s) {
    case ColorSpace::BT601:     return "bt.601"_b;
    case ColorSpace::BT709:     return "bt.709"_b;
    case ColorSpace::SMPTE240M: return "smpte-240m"_b;
    case ColorSpace::BT2020NCL: return "bt.2020-ncl"_b;
    case ColorSpace::BT2020CL:  return "bt.2020-cl"_b;
    case ColorSpace::XYZ:       return "xyz"_b;
    case ColorSpace::YCgCo:     return "ycgco"_b;
    default:                    return QByteArray();
    }
}

static auto spaceFromName(const QString &n) -> ColorSpace
{
    for (auto s : { ColorSpace::BT601, ColorSpace::BT709, ColorSpace::SMPTE240M, ColorSpace::BT2020NCL,
                    ColorSpace::BT2020CL, ColorSpace::XYZ, ColorSpace::YCgCo }) {
        if (n.toLatin1() == spaceName(s))
            return s;
    }
    return ColorSpace::Auto;
}

static auto rangeName(ColorRange r) -> QByteArray
{
    switch (r) {
    case ColorRange::Limited: return "limited"_b;
    case ColorRange::Full:    return "full"_b;
    default:                  return QByteArray();
    }
}

static auto rangeFromName(const QString &n) -> ColorRange
{
    if (n == "limited"_a || n == "tv"_a) return ColorRange::Limited;
    if (n == "full"_a || n == "pc"_a)    return ColorRange::Full;
    return ColorRange::Auto;
}

VideoProcessor::VideoProcessor()
    : d(new Data)
{
    d->blackTimer.setInterval(30);
    connect(&d->blackTimer, &QTimer::timeout, this, [=] () { pollBlack(); });
}

VideoProcessor::~VideoProcessor()
{
    delete d;
}

auto VideoProcessor::setMpv(Mpv *mpv) -> void { d->mpv = mpv; }

auto VideoProcessor::filterChain(ColorSpace space, ColorRange range) -> QByteArray
{
    d->spaceOpt = space;
    d->rangeOpt = range;
    QList<QByteArray> fs;
    QByteArray fmt;
    if (!spaceName(space).isEmpty())
        fmt += "colormatrix=" + spaceName(space);
    if (!rangeName(range).isEmpty()) {
        if (!fmt.isEmpty()) fmt += ':';
        fmt += "colorlevels=" + rangeName(range);
    }
    if (!fmt.isEmpty())
        fs.push_back("format=" + fmt);
    const QByteArray vsFilter = "vapoursynth=file=%" + QByteArray::number(d->frameGen.size()) + '%' + d->frameGen
            + ":buffered-frames=12:concurrent-frames=auto";
    // RTX VSR: RGB output (NVIDIA's super resolution runs in the video processor's RGB path)
    const QByteArray vsr = QByteArray("d3d11vpp=scaling-mode=nvidia:format=") + (d->rtxFast ? "nv12" : "bgra") + ":scale=" + QByteArray::number(d->rtx, 'f', 2);
    if (!d->frameGen.isEmpty() && d->rtx > 0) {
        // RIFE first at source resolution (cheap), then upload to the RTX and upscale the result
        fs.push_back(vsFilter);
        fs.push_back("format=fmt=d3d11:convert=yes"_b);
        fs.push_back(vsr);
    } else if (d->rtx > 0) {
        fs.push_back(vsr);
    } else if (!d->frameGen.isEmpty()) {
        fs.push_back(vsFilter);
    }
    if (d->skip)
        fs.push_back("@bomiblack:lavfi=[blackframe=amount=98:threshold=24]"_b);
    d->chain = fs.join(',');
    return d->chain;
}

auto VideoProcessor::applyChain() -> void
{
    const auto old = d->chain;
    if (d->mpv && d->mpv->isInitialized() && filterChain(d->spaceOpt, d->rangeOpt) != old) {
        _Debug("video filter chain: %%", d->chain);
        d->mpv->setAsync("options/vf", d->chain);
    }
}

auto VideoProcessor::setVideoParams(const QVariantMap &p) -> void
{
    if (_Change(d->spaceIn, spaceFromName(p[u"colormatrix"_q].toString())))
        emit inputColorSpaceChanged(d->spaceIn);
    if (_Change(d->rangeIn, rangeFromName(p[u"colorlevels"_q].toString())))
        emit inputColorRangeChanged(d->rangeIn);
    // with an override the 'format' filter already applied it to video-params
    const auto out = d->spaceOpt != ColorSpace::Auto ? d->spaceOpt : d->spaceIn;
    const auto outr = d->rangeOpt != ColorRange::Auto ? d->rangeOpt : d->rangeIn;
    if (_Change(d->spaceOut, out))
        emit outputColorSpaceChanged(d->spaceOut);
    if (_Change(d->rangeOut, outr))
        emit outputColorRangeChanged(d->rangeOut);
}

auto VideoProcessor::setHwdecCurrent(const QString &api) -> void
{
    const auto a = (api == "no"_a) ? QString() : api;
    if (_Change(d->hwdec, a))
        emit hwdecChanged(d->hwdec);
}

auto VideoProcessor::setFrameGenScript(const QByteArray &path) -> void
{
    if (_Change(d->frameGen, path))
        applyChain();
}

auto VideoProcessor::setRtxFast(bool fast) -> void
{
    if (_Change(d->rtxFast, fast) && d->rtx > 0)
        applyChain();
}

auto VideoProcessor::setRtxScale(double scale) -> void
{
    if (_Change(d->rtx, scale))
        applyChain();
}

auto VideoProcessor::isInputInterlaced() const -> bool { return false; }  // not reported by libmpv
auto VideoProcessor::isOutputInterlaced() const -> bool { return false; }
auto VideoProcessor::hwdec() const -> QString { return d->hwdec; }
auto VideoProcessor::isSkipping() const -> bool { return d->skip; }
auto VideoProcessor::setMotionIntrplOption(const MotionIntrplOption &option) -> void
    { d->intrplOption = option; }
auto VideoProcessor::inputColorSpace() const -> ColorSpace { return d->spaceIn; }
auto VideoProcessor::inputColorRange() const -> ColorRange { return d->rangeIn; }
auto VideoProcessor::outputColorSpace() const -> ColorSpace { return d->spaceOut; }
auto VideoProcessor::outputColorRange() const -> ColorRange { return d->rangeOut; }

auto VideoProcessor::setOutputColorSpace(ColorSpace space) -> void
{
    d->spaceOpt = space;
    applyChain();
}

auto VideoProcessor::setOutputColorRange(ColorRange range) -> void
{
    d->rangeOpt = range;
    applyChain();
}

auto VideoProcessor::skipToNextBlackFrame() -> void
{
    if (d->skip)
        return;
    d->skip = true;
    d->skipStart = d->mpv && d->mpv->isInitialized() ? d->mpv->get<double>("time-pos") : 0;
    applyChain();
    emit skippingChanged(true);
    QMetaObject::invokeMethod(&d->blackTimer, "start", Qt::QueuedConnection);
}

auto VideoProcessor::stopSkipping() -> void
{
    if (!d->skip)
        return;
    d->skip = false;
    QMetaObject::invokeMethod(&d->blackTimer, "stop", Qt::QueuedConnection);
    applyChain();
    emit skippingChanged(false);
}

auto VideoProcessor::pollBlack() -> void
{
    if (!d->skip || !d->mpv || !d->mpv->isInitialized())
        return;
    const auto pos = d->mpv->get<double>("time-pos");
    const auto md = d->mpv->get<QVariant>("vf-metadata/bomiblack").toMap();
    if (md.contains(u"lavfi.blackframe.pblack"_q)) {
        stopSkipping();
        emit seekRequested(pos * 1000);
    } else if (pos < d->skipStart || pos - d->skipStart > 5*60) {
        stopSkipping(); // nothing found within 5 minutes (same limit as before)
    }
}
