#include "exporter.hpp"
#include "glutil.hpp"
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QLockFile>
#include <QOffscreenSurface>
#include <QProcess>
#include <atomic>
#include <memory>
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <thread>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

// one line of JSON to the window
auto send(const QJsonObject &json) -> void
{
    const auto line = QJsonDocument(json).toJson(QJsonDocument::Compact) + '\n';
    fwrite(line.constData(), 1, line.size(), stdout);
    fflush(stdout);
}

auto readLine() -> QByteArray // empty: the window is gone
{
#ifdef Q_OS_WIN
    // Never wait inside a read: Windows then blocks everyone else who only looks at this pipe, and many DLLs do that
    // while they are loaded (graphics drivers, Python).
    static QByteArray buffer;
    const auto in = GetStdHandle(STD_INPUT_HANDLE);
    for (;;) {
        const int end = buffer.indexOf('\n');
        if (end >= 0) {
            const auto line = buffer.left(end + 1);
            buffer.remove(0, end + 1);
            return line;
        }
        DWORD available = 0, got = 0;
        if (!PeekNamedPipe(in, nullptr, 0, nullptr, &available, nullptr))
            return QByteArray();
        if (!available) {
            Sleep(5);
            continue;
        }
        QByteArray part(int(available), Qt::Uninitialized);
        if (!ReadFile(in, part.data(), available, &got, nullptr) || !got)
            return QByteArray();
        buffer += part.left(int(got));
    }
#else
    QByteArray line;
    char part[4096];
    while (fgets(part, sizeof(part), stdin)) {
        line += part;
        if (line.endsWith('\n'))
            break;
    }
    return line;
#endif
}

auto activateRuntime(const QString &dir) -> void
{
#ifdef Q_OS_WIN
    if (dir.isEmpty())
        return;
    const QString dll = dir % "\\VSScript.dll"_a;
    SetDllDirectoryW(reinterpret_cast<const wchar_t*>(dir.utf16()));
    _wputenv_s(L"VSSCRIPT_PATH", reinterpret_cast<const wchar_t*>(dll.utf16()));
#else
    Q_UNUSED(dir);
#endif
}

// TensorRT needs an engine for each video size. The player builds it the same way in the background.
auto buildEngine(const ExportJob &job, const std::function<bool()> &isCanceled) -> QString
{
    if (job.engineMarker.isEmpty() || QFileInfo::exists(job.engineMarker))
        return QString();
    const QFileInfo marker(job.engineMarker);
    QDir().mkpath(marker.absolutePath());
    const QString key = marker.completeBaseName(), dir = marker.absolutePath();
    QElapsedTimer total, last;
    total.start();
    const auto report = [&] (int step) { // once a second
        if (last.isValid() && last.elapsed() < 1000)
            return;
        last.start();
        send({ { u"stage"_q, u"engine"_q }, { u"step"_q, step }, { u"name"_q, key }, { u"elapsed"_q, total.elapsed() / 1000.0 } });
    };
    report(0);
    QLockFile lock(dir % '/'_q % key % ".lock"_a);
    lock.setStaleLockTime(0);
    while (!lock.tryLock(500)) { // the player is building the same one
        report(-1);
        if (isCanceled())
            return u"canceled"_q;
    }
    if (QFileInfo::exists(job.engineMarker))
        return QString();
    const QString script = dir % "/export-"_a % key % ".py"_a, log = dir % "/build-"_a % key % ".log"_a;
    QFile file(script);
    if (!file.open(QFile::WriteOnly) || file.write(job.engineScript) < 0)
        return "Could not write to "_a % QDir::toNativeSeparators(dir);
    file.close();
    QProcess proc;
    proc.setProgram(job.runtimeDir % "/python.exe"_a);
    proc.setArguments({ script });
    proc.setWorkingDirectory(job.runtimeDir);
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.setStandardOutputFile(log);
#ifdef Q_OS_WIN
    proc.setCreateProcessArgumentsModifier([] (QProcess::CreateProcessArguments *args) { args->flags |= CREATE_NO_WINDOW; });
#endif
    proc.start();
    while (!proc.waitForFinished(300) && proc.state() != QProcess::NotRunning) {
        // TensorRT has no percentage, but its log tells the step
        if (last.elapsed() >= 1000) {
            QFile file(log);
            const auto text = file.open(QFile::ReadOnly) ? file.readAll() : QByteArray();
            report(text.contains("Engine generation completed") || text.contains("Engine built in") ? 3
                   : text.contains("Finished parsing network model") ? 2 : 1);
        }
        if (isCanceled()) {
            proc.kill();
            proc.waitForFinished(5000);
            break;
        }
    }
    file.remove();
    if (isCanceled())
        return u"canceled"_q;
    return QFileInfo::exists(job.engineMarker) ? QString() : "TensorRT could not be prepared, see "_a % QDir::toNativeSeparators(log);
}

