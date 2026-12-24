#ifndef EXPORTER_HPP
#define EXPORTER_HPP

#include <QMap>
#include <QSize>
#include <QString>
#include <functional>

// Renders a video with mpv into frames and encodes them, as fast as the PC can. Runs in a process of its own
// (bomi.exe --export...), so it neither needs nor disturbs the player.
struct ExportJob {
    QString input, output;
    double start = 0, end = 0;              // seconds, end 0: until the end
    QSize size;                             // of the exported video; empty: like the input
    double scale = 1;                       // used when size is empty
    QString encoder;                        // FFmpeg name; empty: the best for this graphics card
    int quality = 20;                       // like x264's crf: lower is better
    bool audio = true;
    QMap<QByteArray, QByteArray> mpv;       // options that make the picture: shaders, filters, ...
};

struct ExportStats {
    QString encoder, gpu, error;
    QSize size;
    int frames = 0;
    double seconds = 0, videoSeconds = 0;
    // where the time went, in ms per frame. The largest one is the bottleneck.
    double waitSource = 0, render = 0, waitGpu = 0, copy = 0, waitEncoder = 0;
};

class Exporter {
public:
    // blocks; needs a QGuiApplication. progress gets the time in the video and returns false to cancel.
    static auto run(const ExportJob &job, const std::function<bool(double, int)> &progress = nullptr) -> ExportStats;
};

// bomi.exe --export-test <video> <folder>: measures the speed with different settings
auto exportTestMain(int argc, char **argv) -> int;

#endif // EXPORTER_HPP
