#ifndef EXPORTER_HPP
#define EXPORTER_HPP

#include <QMap>
#include <QSize>
#include <QString>
#include <functional>

using MpvOptions = QMap<QByteArray, QByteArray>;

// Renders a video with mpv into frames and encodes them, as fast as the PC can. Runs in a process of its own
// (bomi.exe --export), on the same graphics card as the player.
struct ExportJob {
    QString input, output;
    double start = 0, end = 0;  // seconds, end 0: until the end
    QSize size;                 // of the exported video
    double supersample = 1;     // rendered this much larger, then reduced
    MpvOptions mpv;             // options that make the picture: shaders, filters, ...
    QString encoder;            // FFmpeg name; empty: the best for this graphics card
    int quality = 20;           // like x264's crf: lower is better
    double fps = 0;             // expected frame rate, only a hint for the encoder
    int audioTrack = 0;         // -1: no sound
    QByteArray audioFilter;     // empty: copy the original sound if the file type allows it
    QString runtimeDir;         // for frame generation, else empty
    QString engineMarker;       // TensorRT engine that has to be built first if this file doesn't exist
    QByteArray engineScript;
    auto toJson() const -> QJsonObject;
    static auto fromJson(const QJsonObject &json) -> ExportJob;
};

struct ExportStats {
    QString encoder, gpu, error;
    int frames = 0;
    double seconds = 0;
    // where the time went, in ms per frame. The largest one is the bottleneck.
    double waitSource = 0, render = 0, waitGpu = 0, copy = 0, waitEncoder = 0;
};

class Exporter {
public:
    // blocks; needs a QGuiApplication. progress gets the seconds of video that are done; false cancels.
    static auto run(const ExportJob &job, const std::function<bool(double, int)> &progress) -> ExportStats;
};

// bomi.exe --export <job.json>      exports; prints progress as JSON lines; reads "pause", "resume" from stdin
// bomi.exe --export-preview         reads requests as JSON lines and renders single frames, see worker.cpp
auto exportMain(int argc, char **argv) -> int;

auto toJson(const MpvOptions &options) -> QJsonObject;
auto mpvOptionsFromJson(const QJsonObject &json) -> MpvOptions;

// the export window without the player (exportapp.cpp)
auto exportWindowMain(const QString &file) -> int;

#endif // EXPORTER_HPP