auto runExport(const QString &path) -> int
{
    QFile file(path);
    if (!file.open(QFile::ReadOnly))
        return 1;
    const auto job = ExportJob::fromJson(QJsonDocument::fromJson(file.readAll()).object());
    file.close();
#ifdef Q_OS_WIN
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    // everything that is started from here (python, trtexec) ends together with this process
    if (const auto group = CreateJobObjectW(nullptr, nullptr)) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(group, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
        AssignProcessToJobObject(group, GetCurrentProcess());
    }
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); // no sleep while exporting
#endif
    static std::atomic<bool> paused{false}, canceled{false};
    std::thread([] () {
        for (;;) {
            const auto line = readLine().trimmed();
            if (line == "pause")
                paused = true;
            else if (line == "resume")
                paused = false;
            else if (line.isEmpty() || line == "cancel") {
                canceled = true;
                return;
            }
        }
    }).detach();
    auto error = buildEngine(job, [] () { return canceled.load(); });
    ExportStats stats;
    if (error.isEmpty()) {
        activateRuntime(job.runtimeDir);
        send({ { u"stage"_q, u"start"_q } });
        QElapsedTimer last;
        stats = Exporter::run(job, [&] (double seconds, int frames) {
            while (paused && !canceled)
                QThread::msleep(50);
            if (!last.isValid() || last.elapsed() > 250) {
                last.start();
                send({ { u"seconds"_q, seconds }, { u"frames"_q, frames } });
            }
            return !canceled;
        });
        error = stats.error;
    }
    if (!error.isEmpty()) {
        QFile::remove(job.output); // the window may be gone
        send({ { u"error"_q, error } });
        return 1;
    }
    send({ { u"done"_q, true }, { u"frames"_q, stats.frames }, { u"time"_q, stats.seconds },
           { u"encoder"_q, stats.encoder }, { u"gpu"_q, stats.gpu }, { u"decode"_q, stats.waitSource },
           { u"render"_q, stats.render }, { u"readback"_q, stats.waitGpu + stats.copy }, { u"encode"_q, stats.waitEncoder } });
    return 0;
}

/******************************************************************************/

