#include "main.hpp"
#include "dialog/mbox.hpp"
#include "json/jrserver.hpp"
#include "player/jrplayer.hpp"
#include <QCryptographicHash>
#include <QElapsedTimer>
#ifdef Q_OS_LINUX
#include <signal.h>
#endif

extern "C" void _exit(int);

DECLARE_LOG_CONTEXT(Main)

namespace OGL { auto check() -> QString; }

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <GL/gl.h>
// Work around a deadlock in AMD's OpenGL driver (atio6axx): its one-time
// background init thread calls ChoosePixelFormat, which deadlocks if a context is
// deleted (as Qt's QOpenGLStaticContext does) while that init still runs.
// Create one context ourselves first, never delete it, and let the driver settle.
static void warmUpOpenGLDriver()
{
    if (qEnvironmentVariableIsSet("BOMI_NO_GL_WARMUP"))
        return;
    WNDCLASSW wc{};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"bomi_gl_warmup";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW,
                              0, 0, 16, 16, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd)
        return;
    HDC dc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.iLayerType = PFD_MAIN_PLANE;
    const int pf = ChoosePixelFormat(dc, &pfd);
    if (pf && SetPixelFormat(dc, pf, &pfd)) {
        HGLRC rc = wglCreateContext(dc);
        if (rc && wglMakeCurrent(dc, rc)) {
            glGetString(GL_VERSION);
            glFinish();
            wglMakeCurrent(nullptr, nullptr);
        }
        // rc, dc and hwnd are intentionally kept alive for the whole process.
    }
    int ms = qEnvironmentVariableIntValue("BOMI_GL_WARMUP_MS");
    Sleep(ms > 0 ? ms : 400);
}
#endif


template<class F>
SIA measure(F func, int loop = 100000) -> quint64
{
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < loop; ++i)
        func(i);
    return timer.nsecsElapsed() / loop;
}


int main(int argc, char **argv) {
#ifdef BOMI_IMPORT_ICU
    Locale::importIcu();
    return 0;
#endif
#ifdef Q_OS_LINUX
    signal(SIGPIPE, SIG_IGN);
    auto gtk_disable_setlocale
            = (void(*)(void))QLibrary::resolve(u"gtk-x11-2.0"_q,
                                               0, "gtk_disable_setlocale");
    if (gtk_disable_setlocale)
        gtk_disable_setlocale();
#endif
#ifdef Q_OS_WIN
    {   // GPU switch restart: wait for the previous bomi to exit first
        const auto pid = qgetenv("BOMI_RESTART_WAIT_PID").toULong();
        if (pid) {
            qputenv("BOMI_RESTART_WAIT_PID", QByteArray());
            if (auto h = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
                WaitForSingleObject(h, 15000);
                CloseHandle(h);
            }
        }
    }
    {   // frame generation: mpv loads VSScript.dll at run time; its Python/VC++ DLLs sit next to it
        wchar_t exe[MAX_PATH] = {0};
        const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            std::wstring dir(exe);
            dir = dir.substr(0, dir.find_last_of(L"\\/")) + L"\\vapoursynth";
            if (GetFileAttributesW((dir + L"\\VSScript.dll").c_str()) != INVALID_FILE_ATTRIBUTES) {
                SetDllDirectoryW(dir.c_str());
                SetEnvironmentVariableW(L"VSSCRIPT_PATH", (dir + L"\\VSScript.dll").c_str());
                _wputenv_s(L"VSSCRIPT_PATH", (dir + L"\\VSScript.dll").c_str());
            }
        }
    }
    warmUpOpenGLDriver();
#endif
    QApplication::setAttribute(Qt::AA_X11InitThreads);
    QApplication::setOrganizationName(u"xylosper"_q);
    QApplication::setOrganizationDomain(u"xylosper.net"_q);
    QApplication::setApplicationName(_L(cApp.name()));
    QApplication::setApplicationVersion(_L(cApp.version()));

    registerType();

    QScopedPointer<App> app(new App(argc, argv));

#ifdef Q_OS_WIN
    const char sep = ';';
#else
    const char sep = ':';
#endif
    const auto envPath = qgetenv("PATH");
    qputenv("PATH", envPath + sep + QApplication::applicationDirPath().toLocal8Bit() + "/tools");

    for (auto fmt : QImageWriter::supportedImageFormats())
        writableImageExts.push_back(QString::fromLatin1(fmt));

    if (app->executeToQuit())
        return 0;

    const auto error = OGL::check();
    if (!error.isEmpty()) {
        MBox mbox(nullptr, MBox::Icon::Critical,
                  qApp->translate("OpenGL", "OpenGL Error"),
                  qApp->translate("OpenGL", "Error: %1\n\n"
                                            "Failed to check OpenGL support.\n"
                                            "It may help to update driver of "
                                            "graphics card.").arg(error));
        auto button = mbox.addButton(MBox::Button::Close);
        QObject::connect(button, &QPushButton::clicked, qApp, &QApplication::quit);
        mbox.mbox()->show();
        return app->exec();
    }
    qsrand(QDateTime::currentMSecsSinceEpoch());

    MainWindow *mw = new MainWindow;
    _Debug("Show MainWindow.");
    mw->show();
    app->setMainWindow(mw);
    _Debug("Start main event loop.");

    auto ret = app->exec();
    app->sendPostedEvents(nullptr, QEvent::DeferredDelete);
    app.reset();
    _Debug("Exit...");
    std::_Exit(ret);
    return ret;
}
