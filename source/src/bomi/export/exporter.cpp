#include "exporter.hpp"
#include "encoder.hpp"
#include "glutil.hpp"
#include <QElapsedTimer>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QVector2D>
#include <memory>
#include <condition_variable>
#include <mutex>
#include <mpv/client.h>
#include <mpv/render_gl.h>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// from scripts/patches/mpv-offline-render.patch
extern "C" {
void bomi_mpv_set_offline(mpv_render_context *ctx, int offline);
int bomi_mpv_next_pts(mpv_render_context *ctx, double *pts);
}

namespace {

constexpr GLenum R8 = 0x8229, Red = 0x1903, Rgba16f = 0x881A, PackBuffer = 0x88EB, StreamRead = 0x88E1, SyncGpu = 0x9117;

// RGB -> NV12 (BT.709, limited range) on the graphics card: only 1.5 bytes per pixel have to leave it.
// The upper part of the target is the brightness, the lower one alternates between the two colors.
const char *const VertexCode = R"(#version 130
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";
const char *const FragmentCode = R"(#version 130
uniform sampler2D src;
uniform vec2 size;
uniform float ss;
out vec4 result;
vec3 pick(vec2 p) { // p: in pixels of the exported video
    if (ss < 1.01)
        return clamp(textureLod(src, p / size, 0.0).rgb, 0.0, 1.0);
    int n = int(ceil(ss));
    vec3 sum = vec3(0.0);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            sum += textureLod(src, (p + (vec2(x, y) + 0.5) / float(n) - 0.5) / size, 0.0).rgb;
    return clamp(sum / float(n * n), 0.0, 1.0);
}
const vec3 W = vec3(0.2126, 0.7152, 0.0722);
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    int h = int(size.y);
    float v;
    if (at.y < h) {
        vec3 c = pick(vec2(at) + 0.5);
        v = (16.0 + 219.0 * dot(c, W)) / 255.0;
    } else {
        // two linear samples: weights 1 2 1 across, 1 1 down, which is where players expect the color to be
        vec2 p = vec2(float(at.x / 2 * 2), float((at.y - h) * 2 + 1));
        vec3 c = 0.5 * (pick(p) + pick(p + vec2(1.0, 0.0)));
        float y = dot(c, W);
        float d = (at.x % 2) == 0 ? (c.b - y) / 1.8556 : (c.r - y) / 1.5748;
        v = (128.0 + 224.0 * d) / 255.0;
    }
    result = vec4(v);
})";

// Frames on their way from the graphics card. Reading one back takes a while, so several are under way at once.
class Readback {
public:
    static constexpr int Count = 4;
    Readback(QOpenGLExtraFunctions *f, const QSize &size): f(f), m_size(size)
    {
        f->glGenBuffers(Count, m_buffers);
        for (auto buffer : m_buffers) {
            f->glBindBuffer(PackBuffer, buffer);
            f->glBufferData(PackBuffer, bytes(), nullptr, StreamRead);
        }
        f->glBindBuffer(PackBuffer, 0);
    }
    ~Readback()
    {
        for (auto &sync : m_syncs)
            if (sync)
                f->glDeleteSync(sync);
        f->glDeleteBuffers(Count, m_buffers);
    }
    auto bytes() const -> int { return m_size.width() * m_size.height() * 3 / 2; }
    auto isFull() const -> bool { return m_used == Count; }
    auto isEmpty() const -> bool { return !m_used; }
    auto push(double pts) -> void // reads the bound framebuffer
    {
        const int i = (m_first + m_used++) % Count;
        f->glBindBuffer(PackBuffer, m_buffers[i]);
        f->glPixelStorei(GL_PACK_ALIGNMENT, 1);
        f->glReadPixels(0, 0, m_size.width(), m_size.height() * 3 / 2, Red, GL_UNSIGNED_BYTE, nullptr);
        f->glBindBuffer(PackBuffer, 0);
        m_syncs[i] = f->glFenceSync(SyncGpu, 0);
        f->glFlush();
        m_pts[i] = pts;
    }
    // waits for the oldest one; use gets its data
    auto pop(double *waited, const std::function<bool(const uchar*, double)> &use) -> bool
    {
        QElapsedTimer t; t.start();
        const int i = m_first;
        f->glClientWaitSync(m_syncs[i], 0x1, 10000000000ull);
        f->glDeleteSync(m_syncs[i]);
        m_syncs[i] = nullptr;
        *waited += t.nsecsElapsed() * 1e-6;
        f->glBindBuffer(PackBuffer, m_buffers[i]);
        const auto data = f->glMapBufferRange(PackBuffer, 0, bytes(), 0x1);
        const bool ok = data && use(static_cast<const uchar*>(data), m_pts[i]);
        if (data)
            f->glUnmapBuffer(PackBuffer);
        f->glBindBuffer(PackBuffer, 0);
        m_first = (m_first + 1) % Count;
        --m_used;
        return ok;
    }
private:
    QOpenGLExtraFunctions *f;
    QSize m_size;
    GLuint m_buffers[Count] = {0};
    GLsync m_syncs[Count] = {nullptr};
    double m_pts[Count] = {0};
    int m_first = 0, m_used = 0;
};

