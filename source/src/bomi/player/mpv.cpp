#include "mpv.hpp"
#include <QElapsedTimer>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLExtraFunctions>
#include <atomic>
#include "opengl/openglframebufferobject.hpp"
#include <QLibrary>

struct PropertyObservation {
    int event;
    const char *name = nullptr;
    std::function<void(int)> notify = nullptr;      // post from mpv to qt
    std::function<void(QEvent*)> process = nullptr; // handle posted event
};

static constexpr const int UpdateEventBegin = QEvent::User + 10000;

auto Mpv::e2l(int error) -> Log::Level
{
    if (error >= 0)
        return Log::Off;
    switch (error) {
    case MPV_ERROR_NOMEM:
    case MPV_ERROR_UNINITIALIZED:
        return Log::Fatal;
    case MPV_ERROR_PROPERTY_UNAVAILABLE:
        return Log::Trace;
    default:
        return Log::Error;
    }
}

struct Mpv::Data {
    Mpv *p = nullptr;
    mpv_render_context *gl = nullptr;   // libmpv render API (replaces opengl-cb)
    QAtomicInt blocking = 1;
    QAtomicInt hold = 0;                 // keep the last picture until the next file's first frame
    QElapsedTimer holdTimer;
    std::atomic<bool> timing{false};
    mutable QMutex errorMutex;
    QString filterError;
    std::atomic<double> gpuMs{-1.0};
    // GL_TIMESTAMP pairs (start, end) for two frames in flight; TIME_ELAPSED can't be used
    // because mpv runs its own TIME_ELAPSED queries inside the render call (no nesting allowed)
    GLuint queries[4] = {0, 0, 0, 0};
    bool pending[2] = {false, false};
    int query = 0;
    using QueryCounter = void (QOPENGLF_APIENTRYP)(GLuint, GLenum);
    using GetQuery64 = void (QOPENGLF_APIENTRYP)(GLuint, GLenum, quint64*);
    QueryCounter queryCounter = nullptr;
    GetQuery64 getQuery64 = nullptr;
    bool quit = false;
    QVector<PropertyObservation> observations;
    QVector<std::function<void(mpv_event*)>> events;
    QMap<QByteArray, std::function<void(void)>> hooks;
    int updateEventMax = ::UpdateEventBegin;
    int hookId = 0;
    std::function<void(void)> update;
    auto observation(int event) -> const PropertyObservation&
    {
        Q_ASSERT(UpdateEventBegin <= event && event < updateEventMax);
        Q_ASSERT(event == observations[event - UpdateEventBegin].event);
        return observations[event - UpdateEventBegin];
    }
    auto reset()
    {
        quit = false;
        observations.clear();
        events.clear();
        hooks.clear();
        updateEventMax = ::UpdateEventBegin;
        hookId = 0;
    }
};

Mpv::Mpv(QObject *parent)
    : QThread(parent), d(new Data)
{
    d->p = this;
}

Mpv::~Mpv()
{
    delete d;
}

auto Mpv::create() -> void
{
    if (!m_handle) {
        m_handle = mpv_create();
        setOption("config", "no");
        setOption("fs", "no");
        setOption("quiet", "yes");
        setOption("input-terminal", "no");
    }
}

auto Mpv::initialize(Log::Level lv, bool ogl) -> void
{
    Q_ASSERT(m_handle && !d->gl);

    QByteArray loglv = "no";
    switch (lv) {
    case Log::Trace: loglv = "trace"; break;
    case Log::Debug: loglv = "v";     break;
    case Log::Info:  loglv = "info";  break;
    case Log::Warn:  loglv = "warn";  break;
    case Log::Error: loglv = "error"; break;
    case Log::Fatal: loglv = "fatal"; break;
    case Log::Off:   loglv = "no";    break;
    }
    mpv_request_log_messages(m_handle, loglv.constData());
    if (ogl) {
        setOption("vo", "libmpv");          // render API output
        setOption("keepaspect", "no");      // bomi sizes the FBO itself (aspect/crop overrides)
    }

    fatal(mpv_initialize(m_handle), "Couldn't initialize mpv.");
    m_initialized = true;
    Q_UNUSED(ogl); // render context is created in initializeGL()
}

