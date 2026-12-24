#ifndef EXPORTSETTINGS_HPP
#define EXPORTSETTINGS_HPP

#include "exporter.hpp"
#include "encoder.hpp"
#include "video/colorgrade.hpp"
#include "video/videocolor.hpp"

// What the export panel sets, and how it becomes options for mpv
struct ExportSettings {
    int upscaler = 0;           // like video_upscaler
    int resolution = 0;         // index of resolutions()
    double supersample = 1;
    int frameGen = 0;           // 0 off, 1 double, 2 60 fps, 3 fps
    int fps = 60;
    int backend = 0, trtModel = 2, motion = 0, rifeGpu = 0; // like the video_frame_gen_* preferences
    int rotation = 0;           // degrees clockwise
    double crop = 0;            // aspect ratio, 0: none
    int deinterlace = 0;        // 0 auto, 1 on, 2 off
    VideoColor color;
    ColorValues values;
    int audioTrack = 0;         // -1: none
    QByteArray audioFilter;
    int subtitle = -1;          // track, -1: none
    QString subtitleFile;       // instead of a track
    QString encoder;
    int quality = 20;

    static auto resolutions() -> QStringList;
    auto cropped(const Encoder::Input &source) const -> QSize;     // size without scaling
    auto outputSize(const Encoder::Input &source) const -> QSize;
    auto outputFps(const Encoder::Input &source) const -> double;
};

// Makes the options; shaders and scripts are written to its folder, with new names each time because mpv keeps them by name.
class ExportOptions {
public:
    ExportOptions(const QString &folder): m_folder(folder) { }
    // preview: a single frame, so without frame generation
    auto make(const ExportSettings &s, const Encoder::Input &source, bool preview) -> MpvOptions;
    // the same picture before any processing, to compare
    auto makeOriginal(const ExportSettings &s, const Encoder::Input &source) const -> MpvOptions;
    auto makeJob(const ExportSettings &s, const Encoder::Input &source, const QString &input) -> ExportJob;
private:
    auto geometry(const ExportSettings &s, const Encoder::Input &source) const -> MpvOptions;
    auto write(const QByteArray &text, const char *ext) -> QByteArray;
    QString m_folder;
    QHash<QByteArray, QByteArray> m_files; // text -> path
};

#endif // EXPORTSETTINGS_HPP
