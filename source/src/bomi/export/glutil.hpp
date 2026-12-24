#ifndef EXPORT_GLUTIL_HPP
#define EXPORT_GLUTIL_HPP

#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <chrono>
#include <condition_variable>
#include <mutex>

// raised by mpv when there is something to render
struct Wakeup {
    std::mutex mutex;
    std::condition_variable cond;
    bool set = false;
    auto raise() -> void { { std::lock_guard<std::mutex> l(mutex); set = true; } cond.notify_one(); }
    auto wait(int ms) -> void
    {
        std::unique_lock<std::mutex> l(mutex);
        cond.wait_for(l, std::chrono::milliseconds(ms), [this] () { return set; });
        set = false;
    }
};

struct Target { GLuint texture = 0, fbo = 0; };

inline auto makeTarget(QOpenGLExtraFunctions *f, int w, int h, GLenum internal, GLenum format, GLenum type) -> Target
{
    Target t;
    f->glGenTextures(1, &t.texture);
    f->glBindTexture(GL_TEXTURE_2D, t.texture);
    f->glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, type, nullptr);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    f->glBindTexture(GL_TEXTURE_2D, 0);
    f->glGenFramebuffers(1, &t.fbo);
    f->glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    f->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
    f->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return t;
}

inline auto getProcAddress(void *, const char *name) -> void*
{
    return reinterpret_cast<void*>(QOpenGLContext::currentContext()->getProcAddress(name));
}

#endif // EXPORT_GLUTIL_HPP
