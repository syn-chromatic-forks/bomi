#ifndef AUDIOFILTERS_HPP
#define AUDIOFILTERS_HPP

#include "audioequalizer.hpp"
#include "audionormalizeroption.hpp"

// FFmpeg filters for the player and the export

inline auto equalizerFilter(const AudioEqualizer &gains, bool autoGain) -> QByteArray // empty: nothing to do
{
    const auto num = [] (double v) { return QByteArray::number(v, 'f', 4); };
    QByteArray eq;
    for (int i = 0; i < gains.size(); ++i) {
        const auto db = qBound(gains.min(), gains[i], gains.max());
        if (!qFuzzyIsNull(db))
            eq += ",equalizer=f=" + num(AudioEqualizer::freqeuncy(i)) + ":t=o:w=1:g=" + num(db);
    }
    if (eq.isEmpty())
        return eq;
    // as much down as the equalizer boosts
    if (autoGain && gains.peak() > 0.05)
        eq = ",volume=-" + num(gains.peak()) + "dB" + eq;
    return "aformat=sample_fmts=fltp" + eq; // float: 16 bit audio would clip in here
}

inline auto normalizerFilter(const AudioNormalizerOption &o) -> QByteArray
{
    const auto num = [] (double v) { return QByteArray::number(v, 'f', 4); };
    return "dynaudnorm=f=" + QByteArray::number(qBound(10, qRound(o.chunk_sec * 1000), 8000))
            + ":g=" + QByteArray::number(qBound(3, o.smoothing | 1, 301))
            + ":p=" + num(qBound(0.0, o.target, 1.0)) + ":m=" + num(qBound(1.0, o.max, 100.0))
            + ":r=" + num(o.use_rms ? qBound(0.0, o.target, 1.0) : 0.0);
}

#endif // AUDIOFILTERS_HPP