// One paused video that is drawn again whenever the time or an option changes
class Still {
public:
    ~Still()
    {
        if (m_render) {
            mpv_render_context_set_update_callback(m_render, nullptr, nullptr);
            mpv_render_context_free(m_render);
        }
        if (m_mpv)
            mpv_terminate_destroy(m_mpv);
        remove(m_large);
        remove(m_small);
    }
    // returns an error or an empty string; image: RGBA
    auto draw(const QString &input, double time, const QSize &size, double supersample, const MpvOptions &options,
              QByteArray *image) -> QString
    {
        if (!m_mpv && !create(options))
            return u"mpv could not be started"_q;
        bool seek = false, changed = false;
        for (auto it = options.begin(); it != options.end(); ++it) {
            if (m_options.contains(it.key()) && m_options[it.key()] == it.value())
                continue;
            if (it.value().isEmpty() && (it.key() == "sub-files" || it.key() == "glsl-shaders")) {
                const char *clear[] = { "change-list", it.key().constData(), "clr", "", nullptr };
                mpv_command(m_mpv, clear);
            } else
                mpv_set_property_string(m_mpv, it.key().constData(), it.value().constData());
            changed = true;
            if (it.key() == "sub-files") // only read when a file is opened
                m_input.clear();
            // these change the frames themselves and not only how they are drawn
            seek |= it.key() == "vf" || it.key() == "hwdec" || it.key() == "sid" || it.key() == "sub-files" || it.key() == "deinterlace"
                    || it.key() == "video-rotate" || it.key() == "video-crop";
        }
        m_options = options;
        if (m_input != input) {
            m_input = input;
            m_time = time;
            mpv_set_property_string(m_mpv, "start", QByteArray::number(time, 'f', 6).constData());
            const auto path = input.toUtf8();
            const char *args[] = { "loadfile", path.constData(), nullptr };
            mpv_command(m_mpv, args);
            seek = true;
        } else if (seek || m_time != time) {
            m_time = time;
            const auto at = QByteArray::number(time, 'f', 6);
            const char *args[] = { "seek", at.constData(), "absolute+exact", nullptr };
            mpv_command(m_mpv, args);
            seek = true;
        }
        const QSize large(qRound(size.width() * supersample), qRound(size.height() * supersample));
        const auto f = QOpenGLContext::currentContext()->extraFunctions();
        if (m_size != size || m_largeSize != large) {
            remove(m_large);
            remove(m_small);
            m_large = makeTarget(f, large.width(), large.height(), 0x881A, GL_RGBA, GL_FLOAT);
            m_small = makeTarget(f, size.width(), size.height(), 0x8058, GL_RGBA, GL_UNSIGNED_BYTE);
            m_size = size;
            m_largeSize = large;
        }
        if (seek || changed) {
            const auto error = settle(seek);
            if (!error.isEmpty())
                return error;
        }
        render();
        f->glBindFramebuffer(0x8CA8, m_large.fbo); // read
        f->glBindFramebuffer(0x8CA9, m_small.fbo); // draw
        f->glDisable(GL_SCISSOR_TEST);
        f->glBlitFramebuffer(0, 0, large.width(), large.height(), 0, 0, size.width(), size.height(), GL_COLOR_BUFFER_BIT, GL_LINEAR);
        f->glBindFramebuffer(GL_FRAMEBUFFER, m_small.fbo);
        image->resize(size.width() * size.height() * 4);
        f->glPixelStorei(GL_PACK_ALIGNMENT, 1);
        f->glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_UNSIGNED_BYTE, image->data());
        f->glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return QString();
    }