auto Mpv::destroy() -> void
{
    if (m_handle) {
        if (d->gl) { mpv_render_context_free(d->gl); d->gl = nullptr; }
        mpv_terminate_destroy(m_handle);
        m_handle = nullptr;
        m_initialized = false;
        d->gl = nullptr;
        d->reset();
    }
}

auto Mpv::update() -> void
{
    if (d->update)
        d->update();
}

static auto mpvUpdate(void *p) -> void
{
    auto d = static_cast<std::function<void()>*>(p);
    if (*d) (*d)();
}

auto Mpv::setUpdateCallback(std::function<void ()> &&cb) -> void
{
    Q_ASSERT(cb);
    d->update = std::move(cb);
    if (d->gl)
        mpv_render_context_set_update_callback(d->gl, mpvUpdate, &d->update);
}

auto Mpv::setRenderBlocking(bool on) -> void { d->blocking.storeRelease(on); }

auto Mpv::holdFrame() -> void
{
    d->holdTimer.start();
    d->hold.storeRelease(1);
}

auto Mpv::render(OpenGLFramebufferObject *frame, OpenGLFramebufferObject *osd, const QMargins &m) -> int
{
    Q_UNUSED(m);
    int ret = 0;
    if (frame && d->gl && d->hold.loadAcquire()) {
        mpv_render_frame_info info{};
        mpv_render_param ip{MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info};
        const bool present = mpv_render_context_get_info(d->gl, ip) >= 0
                && (info.flags & MPV_RENDER_FRAME_INFO_PRESENT);
        if (!present && d->holdTimer.isValid() && d->holdTimer.elapsed() < 3000) // RIFE may need ~1-2 s to start
            return 0; // nothing new yet: the FBO still shows the previous file's last frame
        d->hold.storeRelease(0);
    }
    if (frame && d->gl) {
        mpv_opengl_fbo fbo{ (int)frame->id(), frame->width(), frame->height(), 0 };
        int flip = 0, block = d->blocking.loadAcquire();
        mpv_render_param params[] = {
            { MPV_RENDER_PARAM_OPENGL_FBO, &fbo },
            { MPV_RENDER_PARAM_FLIP_Y, &flip },
            { MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block },
            { MPV_RENDER_PARAM_INVALID, nullptr }
        };
        // GL_TIMESTAMP / GL_QUERY_RESULT_AVAILABLE / GL_QUERY_RESULT
        constexpr GLenum Timestamp = 0x8E28, ResultAvailable = 0x8867, Result = 0x8866;
        QOpenGLExtraFunctions *ef = nullptr;
        const int q = d->query;
        if (d->timing) {
            auto ctx = QOpenGLContext::currentContext();
            if (!d->queryCounter) {
                d->queryCounter = (Data::QueryCounter)ctx->getProcAddress("glQueryCounter");
                d->getQuery64 = (Data::GetQuery64)ctx->getProcAddress("glGetQueryObjectui64v");
            }
            if (d->queryCounter && d->getQuery64) {
                ef = ctx->extraFunctions();
                if (!d->queries[0])
                    ef->glGenQueries(4, d->queries);
                if (d->pending[q]) { // timestamps of the frame rendered two calls ago
                    GLuint avail = 0;
                    ef->glGetQueryObjectuiv(d->queries[2*q+1], ResultAvailable, &avail);
                    if (avail) {
                        quint64 t0 = 0, t1 = 0;
                        d->getQuery64(d->queries[2*q], Result, &t0);
                        d->getQuery64(d->queries[2*q+1], Result, &t1);
                        if (t1 >= t0)
                            d->gpuMs = (t1 - t0) * 1e-6;
                    }
                    d->pending[q] = false;
                }
                d->queryCounter(d->queries[2*q], Timestamp);
            }
        }
        ret = mpv_render_context_render(d->gl, params);
        if (ef) {
            d->queryCounter(d->queries[2*q+1], Timestamp);
            d->pending[q] = true;
            d->query = q ^ 1;
        }
        if (ret < 0)
            _Trace("mpv_render_context_render: %%", mpv_error_string(ret));
        ret = 0; // old opengl-cb returned 'delayed frames'; render API has no equivalent
    }
    if (osd) {
        // subtitles/OSD are now drawn by mpv into the video frame; keep the OSD layer empty
        osd->bind();
        auto f = QOpenGLContext::currentContext()->functions();
        f->glViewport(0, 0, osd->width(), osd->height());
        f->glClearColor(0, 0, 0, 0);
        f->glClear(GL_COLOR_BUFFER_BIT);
        osd->release();
    }
    return ret;
}

