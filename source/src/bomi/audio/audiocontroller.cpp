#include "audiocontroller.hpp"
#include "audioformat.hpp"
#include "audioequalizer.hpp"
#include "audionormalizeroption.hpp"
#include "channellayoutmap.hpp"
#include "visualizer.hpp"
#include "player/mpv.hpp"
#include "enum/channellayout.hpp"
#include "misc/log.hpp"
#include <QTimer>
#include <cmath>

DECLARE_LOG_CONTEXT(Audio)

struct AudioController::Data {
    Mpv *mpv = nullptr;
    AudioVisualizer *visualizer = nullptr;
    QTimer gainTimer;
    bool tempoScaler = false, normalizer = false, softClip = false;
    ChannelLayout layout = ChannelLayout::_2_0;
    ChannelLayoutMap map = ChannelLayoutMap::default_();
    AudioEqualizer eq;
    bool eqEnabled = true, eqAutoGain = true;
    AudioNormalizerOption normalizerOption = AudioNormalizerOption::default_();
    AudioFormat in, out;
    mp_chmap inChmap;
    double gain = -1.0;
    QByteArray chain;
};

AudioController::AudioController(QObject *parent)
    : QObject(parent), d(new Data)
{
    d->visualizer = new AudioVisualizer(this);
    d->gainTimer.setInterval(250);
    connect(&d->gainTimer, &QTimer::timeout, this, [=] () { pollGain(); });
}

AudioController::~AudioController()
{
    delete d;
}

auto AudioController::setMpv(Mpv *mpv) -> void
{
    d->mpv = mpv;
}

static auto num(double v) -> QByteArray { return QByteArray::number(v, 'f', 4); }

// FFmpeg pan filter from Bomi's channel mapping (null if identity/unknown)
static auto panFilter(const ChannelLayoutMap &map, const mp_chmap &src,
                      ChannelLayout layout) -> QByteArray
{
    mp_chmap dest;
    if (!src.num || !_ChmapFromLayout(&dest, layout))
        return QByteArray();
    if (map.isIdentity(src, dest))
        return QByteArray();
    const auto man = map(src, dest);
    QByteArray outLayout, gains;
    for (int i = 0; i < dest.num; ++i) {
        const auto spk = (mp_speaker_id)dest.speaker[i];
        const auto name = mpchmap::names(spk)[1];
        if (i) outLayout += '+';
        outLayout += name;
        gains += '|'; gains += name; gains += '=';
        const auto &srcs = man.hasSources(spk) ? man.sources(spk) : ChannelManipulation::SourceArray();
        // old bomi summed and log-compressed mixed sources; 1/sqrt(n) keeps loudness similar
        const double w = srcs.isEmpty() ? 0.0 : 1.0 / std::sqrt((double)srcs.size());
        if (srcs.isEmpty())
            gains += "0*c0";
        for (int s = 0; s < srcs.size(); ++s) {
            if (s) gains += '+';
            gains += num(w) + '*' + mpchmap::names(srcs[s])[1];
        }
    }
    return "lavfi=[pan=" + outLayout + gains + ']';
}

auto AudioController::filterChain(bool tempoScaler, bool normalizer, ChannelLayout layout) -> QByteArray
{
    d->tempoScaler = tempoScaler;
    d->normalizer = normalizer;
    d->layout = layout;
    if (d->mpv && d->mpv->isInitialized())
        d->mpv->setAsync("options/audio-pitch-correction", tempoScaler);
    else if (d->mpv && d->mpv->handle())
        d->mpv->setOption("audio-pitch-correction", tempoScaler ? "yes" : "no");
    QList<QByteArray> fs;
    const auto pan = panFilter(d->map, d->inChmap, layout);
    if (!pan.isEmpty())
        fs.push_back(pan);
    if (normalizer) {
        const auto &o = d->normalizerOption;
        const int f = qBound(10, qRound(o.chunk_sec * 1000), 8000);
        const int g = qBound(3, o.smoothing | 1, 301);
        const auto astats = "lavfi=[astats=metadata=1:reset=1:measure_perchannel=none:measure_overall=RMS_level]"_b;
        fs.push_back("@bomigainin:" + astats);
        fs.push_back("lavfi=[dynaudnorm=f=" + QByteArray::number(f) + ":g=" + QByteArray::number(g)
                     + ":p=" + num(qBound(0.0, o.target, 1.0)) + ":m=" + num(qBound(1.0, o.max, 100.0))
                     + ":r=" + num(o.use_rms ? qBound(0.0, o.target, 1.0) : 0.0) + ']');
        fs.push_back("@bomigainout:" + astats);
    }
    if (d->eqEnabled && !d->eq.isZero()) {
        QByteArray eq;
        for (int i = 0; i < d->eq.size(); ++i) {
            const auto db = qBound(d->eq.min(), d->eq[i], d->eq.max());
            if (qFuzzyIsNull(db))
                continue;
            if (!eq.isEmpty()) eq += ',';
            eq += "equalizer=f=" + num(AudioEqualizer::freqeuncy(i)) + ":t=o:w=1:g=" + num(db);
        }
        QByteArray gain; // as much down as the equalizer boosts
        if (d->eqAutoGain && d->eq.peak() > 0.05)
            gain = "volume=-" + num(d->eq.peak()) + "dB,";
        if (!eq.isEmpty())
            fs.push_back("lavfi=[aformat=sample_fmts=fltp," + gain + eq + ']'); // float: 16 bit audio would clip in here
    }
    if (d->softClip)
        fs.push_back("lavfi=[asoftclip=type=tanh]"_b);
    d->chain = fs.join(',');
    if (normalizer) {
        if (!d->gainTimer.isActive())
            QMetaObject::invokeMethod(&d->gainTimer, "start", Qt::QueuedConnection);
    } else {
        QMetaObject::invokeMethod(&d->gainTimer, "stop", Qt::QueuedConnection);
        if (_Change(d->gain, -1.0))
            emit gainChanged(d->gain);
    }
    _Debug("audio filter chain: %%", d->chain);
    return d->chain;
}