private:
    static auto remove(Target &t) -> void
    {
        const auto f = QOpenGLContext::currentContext()->extraFunctions();
        f->glDeleteFramebuffers(1, &t.fbo);
        f->glDeleteTextures(1, &t.texture);
        t = Target();
    }
    auto create(const MpvOptions &options) -> bool
    {
        m_mpv = mpv_create();
        if (!m_mpv)
            return false;
        const MpvOptions fixed {
            { "vo", "libmpv" }, { "aid", "no" }, { "osd-level", "0" }, { "config", "no" }, { "pause", "yes" },
            { "keep-open", "yes" }, { "hr-seek", "yes" }, { "keepaspect", "no" }, { "sub-auto", "no" }, { "idle", "yes" },
            { "target-prim", "bt.709" }, { "target-trc", "bt.1886" }, { "dither-depth", "8" },
            { "gpu-shader-cache", "yes" }, { "gpu-shader-cache-dir", QDir::tempPath().toUtf8() + "/bomi-shaders" },
        };
        for (auto &map : { fixed, options })
            for (auto it = map.begin(); it != map.end(); ++it)
                if (!it.value().isEmpty())
                    mpv_set_option_string(m_mpv, it.key().constData(), it.value().constData());
        m_options = options;
        if (mpv_initialize(m_mpv) < 0)
            return false;
        mpv_opengl_init_params init { getProcAddress, nullptr };
        int advanced = 1;
        mpv_render_param params[] = {
            { MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL) },
            { MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &init },
            { MPV_RENDER_PARAM_ADVANCED_CONTROL, &advanced },
            { MPV_RENDER_PARAM_INVALID, nullptr }
        };
        if (mpv_render_context_create(&m_render, m_mpv, params) < 0)
            return false;
        mpv_render_context_set_update_callback(m_render, [] (void *p) { static_cast<Wakeup*>(p)->raise(); }, &m_wakeup);
        return true;
    }
    auto render() -> void
    {
        mpv_opengl_fbo fbo { int(m_large.fbo), m_largeSize.width(), m_largeSize.height(), 0x881A };
        int flip = 0, block = 0;
        mpv_render_param params[] = {
            { MPV_RENDER_PARAM_OPENGL_FBO, &fbo },
            { MPV_RENDER_PARAM_FLIP_Y, &flip },
            { MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block },
            { MPV_RENDER_PARAM_INVALID, nullptr }
        };
        mpv_render_context_render(m_render, params);
    }
    // waits until mpv has the frame for the new time or options
    auto settle(bool seek) -> QString
    {
        QElapsedTimer t; t.start();
        bool ready = !seek, drawn = false;
        while (!(ready && drawn) && t.elapsed() < (seek ? 15000 : 400)) {
            m_wakeup.wait(15);
            for (;;) {
                const auto event = mpv_wait_event(m_mpv, 0);
                if (event->event_id == MPV_EVENT_NONE)
                    break;
                if (event->event_id == MPV_EVENT_PLAYBACK_RESTART) {
                    ready = true;
                    drawn = false;
                } else if (event->event_id == MPV_EVENT_END_FILE) {
                    const auto end = static_cast<mpv_event_end_file*>(event->data);
                    if (end->reason == MPV_END_FILE_REASON_ERROR) {
                        m_input.clear();
                        return QString::fromLatin1(mpv_error_string(end->error));
                    }
                }
            }
            if (mpv_render_context_update(m_render) & MPV_RENDER_UPDATE_FRAME) {
                render();
                drawn = true;
            } else if (ready && seek && t.elapsed() > 3000)
                break;
        }
        return QString();
    }
    mpv_handle *m_mpv = nullptr;
    mpv_render_context *m_render = nullptr;
    Wakeup m_wakeup;
    MpvOptions m_options;
    QString m_input;
    double m_time = -1;
    Target m_large, m_small;
    QSize m_size, m_largeSize;
};

// request:  { id, input, time, supersample, export: { file, width, height, mpv }, original: { ... } }, either may be missing
// answer:   { id } or { id, error }; the images are in the files, as RGBA
auto runPreview() -> int
{
    QOffscreenSurface surface;
    surface.create();
    QOpenGLContext gl;
    if (!gl.create() || !gl.makeCurrent(&surface)) {
        send({ { u"error"_q, u"OpenGL is not available"_q } });
        return 1;
    }
    {
        Still originalStill, exportStill;
        for (;;) {
            const auto line = readLine();
            if (line.isEmpty())
                break;
            const auto json = QJsonDocument::fromJson(line).object();
            QJsonObject answer { { u"id"_q, json[u"id"_q] } };
            for (bool isExport : { true, false }) {
                const auto side = json[isExport ? u"export"_q : u"original"_q].toObject();
                if (side.isEmpty())
                    continue;
                QByteArray image;
                const auto error = (isExport ? exportStill : originalStill).draw(
                            json[u"input"_q].toString(), json[u"time"_q].toDouble(),
                            QSize(side[u"width"_q].toInt(), side[u"height"_q].toInt()),
                            isExport ? qBound(1.0, json[u"supersample"_q].toDouble(1), 4.0) : 1.0,
                            mpvOptionsFromJson(side[u"mpv"_q].toObject()), &image);
                QFile file(side[u"file"_q].toString());
                if (!error.isEmpty())
                    answer[u"error"_q] = error;
                else if (!file.open(QFile::WriteOnly) || file.write(image) != image.size())
                    answer[u"error"_q] = u"Could not write the preview"_q;
            }
            send(answer);
        }
    }
    gl.doneCurrent();
    return 0;
}

} // namespace

auto exportMain(int argc, char **argv) -> int
{
    QGuiApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.value(1) == "--export-preview"_a)
        return runPreview();
    return args.size() > 2 ? runExport(args[2]) : 1;
}
