#ifndef EXPORT_ENCODER_HPP
#define EXPORT_ENCODER_HPP

#include "exporter.hpp"

// Encodes NV12 frames in a thread of its own, and copies or processes the sound of the input.
class Encoder {
public:
    struct Input {
        QString error;
        QSize coded, size;      // size: as it is shown, with square pixels and the file's rotation
        int rotation = 0;       // of the file, in degrees clockwise
        double fps = 0, duration = 0;
        QStringList audio, subtitles; // names of the tracks
    };
    static auto probe(const QString &path) -> Input;
    Encoder();
    ~Encoder(); // without finish(): canceled
    // returns an error or an empty string
    auto open(const ExportJob &job, const QSize &size, const QString &gpuVendor) -> QString;
    // copies the frame; waits when the encoder is behind. Times are added in ms.
    auto push(const uchar *nv12, double pts, double *copy, double *wait) -> bool;
    auto finish() -> bool;
    auto error() const -> QString;
    auto name() const -> QString;
private:
    struct Data;
    Data *d;
};

#endif // EXPORT_ENCODER_HPP