auto AudioController::rebuild() -> void
{
    const auto old = d->chain;
    const auto chain = filterChain(d->tempoScaler, d->normalizer, d->layout);
    if (d->mpv && d->mpv->isInitialized() && chain != old)
        d->mpv->setAsync("options/af", chain);
}

auto AudioController::pollGain() -> void
{
    if (!d->mpv || !d->mpv->isInitialized() || !d->normalizer)
        return;
    auto level = [&] (const char *label) -> double {
        const auto map = d->mpv->get<QVariant>(label).toMap();
        const auto v = map.value(u"lavfi.astats.Overall.RMS_level"_q);
        bool ok = false;
        const double db = v.toString().toDouble(&ok);
        return ok ? db : qQNaN();
    };
    const double in = level("af-metadata/bomigainin");
    const double out = level("af-metadata/bomigainout");
    if (qIsNaN(in) || qIsNaN(out) || qIsInf(in) || qIsInf(out))
        return;
    const double g = std::pow(10.0, (out - in) / 20.0);
    if (_Change(d->gain, g))
        emit gainChanged(d->gain);
}

auto AudioController::setInputParams(const QVariantMap &p) -> void
{
    AudioFormat f;
    f.m_samplerate = p[u"samplerate"_q].toInt();
    f.m_type = p[u"format"_q].toString();
    f.m_channels = p[u"channels"_q].toString();
    f.m_nch = p[u"channel-count"_q].toInt();
    f.m_bits = 0;
    mp_chmap chmap;
    if (!mp_chmap_from_str(&chmap, p[u"channels"_q].toString().toLatin1().constData()))
        chmap = mp_chmap();
    const bool chmapChanged = !mp_chmap_equals(&chmap, &d->inChmap);
    d->inChmap = chmap;
    if (_Change(d->in, f))
        emit inputFormatChanged();
    if (chmapChanged)
        rebuild(); // the pan filter depends on the input layout
}

auto AudioController::setOutputParams(const QVariantMap &p) -> void
{
    AudioFormat f;
    f.m_samplerate = p[u"samplerate"_q].toInt();
    f.m_type = p[u"format"_q].toString();
    f.m_channels = p[u"channels"_q].toString();
    f.m_nch = p[u"channel-count"_q].toInt();
    const bool sr = f.m_samplerate != d->out.m_samplerate;
    if (_Change(d->out, f))
        emit outputFormatChanged();
    if (sr)
        emit samplerateChanged(f.m_samplerate);
}

auto AudioController::gain() const -> double { return d->gain; }
auto AudioController::isTempoScalerActivated() const -> bool { return d->tempoScaler; }
auto AudioController::isNormalizerActivated() const -> bool { return d->normalizer; }
auto AudioController::inputFormat() const -> AudioFormat { return d->in; }
auto AudioController::outputFormat() const -> AudioFormat { return d->out; }
auto AudioController::samplerate() const -> int { return d->out.samplerate(); }
auto AudioController::setAnalyzeSpectrum(bool on) -> void { Q_UNUSED(on); }
auto AudioController::visualizer() const -> AudioVisualizer* { return d->visualizer; }

auto AudioController::setNormalizerOption(const AudioNormalizerOption &option) -> void
{
    if (_Change(d->normalizerOption, option) && d->normalizer)
        rebuild();
}

auto AudioController::setSoftClip(bool soft) -> void
{
    if (_Change(d->softClip, soft))
        rebuild();
}

auto AudioController::setChannelLayoutMap(const ChannelLayoutMap &map) -> void
{
    if (_Change(d->map, map))
        rebuild();
}

auto AudioController::setOutputChannelLayout(ChannelLayout layout) -> void
{
    if (_Change(d->layout, layout))
        rebuild();
}

auto AudioController::setEqualizerAutoGain(bool on) -> void
{
    if (_Change(d->eqAutoGain, on))
        rebuild();
}

auto AudioController::setEqualizerEnabled(bool on) -> void
{
    if (_Change(d->eqEnabled, on))
        rebuild();
}

auto AudioController::setEqualizer(const AudioEqualizer &eq) -> void
{
    if (_Change(d->eq, eq))
        rebuild();
}
