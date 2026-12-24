#include "job.hpp"
#include "misc/addons.hpp"
#include "misc/log.hpp"
#include <QCryptographicHash>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

DECLARE_LOG_CONTEXT(Download)

static auto hideConsole(QProcess &proc) -> void
{
#ifdef Q_OS_WIN
    proc.setCreateProcessArgumentsModifier([] (QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#else
    Q_UNUSED(proc);
#endif
}

auto liveSize(const QString &path) -> qint64
{
    QFile file(path);
    return file.open(QFile::ReadOnly) ? file.size() : 0;
}

auto Job::runProcess(QProcess &proc, const std::function<void()> &tick) -> bool
{
    hideConsole(proc);
    proc.start();
    if (!proc.waitForStarted(15000))
        return false;
    while (!proc.waitForFinished(200)) {
        if (proc.state() == QProcess::NotRunning)
            break;
        if (canceled) {
            proc.kill();
            proc.waitForFinished(5000);
            break;
        }
        if (tick)
            tick();
    }
    return true;
}

static auto curlError(int code, const QString &detail) -> QString
{
    switch (code) {
    case 5: case 6: case 7:
        return Addons::tr("No connection to the download server");
    case 18: case 28: case 52: case 55: case 56: case 92:
        return Addons::tr("The connection was interrupted");
    case 22:
        return Addons::tr("The server refused the download (%1)").arg(detail);
    case 23:
        return Addons::tr("Could not write the file. Is the disk full or the folder gone?");
    case 35: case 51: case 58: case 59: case 60: case 77:
        return Addons::tr("Secure connection failed. Check the date and time of the PC, or a virus scanner or proxy");
    default:
        return Addons::tr("Download failed (%1: %2)").arg(code).arg(detail);
    }
}

static auto curlProgram() -> QString
{
#ifdef Q_OS_WIN
    wchar_t sys[MAX_PATH] = {0};
    GetSystemDirectoryW(sys, MAX_PATH);
    const QString curl = QString::fromWCharArray(sys) % "\\curl.exe"_a;
    return QFileInfo::exists(curl) ? curl : QString();
#else
    return u"curl"_q;
#endif
}

auto request(Job &job, const QStringList &args, QByteArray *body, int *status) -> QString
{
    const auto curl = curlProgram();
    if (curl.isEmpty())
        return Addons::tr("Windows' curl.exe is missing (needs Windows 10 version 1803 or newer)");
    QProcess proc;
    proc.setProgram(curl);
    proc.setArguments(QStringList{ u"-sSL"_q, u"--connect-timeout"_q, u"20"_q, u"--max-time"_q, u"60"_q,
                                   u"-w"_q, u"\n%{http_code}"_q } + args);
    if (!job.runProcess(proc, nullptr))
        return Addons::tr("Could not start the download (%1)").arg(proc.errorString());
    if (job.canceled)
        return QString();
    const int code = proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -1;
    if (code) {
        const auto detail = QString::fromLocal8Bit(proc.readAllStandardError()).simplified().left(200);
        _Error("Request failed (%%): %%", code, detail);
        return curlError(code, detail);
    }
    *body = proc.readAllStandardOutput();
    const int line = body->lastIndexOf('\n');
    *status = body->mid(line + 1).trimmed().toInt();
    body->truncate(qMax(0, line));
    return QString();
}

auto download(Job &job, const QString &url, const QString &part, const std::function<void()> &tick) -> QString
{
    const auto curl = curlProgram();
    if (curl.isEmpty())
        return Addons::tr("Windows' curl.exe is missing (needs Windows 10 version 1803 or newer)");
    for (int attempt = 0; ; ++attempt) {
        QProcess proc;
        proc.setProgram(curl);
        proc.setArguments({ u"-fL"_q, u"-sS"_q, u"--retry"_q, u"3"_q, u"--retry-delay"_q, u"2"_q,
                            u"--connect-timeout"_q, u"20"_q, u"--speed-limit"_q, u"1000"_q, u"--speed-time"_q, u"30"_q,
                            u"-C"_q, u"-"_q, u"-o"_q, QDir::toNativeSeparators(part), url });
        if (!job.runProcess(proc, tick))
            return Addons::tr("Could not start the download (%1)").arg(proc.errorString());
        if (job.canceled)
            return QString();
        const int code = proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -1;
        if (code == 0)
            return QString();
        const auto detail = QString::fromLocal8Bit(proc.readAllStandardError()).simplified().left(200);
        _Error("Download of %% failed (%%): %%", url, code, detail);
        // the server can't continue a partial file: start this file again, once
        if (attempt == 0 && (code == 33 || code == 36 || (code == 22 && detail.contains("416"_a)))) {
            QFile::remove(part);
            continue;
        }
        return curlError(code, detail);
    }
}

auto isIntact(Job &job, const QString &path, qint64 size, const QByteArray &sha256) -> bool
{
    QFile f(path);
    if (f.size() != size || !f.open(QFile::ReadOnly))
        return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!f.atEnd() && !job.canceled) {
        const auto block = f.read(4 << 20);
        if (block.isEmpty())
            return false;
        hash.addData(block);
    }
    return !job.canceled && hash.result().toHex() == sha256;
}

auto unpack(Job &job, const QString &archive, const QString &to, const QStringList &args) -> QString
{
    const QString tool = QCoreApplication::applicationDirPath() % "/tools/7za.exe"_a;
    if (!QFileInfo::exists(tool))
        return Addons::tr("tools\\7za.exe is missing next to bomi.exe");
    QProcess proc;
    proc.setProgram(tool);
    proc.setArguments(QStringList{ u"x"_q, u"-y"_q, u"-bso0"_q, u"-bsp0"_q, QDir::toNativeSeparators(archive),
                                   QString("-o"_a % QDir::toNativeSeparators(to)) } + args);
    if (!job.runProcess(proc, nullptr))
        return Addons::tr("Could not start 7za.exe (%1)").arg(proc.errorString());
    if (job.canceled || (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0))
        return QString();
    const auto detail = QString::fromLocal8Bit(proc.readAllStandardError()).simplified().left(200);
    _Error("Unpacking %% failed (%%): %%", archive, proc.exitCode(), detail);
    return Addons::tr("Unpacking failed: %1").arg(detail);
}

