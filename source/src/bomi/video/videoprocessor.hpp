#ifndef VIDEOPROCESSOR_HPP
#define VIDEOPROCESSOR_HPP

// mpv port: Bomi's own video filter (inside the old bundled mpv) is replaced by
// stock mpv features driven from here:
//   deinterlacing -> mpv 'deinterlace' (bwdif for software decoding, d3d11vpp for d3d11va)
//   colour space/range override -> vf 'format'
//   motion interpolation -> mpv display-sync interpolation (set in PlayEngine)
//   skip to black frame -> lavfi 'blackframe' + vf-metadata polling

struct MotionIntrplOption;              class Mpv;
enum class DeintMethod;                 enum class ColorSpace;
enum class ColorRange;

class VideoProcessor : public QObject {
    Q_OBJECT
public:
    VideoProcessor();
    VideoProcessor(const VideoProcessor &) = delete;
    VideoProcessor &operator = (const VideoProcessor &) = delete;
    ~VideoProcessor();
    auto setMpv(Mpv *mpv) -> void;
    // chain for mpv's 'vf' option; remembers settings so skipping can rebuild it
    auto filterChain(ColorSpace space, ColorRange range) -> QByteArray;
    // feed mpv's 'video-params' map and 'hwdec-current' (main thread)
    auto setVideoParams(const QVariantMap &params) -> void;
    auto setHwdecCurrent(const QString &api) -> void;
    // RTX Video Super Resolution via mpv d3d11vpp (scale factor, 0 = off)
    auto setRtxScale(double scale) -> void;
    auto setRtxFast(bool fast) -> void;
    // frame generation: path of the VapourSynth script (empty = off)
    auto setFrameGenScript(const QByteArray &path) -> void;
    auto isInputInterlaced() const -> bool;
    auto isOutputInterlaced() const -> bool;
    auto skipToNextBlackFrame() -> void;
    auto stopSkipping() -> void;
    auto isSkipping() const -> bool;
    auto hwdec() const -> QString;
    auto setMotionIntrplOption(const MotionIntrplOption &option) -> void;
    auto inputColorSpace() const -> ColorSpace;
    auto inputColorRange() const -> ColorRange;
    auto outputColorSpace() const -> ColorSpace;
    auto outputColorRange() const -> ColorRange;
    auto setOutputColorSpace(ColorSpace space) -> void;
    auto setOutputColorRange(ColorRange range) -> void;
signals:
    void hwdecChanged(const QString &api);
    void inputInterlacedChanged();
    void outputInterlacedChanged();
    void deintMethodChanged(DeintMethod method);
    void skippingChanged(bool skipping);
    void seekRequested(int msec);
    void fpsManimulated(double fps);
    void inputColorSpaceChanged(ColorSpace space);
    void inputColorRangeChanged(ColorRange range);
    void outputColorSpaceChanged(ColorSpace space);
    void outputColorRangeChanged(ColorRange range);
private:
    auto pollBlack() -> void;
    auto applyChain() -> void;
    struct Data;
    Data *d;
};

#endif // VIDEOPROCESSOR_HPP