auto Mpv::setGpuTiming(bool on) -> void
{
    d->timing = on;
    d->gpuMs = -1.0;
}

auto Mpv::lastFilterError() const -> QString
{
    QMutexLocker locker(&d->errorMutex);
    return d->filterError;
}

auto Mpv::clearFilterError() -> void
{
    QMutexLocker locker(&d->errorMutex);
    d->filterError.clear();
}

auto Mpv::gpuTimeMs() const -> double
{
    return d->gpuMs;
}

auto Mpv::frameSwapped() -> void
{
    if (d->gl)
        mpv_render_context_report_swap(d->gl);
}

auto Mpv::initializeGL(QOpenGLContext *ctx) -> void
{
    Q_ASSERT(m_handle && !d->gl);
    auto getProcAddr = [] (void *ctx, const char *name) -> void* {
        auto gl = static_cast<QOpenGLContext*>(ctx);
        if (!gl)
            return nullptr;
        auto res = gl->getProcAddress(QByteArray(name));
#ifdef Q_OS_WIN
        if (!res)
            res = QLibrary::resolve(u"opengl32.dll"_q, name);
#endif
        return reinterpret_cast<void*>(res);
    };
    mpv_opengl_init_params gl_init{ getProcAddr, ctx };
    mpv_render_param params[] = {
        { MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL) },
        { MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init },
        { MPV_RENDER_PARAM_INVALID, nullptr }
    };
    const auto err = mpv_render_context_create(&d->gl, m_handle, params);
    fatal(err, "Couldn't create mpv render context.");
    if (d->update)
        mpv_render_context_set_update_callback(d->gl, mpvUpdate, &d->update);
}

auto Mpv::finalizeGL() -> void
{
    if (d->queries[0]) {
        if (auto ctx = QOpenGLContext::currentContext())
            ctx->extraFunctions()->glDeleteQueries(4, d->queries);
        for (auto &q : d->queries)
            q = 0;
        d->pending[0] = d->pending[1] = false;
    }
    if (d->gl) {
        mpv_render_context_free(d->gl);
        d->gl = nullptr;
    }
}

auto Mpv::hook(const QByteArray &when, std::function<void ()> &&run) -> void
{
    Q_ASSERT(!d->hooks.contains(when));
    mpv_hook_add(m_handle, d->hookId++, when.constData(), 0);
    d->hooks[when] = std::move(run);
}

auto Mpv::request(mpv_event_id id, std::function<void(mpv_event*)> &&proc) -> void
{
    if (d->events.size() < id + 1)
        d->events.resize(id + 1);
    mpv_request_event(m_handle, id, true);
    d->events[id] = std::move(proc);
}

auto Mpv::newObservation(const char *name, std::function<void(int)> &&notify,
                  std::function<void(QEvent*)> &&process) -> int
{
    const int event = d->updateEventMax++;
    PropertyObservation ob;
    ob.event = event;
    ob.name = name;
    ob.notify = std::move(notify);
    ob.process = std::move(process);
    d->observations.append(ob);
    Q_ASSERT(d->observations.size() == d->updateEventMax - UpdateEventBegin);
    mpv_observe_property(m_handle, ob.event, ob.name, MPV_FORMAT_NONE);
    return event;
}

