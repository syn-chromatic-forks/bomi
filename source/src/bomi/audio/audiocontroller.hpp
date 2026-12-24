#ifndef AUDIOCONTROLLER_HPP
#define AUDIOCONTROLLER_HPP

// mpv port: Bomi's own audio filter (inside the old bundled mpv) is replaced by a
// chain of stock mpv/FFmpeg filters (lavfi) that this class builds and keeps in sync:
//   tempo scaler -> mpv scaletempo2 (audio-pitch-correction)
//   normalizer   -> lavfi dynaudnorm (+ astats before/after for the gain readout)
//   channel map  -> lavfi pan,  equalizer -> lavfi equalizer x10,  soft clip -> lavfi asoftclip
// The spectrum visualizer gets no data (libmpv has no access to decoded audio).

struct AudioNormalizerOption;           class ChannelLayoutMap;
class AudioFormat;                      class AudioEqualizer;
class AudioVisualizer;                  class Mpv;
enum class ChannelLayout;

class AudioController : public QObject {
    Q_OBJECT
public:
    AudioController(QObject *parent = nullptr);
    ~AudioController();
    auto setMpv(Mpv *mpv) -> void;
    // filter chain for mpv's 'af' option; also remembers the settings for later rebuilds
    auto filterChain(bool tempoScaler, bool normalizer, ChannelLayout layout) -> QByteArray;
    // call with mpv's 'audio-params' / 'audio-out-params' maps (main thread)
    auto setInputParams(const QVariantMap &params) -> void;
    auto setOutputParams(const QVariantMap &params) -> void;
    auto gain() const -> double;
    auto isTempoScalerActivated() const -> bool;
    auto isNormalizerActivated() const -> bool;
    auto setNormalizerOption(const AudioNormalizerOption &option) -> void;
    auto setSoftClip(bool soft) -> void;
    auto setChannelLayoutMap(const ChannelLayoutMap &map) -> void;
    auto setOutputChannelLayout(ChannelLayout layout) -> void;
    auto setEqualizer(const AudioEqualizer &eq) -> void;
    auto setEqualizerEnabled(bool on) -> void;
    auto setEqualizerAutoGain(bool on) -> void;
    auto inputFormat() const -> AudioFormat;
    auto outputFormat() const -> AudioFormat;
    auto samplerate() const -> int;
    auto setAnalyzeSpectrum(bool on) -> void;
    auto visualizer() const -> AudioVisualizer*;
signals:
    void inputFormatChanged();
    void outputFormatChanged();
    void samplerateChanged(int sr);
    void gainChanged(double gain);
    void spectrumObtained(const QList<qreal> &data);
private:
    auto rebuild() -> void;
    auto pollGain() -> void;
    struct Data;
    Data *d;
};

#endif // AUDIOCONTROLLER_HPP