// all resources of one export; the destructor releases them in the right order
struct Session {
    QOffscreenSurface surface;
    QOpenGLContext gl;
    QOpenGLExtraFunctions *f = nullptr;
    mpv_handle *mpv = nullptr;
    mpv_render_context *render = nullptr;
    Target rgb, nv12;
    std::unique_ptr<QOpenGLShaderProgram> shader;
    std::unique_ptr<QOpenGLVertexArrayObject> vao;
    std::unique_ptr<Readback> readback;
    std::unique_ptr<Encoder> encoder;
    Wakeup signal;

    ~Session()
    {
        if (render) {
            bomi_mpv_set_offline(render, 0);
            mpv_render_context_set_update_callback(render, nullptr, nullptr);
            mpv_render_context_free(render);
        }
        if (mpv)
            mpv_terminate_destroy(mpv);
        encoder.reset();
        readback.reset();
        shader.reset();
        vao.reset();
        if (f) {
            for (auto t : { rgb, nv12 }) {
                f->glDeleteFramebuffers(1, &t.fbo);
                f->glDeleteTextures(1, &t.texture);
            }
            gl.doneCurrent();
        }
    }
};

} // namespace

auto Exporter::run(const ExportJob &job, const std::function<bool(double, int)> &progress) -> ExportStats
{
    ExportStats stats;
    const auto fail = [&] (const QString &error) { stats.error = error; return stats; };

    const QSize size(job.size.width() & ~1, job.size.height() & ~1); // video formats need even sizes
    if (size.isEmpty())
        return fail(u"The size of the video is not valid"_q);
    const QSize large(qRound(size.width() * job.supersample), qRound(size.height() * job.supersample));

    Session s;
    s.surface.create();
    if (!s.gl.create() || !s.gl.makeCurrent(&s.surface))
        return fail(u"OpenGL is not available"_q);
    auto f = s.f = s.gl.extraFunctions();
    stats.gpu = QString::fromLatin1(reinterpret_cast<const char*>(f->glGetString(GL_RENDERER)));
    GLint maxSize = 0;
    f->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    if (qMax(large.width(), large.height()) > maxSize || size.height() * 3 / 2 > maxSize)
        return fail(u"The video is too large for the graphics card"_q);

    // ---- mpv ----
    s.mpv = mpv_create();
    if (!s.mpv)
        return fail(u"mpv could not be started"_q);
    QMap<QByteArray, QByteArray> options {
        { "vo", "libmpv" }, { "aid", "no" }, { "keepaspect", "no" }, { "sub-auto", "no" }, { "osd-level", "0" }, { "config", "no" },
        { "untimed", "yes" }, { "framedrop", "no" }, { "video-sync", "audio" }, { "hr-seek", "yes" },
        { "vd-queue-enable", "yes" }, { "vd-queue-max-samples", "24" }, { "vd-queue-max-bytes", "1GiB" },
        { "demuxer-max-bytes", "256MiB" }, { "target-prim", "bt.709" }, { "target-trc", "bt.1886" },
        { "dither-depth", "no" }, { "gpu-shader-cache", "yes" },
        { "gpu-shader-cache-dir", QDir::tempPath().toUtf8() + "/bomi-shaders" },
        { "start", QByteArray::number(job.start, 'f', 6) },
    };
    if (job.end > 0)
        options["end"] = QByteArray::number(job.end, 'f', 6);
    for (auto it = job.mpv.begin(); it != job.mpv.end(); ++it)
        options[it.key()] = it.value();
    for (auto it = options.begin(); it != options.end(); ++it) {
        if (it.value().isEmpty()) // mpv would take it as a file without a name
            continue;
        const int e = mpv_set_option_string(s.mpv, it.key().constData(), it.value().constData());
        if (e < 0)
            return fail("mpv option "_a % QString::fromUtf8(it.key()) % ": "_a % QString::fromLatin1(mpv_error_string(e)));
    }
    mpv_request_log_messages(s.mpv, "warn");
    if (mpv_initialize(s.mpv) < 0)
        return fail(u"mpv could not be started"_q);
    mpv_opengl_init_params init { getProcAddress, nullptr };
    int advanced = 1;
    mpv_render_param params[] = {
        { MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL) },
        { MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &init },
        { MPV_RENDER_PARAM_ADVANCED_CONTROL, &advanced },
        { MPV_RENDER_PARAM_INVALID, nullptr }
    };
    if (mpv_render_context_create(&s.render, s.mpv, params) < 0)
        return fail(u"mpv can't use this graphics card"_q);
    bomi_mpv_set_offline(s.render, 1);
    mpv_render_context_set_update_callback(s.render, [] (void *p) { static_cast<Wakeup*>(p)->raise(); }, &s.signal);

    // ---- graphics card -> encoder ----
    const int w = size.width(), h = size.height();
    s.rgb = makeTarget(f, large.width(), large.height(), Rgba16f, GL_RGBA, GL_FLOAT);
    s.nv12 = makeTarget(f, w, h * 3 / 2, R8, Red, GL_UNSIGNED_BYTE);
    s.shader.reset(new QOpenGLShaderProgram);
    if (!s.shader->addShaderFromSourceCode(QOpenGLShader::Vertex, VertexCode)
            || !s.shader->addShaderFromSourceCode(QOpenGLShader::Fragment, FragmentCode) || !s.shader->link())
        return fail("Shader: "_a % s.shader->log());
    s.vao.reset(new QOpenGLVertexArrayObject);
    s.vao->create();
    s.readback.reset(new Readback(f, size));
    // opened with the first frame, after the driver has started everything that makes the frames
    const auto openEncoder = [&] () -> QString {
        s.encoder.reset(new Encoder);
        const auto error = s.encoder->open(job, size, QString::fromLatin1(
                                               reinterpret_cast<const char*>(f->glGetString(GL_VENDOR))));
        if (error.isEmpty())
            stats.encoder = s.encoder->name();
        return error;
    };

    const auto path = job.input.toUtf8();
    const char *load[] = { "loadfile", path.constData(), nullptr };
    if (mpv_command(s.mpv, load) < 0)
        return fail(u"The video could not be opened"_q);

    const auto encode = [&] () {
        return s.readback->pop(&stats.waitGpu, [&] (const uchar *data, double pts) {
            return s.encoder->push(data, pts, &stats.copy, &stats.waitEncoder);
        });
    };
    QElapsedTimer total, part;
    total.start();
    part.start();
    bool done = false, canceled = false;
    double lastPts = -1;
    while (!done && !canceled) {
        s.signal.wait(100);
        while (mpv_render_context_update(s.render) & MPV_RENDER_UPDATE_FRAME) {
            mpv_render_frame_info frameInfo{};
            mpv_render_context_get_info(s.render, { MPV_RENDER_PARAM_NEXT_FRAME_INFO, &frameInfo });
            double pts = 0;
            const bool isNew = !(frameInfo.flags & (MPV_RENDER_FRAME_INFO_REDRAW | MPV_RENDER_FRAME_INFO_REPEAT))
                    && bomi_mpv_next_pts(s.render, &pts) && pts > lastPts;
            stats.waitSource += part.nsecsElapsed() * 1e-6;
            part.restart();
            mpv_opengl_fbo fbo { int(s.rgb.fbo), large.width(), large.height(), int(Rgba16f) };
            int flip = 0, block = 0;
            mpv_render_param frame[] = {
                { MPV_RENDER_PARAM_OPENGL_FBO, &fbo },
                { MPV_RENDER_PARAM_FLIP_Y, &flip },
                { MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block },
                { MPV_RENDER_PARAM_INVALID, nullptr }
            };
            mpv_render_context_render(s.render, frame);
            if (isNew) {
                if (!s.encoder) {
                    const auto error = openEncoder();
                    if (!error.isEmpty())
                        return fail(error);
                }
                lastPts = pts;
                f->glBindFramebuffer(GL_FRAMEBUFFER, s.nv12.fbo);
                f->glViewport(0, 0, w, h * 3 / 2);
                f->glDisable(GL_BLEND);
                f->glDisable(GL_SCISSOR_TEST);
                f->glActiveTexture(GL_TEXTURE0);
                f->glBindTexture(GL_TEXTURE_2D, s.rgb.texture);
                s.shader->bind();
                s.shader->setUniformValue("src", 0);
                s.shader->setUniformValue("size", QVector2D(w, h));
                s.shader->setUniformValue("ss", float(job.supersample));
                s.vao->bind();
                f->glDrawArrays(GL_TRIANGLES, 0, 3);
                s.vao->release();
                s.shader->release();
                stats.render += part.nsecsElapsed() * 1e-6;
                if (s.readback->isFull() && !encode())
                    return fail(s.encoder->error());
                f->glBindFramebuffer(GL_FRAMEBUFFER, s.nv12.fbo);
                s.readback->push(qMax(0.0, pts - job.start));
                f->glBindTexture(GL_TEXTURE_2D, 0);
                f->glBindFramebuffer(GL_FRAMEBUFFER, 0);
                ++stats.frames;
                if (progress && !progress(pts - job.start, stats.frames))
                    canceled = true;
            }
            part.restart();
        }
        for (;;) {
            const auto event = mpv_wait_event(s.mpv, 0);
            if (event->event_id == MPV_EVENT_NONE)
                break;
            if (event->event_id == MPV_EVENT_LOG_MESSAGE) {
                const auto m = static_cast<mpv_event_log_message*>(event->data);
                qWarning("mpv [%s] %s", m->prefix, QByteArray(m->text).trimmed().constData());
            } else if (event->event_id == MPV_EVENT_END_FILE) {
                const auto end = static_cast<mpv_event_end_file*>(event->data);
                if (end->reason == MPV_END_FILE_REASON_ERROR)
                    return fail("mpv: "_a % QString::fromLatin1(mpv_error_string(end->error)));
                done = true;
            } else if (event->event_id == MPV_EVENT_SHUTDOWN)
                done = true;
        }
    }
    while (!s.readback->isEmpty() && !canceled)
        if (!encode())
            return fail(s.encoder->error());
    if (canceled)
        return fail(u"canceled"_q);
    if (!stats.frames)
        return fail(u"No frames were rendered"_q);
    if (!s.encoder->finish())
        return fail(s.encoder->error());
    stats.seconds = total.nsecsElapsed() * 1e-9;
    for (auto v : { &stats.waitSource, &stats.render, &stats.waitGpu, &stats.copy, &stats.waitEncoder })
        *v /= stats.frames;
    return stats;
}

