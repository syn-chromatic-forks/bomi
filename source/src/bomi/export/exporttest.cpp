#include "exporter.hpp"
#include "video/upscalershaders.hpp"
#include <QGuiApplication>
#include <QTextStream>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

// Exports 20 seconds of a video in different ways and writes a table with the speeds.
auto exportTestMain(int argc, char **argv) -> int
{
    QGuiApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() < 4)
        return 1;
    const QString input = QDir::fromNativeSeparators(args[2]), folder = QDir::fromNativeSeparators(args[3]);
    QDir().mkpath(folder);
    static QFile file(folder % "/result.txt"_a);
    if (!file.open(QFile::WriteOnly | QFile::Text))
        return 1;
    static const auto write = [] (const QString &line) { file.write(line.toUtf8() + '\n'); file.flush(); };
    qInstallMessageHandler([] (QtMsgType, const QMessageLogContext &, const QString &text) { write("    "_a % text); });
#ifdef Q_OS_WIN
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
#endif
    struct Test { QString name; double scale; int upscaler; QString encoder; QMap<QByteArray, QByteArray> mpv; };
    const QMap<QByteArray, QByteArray> none, hw{{"hwdec", "nvdec,dxva2,d3d11va-copy"}},
            rtx{{"hwdec", "d3d11va,d3d11va-copy"}, {"vf", "d3d11vpp=scaling-mode=nvidia:format=bgra:scale=2"}};
    const QVector<Test> tests = {
        { u"1 same size"_q, 1, 0, QString(), none },
        { u"2 same size, hardware decoding"_q, 1, 0, QString(), hw },
        { u"3 same size, HEVC NVIDIA"_q, 1, 0, u"hevc_nvenc"_q, none },
        { u"4 same size, CPU encoder"_q, 1, 0, u"libx264"_q, none },
        { u"5 2x Lanczos"_q, 2, 1, QString(), none },
        { u"6 2x FSR"_q, 2, 4, QString(), none },
        { u"7 2x FSRCNNX fast"_q, 2, 5, QString(), none },
        { u"8 2x FSRCNNX HQ"_q, 2, 6, QString(), none },
        { u"9 2x Anime4K A fast"_q, 2, 7, QString(), none },
        { u"10 2x Anime4K A HQ"_q, 2, 8, QString(), none },
        { u"11 2x RTX Video"_q, 2, 13, QString(), rtx },
    };
    write("Input: "_a % input);
    for (auto &test : tests) {
        ExportJob job;
        job.input = input;
        job.output = folder % '/'_q % test.name % ".mkv"_a;
        job.end = 20;
        job.scale = test.scale;
        job.encoder = test.encoder;
        job.mpv = test.mpv;
        if (test.upscaler)
            job.mpv["scale"] = test.upscaler == 1 ? "lanczos" : "ewa_lanczossharp";
        const auto shaders = upscalerShaders(test.upscaler);
        if (!shaders.isEmpty())
            job.mpv["glsl-shaders"] = shaders.join(';'_q).toUtf8();
        write(u"\n"_q % test.name);
        const auto s = Exporter::run(job);
        if (!s.error.isEmpty()) {
            write("  FAILED: "_a % s.error);
            continue;
        }
        const auto n = [] (double v) { return QString::number(v, 'f', 2); };
        write("  "_a % n(s.frames / s.seconds) % " fps, "_a % n(s.videoSeconds / s.seconds) % "x real time, "_a
              % QString::number(s.size.width()) % 'x'_q % QString::number(s.size.height()) % ", "_a
              % QString::number(s.frames) % " frames in "_a % n(s.seconds) % " s, "_a % s.encoder % ", "_a % s.gpu);
        write("  ms per frame: decode "_a % n(s.waitSource) % ", render "_a % n(s.render) % ", graphics card "_a
              % n(s.waitGpu) % ", copy "_a % n(s.copy) % ", encoder "_a % n(s.waitEncoder)
              % ", file "_a % n(QFileInfo(job.output).size() / 1e6) % " MB"_a);
    }
    write(u"\nDone."_q);
    qInstallMessageHandler(nullptr);
    return 0;
}