auto Mpv::setOption(const char *name, const char *data) -> void
{
    const auto err = mpv_set_option_string(m_handle, name, data);
    // mpv port: an unknown/renamed option must not abort bomi any more
    if (!isSuccess(err))
        _Error("Couldn't set option %%=%%: %%", name, data, error(err));
}

auto Mpv::get_osd(const char *name) const -> QString
{
    auto buf = mpv_get_property_osd_string(m_handle, name);
    auto ret = QString::fromLatin1(buf); mpv_free(buf); return ret;
}

auto Mpv::run() -> void
{
    _Debug("Start playloop thread");
    d->quit = false;
    while (!d->quit) {
        auto ev = mpv_wait_event(m_handle, 0.005);
        switch (ev->event_id) {
        case MPV_EVENT_NONE:
            break;
        case MPV_EVENT_PROPERTY_CHANGE: {
            auto &o = d->observation(ev->reply_userdata);
            o.notify(o.event);
            break;
        } case MPV_EVENT_LOG_MESSAGE: {
            auto msg = static_cast<mpv_event_log_message*>(ev->data);
            if (msg->log_level == MPV_LOG_LEVEL_NONE)
                break;
            auto getLevel = [&]() {
                switch (msg->log_level) {
                case MPV_LOG_LEVEL_TRACE: return Log::Trace;
                case MPV_LOG_LEVEL_V:
                case MPV_LOG_LEVEL_DEBUG: return Log::Debug;
                case MPV_LOG_LEVEL_INFO:  return Log::Info;
                case MPV_LOG_LEVEL_WARN:  return Log::Warn;
                default:                  return Log::Error;
                }
            };
            const auto lv = getLevel();
            if (msg->log_level <= MPV_LOG_LEVEL_WARN) {
                const QByteArray prefix(msg->prefix);
                if (prefix.startsWith("vapoursynth") || prefix == "vf" || prefix.startsWith("d3d11vpp")) {
                    QMutexLocker locker(&d->errorMutex);
                    d->filterError = QString::fromUtf8(msg->prefix) % u": "_q % QString::fromUtf8(msg->text).trimmed();
                }
            }
            Log::print(lv, Log::parse(lv, m_logContext + '/' + msg->prefix, msg->text));
            break;
        } case MPV_EVENT_HOOK: {
            auto hook = static_cast<mpv_event_hook*>(ev->data);
            const QByteArray when(hook->name);
            if (d->hooks.contains(when))
                d->hooks[when]();
            mpv_hook_continue(m_handle, hook->id);
            break;
        } case MPV_EVENT_SET_PROPERTY_REPLY: {
            QScopedPointer<QByteArray> name(reinterpret_cast<QByteArray*>(ev->reply_userdata));
            if (!isSuccess(ev->error)) {
                _Debug("Error %%: Couldn't set property %%.",
                       mpv_error_string(ev->error), *name);
            }
            break;
        } case MPV_EVENT_COMMAND_REPLY: {
            QScopedPointer<QByteArray> name(reinterpret_cast<QByteArray*>(ev->reply_userdata));
            if (!isSuccess(ev->error)) {
                _Debug("Error %%: Couldn't execute command %%.",
                       mpv_error_string(ev->error), *name);
            }
            break;
        } case MPV_EVENT_GET_PROPERTY_REPLY: {
            auto event = static_cast<mpv_event_property*>(ev->data);
            _Error("Never requested reply: %%", event->name);
            break;
        } case MPV_EVENT_SHUTDOWN:
            d->quit = true;
            break;
        default: {
            if (ev->event_id >= d->events.size())
                break;
            if (auto &proc = d->events[ev->event_id])
                proc(ev);
        }}
    }
    _Debug("Finish playloop thread");
}

auto Mpv::process(QEvent *event) -> bool
{
    const int type = event->type();
    if (UpdateEventBegin <= type && type < d->updateEventMax) {
        d->observation(type).process(event);
        return true;
    }
    return false;
}