auto toJson(const MpvOptions &options) -> QJsonObject
{
    QJsonObject json;
    for (auto it = options.begin(); it != options.end(); ++it)
        json[QString::fromUtf8(it.key())] = QString::fromUtf8(it.value());
    return json;
}

auto mpvOptionsFromJson(const QJsonObject &json) -> MpvOptions
{
    MpvOptions options;
    for (auto it = json.begin(); it != json.end(); ++it)
        options[it.key().toUtf8()] = it.value().toString().toUtf8();
    return options;
}

auto ExportJob::toJson() const -> QJsonObject
{
    return {
        { u"input"_q, input }, { u"output"_q, output }, { u"start"_q, start }, { u"end"_q, end },
        { u"width"_q, size.width() }, { u"height"_q, size.height() }, { u"supersample"_q, supersample },
        { u"mpv"_q, ::toJson(mpv) }, { u"encoder"_q, encoder }, { u"quality"_q, quality }, { u"fps"_q, fps },
        { u"audio_track"_q, audioTrack }, { u"audio_filter"_q, QString::fromUtf8(audioFilter) },
        { u"runtime"_q, runtimeDir }, { u"engine_marker"_q, engineMarker },
        { u"engine_script"_q, QString::fromUtf8(engineScript) },
    };
}

auto ExportJob::fromJson(const QJsonObject &json) -> ExportJob
{
    ExportJob job;
    job.input = json[u"input"_q].toString();
    job.output = json[u"output"_q].toString();
    job.start = json[u"start"_q].toDouble();
    job.end = json[u"end"_q].toDouble();
    job.size = QSize(json[u"width"_q].toInt(), json[u"height"_q].toInt());
    job.supersample = qBound(1.0, json[u"supersample"_q].toDouble(1), 4.0);
    job.mpv = mpvOptionsFromJson(json[u"mpv"_q].toObject());
    job.encoder = json[u"encoder"_q].toString();
    job.quality = json[u"quality"_q].toInt(20);
    job.fps = json[u"fps"_q].toDouble();
    job.audioTrack = json[u"audio_track"_q].toInt();
    job.audioFilter = json[u"audio_filter"_q].toString().toUtf8();
    job.runtimeDir = json[u"runtime"_q].toString();
    job.engineMarker = json[u"engine_marker"_q].toString();
    job.engineScript = json[u"engine_script"_q].toString().toUtf8();
    return job;
}
