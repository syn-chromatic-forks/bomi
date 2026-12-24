#include "addons.hpp"
#include "misc/log.hpp"
#include <QCryptographicHash>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QLockFile>
#include <QProcess>
#include <QSettings>
#include <QStorageInfo>
#include <QTemporaryFile>
#include <QThread>
#include <atomic>
#include <functional>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

DECLARE_LOG_CONTEXT(Addons)

namespace {

struct File { const char *name, *url, *sha256; qint64 size; };

#define VSMLRT "https://github.com/AmusementClub/vs-mlrt/releases/download/"
#define PYPI "https://files.pythonhosted.org/packages/"
#define LIBRIFE "styler00dollar/VapourSynth-RIFE-ncnn-Vulkan/"

// every file is pinned: same version for everybody, checked before use
auto files(Addons::Id id) -> const QVector<File>&
{
    static const QVector<File> list[Addons::Count] = { {
        { "VapourSynth64-Portable-R73.zip", "https://github.com/vapoursynth/vapoursynth/releases/download/R73/VapourSynth64-Portable-R73.zip",
          "3326f10d0fdcdec45649a474cbc9810795ab3da422634d0f134bca6089afbb91", 13580181 },
        { "python-3.12.10-embed-amd64.zip", "https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip",
          "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3", 11133606 },
        { "librife_windows_x86-64.dll", "https://github.com/" LIBRIFE "releases/download/r9_mod_v33/librife_windows_x86-64.dll",
          "36a25b471be88e6f915320c818022dc8657dd9beac22a8c3158bd7f4260cc410", 5244416 },
        { "flownet.bin", "https://raw.githubusercontent.com/" LIBRIFE "r9_mod_v33/models/rife-v4.6_ensembleFalse/flownet.bin",
          "03393cf14fe6d0af015d24d93bae1e5925f2828cb3b6555300a132643c617aa5", 10629680 },
        { "flownet.param", "https://raw.githubusercontent.com/" LIBRIFE "r9_mod_v33/models/rife-v4.6_ensembleFalse/flownet.param",
          "ae9b08af43fba97e27aa2c40c04c35b1a75f637b2d2b01a941fa94361ab25cbd", 26915 },
        // vcomp140.dll, needed by librife
        { "msvc_runtime-14.51.36231-cp312-cp312-win_amd64.whl", PYPI "98/33/be9ef68901200813fc174a06758b4ae48ca4eb58fa783280dd879d5fd048/msvc_runtime-14.51.36231-cp312-cp312-win_amd64.whl",
          "89f70d1a37bb64164cdb09d02dd82d6b1400e1310be2995b4ed5a9f23efe2222", 2052033 },
    }, {
        { "vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.001", VSMLRT "v16.4.test1/vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.001",
          "8867be3dc722e19648ed562e8c39a98d6d77273f111dc2f09d2ad133536ff949", 2147483647 },
        { "vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.002", VSMLRT "v16.4.test1/vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.002",
          "0424c2fd84f30ea85355df354ee0b0882b2e663cc134cb491ee20490c50cecc6", 578991342 },
        { "scripts.v16.4.test1.7z", VSMLRT "v16.4.test1/scripts.v16.4.test1.7z",
          "781aae44361979bf377a1f7a544f070451dd1e7794b3997b931f624310308629", 17973 },
        // vsmlrt.py converts the models to 16 bit with these
        { "ml_dtypes-0.7.0-cp312-cp312-win_amd64.whl", PYPI "60/21/3ca0cb91c528d6250d356e62645d868dc3276cb701cc194a2ae40ca99a83/ml_dtypes-0.7.0-cp312-cp312-win_amd64.whl",
          "0b1d09c91aaa6f38052521d5377cecb1523f50d4aee7783183a955a6544b8ad6", 463335 },
        { "numpy-2.5.5-cp312-cp312-win_amd64.whl", PYPI "d1/71/b1ce51834c21020d189332979d38ba7350eb6cd7ca8c8ec424a663b0ca6f/numpy-2.5.5-cp312-cp312-win_amd64.whl",
          "919eb420662b0b4ba34889df503f3d5329775b0c1d5f7e5f5af4fba8315b1e30", 12580189 },
        { "onnx-1.24.0-cp312-abi3-win_amd64.whl", PYPI "42/77/2f0039edf0a058ae0c7fc4fdb6e1702c816e513fdab689750584c66bbedd/onnx-1.24.0-cp312-abi3-win_amd64.whl",
          "98c0b35d11f6d458467e133c577e8787333035b21ca43f3d8d39324e57ea4802", 3145398 },
        { "onnxconverter_common-1.16.0-py2.py3-none-any.whl", PYPI "4a/67/8dca1868a6e226f8d3f7d666cb6a48b79a60aad5267b16b24627cd8d9eb8/onnxconverter_common-1.16.0-py2.py3-none-any.whl",
          "df39ee96f17fff119dff10dd245467651b60b9e8a96020eb93402239794852f7", 89511 },
        { "packaging-26.4-py3-none-any.whl", PYPI "ba/7b/5504f91c9c2733f693d7759e50ede5d27119d4da7e5836c46d3b5ff81d56/packaging-26.4-py3-none-any.whl",
          "81383611a09c1bc0b08b76e0fd5829d7c6824c65b27a6aee339da133f4233ea2", 140049 },
        { "protobuf-7.37.1-cp310-abi3-win_amd64.whl", PYPI "42/58/ad17a11e101083565f338e9d21aa31bff4a10a81cbfec25f3dc6153bee11/protobuf-7.37.1-cp310-abi3-win_amd64.whl",
          "95e9203bdda228df098d4edee78602d00d31939189cddebd488e2c3990834cc8", 473735 },
    }, {
        { "rife_v4.22_lite.7z", VSMLRT "external-models/rife_v4.22_lite.7z",
          "e7c3872fd217663911f0b89a5940bdc314f5a061fd5fa8639fd1674d31d2f1cf", 16745789 },
    }, {
        { "rife_v4.25_lite.7z", VSMLRT "external-models/rife_v4.25_lite.7z",
          "7d53e29fff5e67345b19f4ce97dfd1e34b490eedc752df2236904fda1a13842c", 20936472 },
    }, {
        { "rife_v4.25.7z", VSMLRT "external-models/rife_v4.25.7z",
          "172fe975c1775134bb87108e4ec6d1a89e861cc5d3be2ac23bf08afe5ed626b8", 21026388 },
    }, {
        { "rife_v4.26.7z", VSMLRT "external-models/rife_v4.26.7z",
          "dfdabd84a2a3db773f87604b8cc255e94a6a72f13550d910ccd3b4ee2606cd4f", 19591599 },
    } };
    return list[id];
}

// free space needed on top of the download, for unpacking
auto unpackedSize(Addons::Id id) -> qint64
{
    const qint64 mb = 1024 * 1024;
    return id == Addons::Rife ? 150 * mb : id == Addons::TensorRt ? 4300 * mb : 60 * mb;
}

auto dependency(Addons::Id id) -> int
{
    return id == Addons::Rife ? -1 : id == Addons::TensorRt ? Addons::Rife : Addons::TensorRt;
}

auto modelFile(Addons::Id id) -> QString
{
    switch (id) {
    case Addons::ModelV422Lite: return u"rife_v4.22_lite.onnx"_q;
    case Addons::ModelV425Lite: return u"rife_v4.25_lite.onnx"_q;
    case Addons::ModelV425:     return u"rife_v4.25.onnx"_q;
    case Addons::ModelV426:     return u"rife_v4.26.onnx"_q;
    default:                    return u"rife_v4.6.onnx"_q; // comes with TensorRT
    }
}

const QString RuntimeName = u"/frame-generation"_q;
const QString DownloadName = u"/frame-generation.download"_q;

auto downloadDir(const QString &folder, Addons::Id id) -> QString
{
    static const char *names[] = { "rife", "tensorrt", "rife_v4.22_lite", "rife_v4.25_lite", "rife_v4.25", "rife_v4.26" };
    return folder % DownloadName % '/'_q % QString::fromLatin1(names[id]);
}

auto hideConsole(QProcess &proc) -> void
{
#ifdef Q_OS_WIN
    proc.setCreateProcessArgumentsModifier([] (QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#else
    Q_UNUSED(proc);
#endif
}

// size of a file that another process is writing: the directory entry lags behind, an open handle doesn't
auto liveSize(const QString &path) -> qint64
{
    QFile file(path);
    return file.open(QFile::ReadOnly) ? file.size() : 0;
}

// Runs one piece of work in the background. The work returns an error message, or an empty string.
class Job : public QThread {
public:
    using Report = std::function<void(Addons::State, qint64, qint64, double)>;
    std::function<QString(Job&)> work;
    Report report;
    std::atomic<bool> canceled{false};
    QString error;

    auto runProcess(QProcess &proc, const std::function<void()> &tick) -> bool // false: could not start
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
protected:
    void run() final { error = work(*this); }
};

// ---- the work, everything below runs in the job's thread ----

auto curlError(int code, const QString &detail) -> QString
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

auto download(Job &job, const QString &url, const QString &part, const std::function<void()> &tick) -> QString
{
#ifdef Q_OS_WIN
    wchar_t sys[MAX_PATH] = {0};
    GetSystemDirectoryW(sys, MAX_PATH);
    const QString curl = QString::fromWCharArray(sys) % "\\curl.exe"_a;
    if (!QFileInfo::exists(curl))
        return Addons::tr("Windows' curl.exe is missing (needs Windows 10 version 1803 or newer)");
#else
    const QString curl = u"curl"_q;
#endif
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

auto isIntact(Job &job, const QString &path, const File &file) -> bool
{
    QFile f(path);
    if (f.size() != file.size || !f.open(QFile::ReadOnly))
        return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!f.atEnd() && !job.canceled) {
        const auto block = f.read(4 << 20);
        if (block.isEmpty())
            return false;
        hash.addData(block);
    }
    return !job.canceled && hash.result().toHex() == file.sha256;
}

auto unpack(Job &job, const QString &archive, const QString &to, const QStringList &args = QStringList()) -> QString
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

auto moveFile(const QString &from, const QString &to) -> QString
{
    QDir().mkpath(QFileInfo(to).absolutePath());
    if (QFile::exists(to) && !QFile::remove(to))
        return Addons::tr("%1 is in use. Close all Bomi windows and try again").arg(QFileInfo(to).fileName());
    if (!QFile::rename(from, to))
        return Addons::tr("Could not install %1").arg(QFileInfo(to).fileName());
    return QString();
}

// Moves everything in a folder. 'last' is moved at the end: it marks the add-on as installed.
auto moveTree(const QString &from, const QString &to, const QString &last = QString()) -> QString
{
    const QDir dir(from);
    if (!dir.exists())
        return Addons::tr("The download is incomplete: %1").arg(dir.dirName());
    QDirIterator it(from, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    QStringList names;
    while (it.hasNext())
        names.push_back(dir.relativeFilePath(it.next()));
    if (!last.isEmpty()) {
        if (!names.removeOne(last))
            return Addons::tr("The download is incomplete: %1").arg(last);
        names.push_back(last);
    }
    for (auto &name : names) {
        const auto error = moveFile(from % '/'_q % name, to % '/'_q % name);
        if (!error.isEmpty())
            return error;
    }
    return QString();
}

auto install(Job &job, Addons::Id id, const QString &dl, const QString &root) -> QString
{
    const QString stage = dl % "/unpacked"_a;
    QDir(stage).removeRecursively();
    QDir().mkpath(stage);
    const QString plugins = root % "/vs-plugins"_a;
    const QStringList zip{ u"-tzip"_q }; // wheels are zip files with another name
    QString error;
#define DO(what) { error = (what); if (!error.isEmpty() || job.canceled) return error; }
    if (id == Addons::Rife) {
        const QString vs = stage % "/vs"_a, whl = stage % "/whl"_a, msvc = stage % "/msvc"_a, rt = stage % "/runtime"_a;
        DO(unpack(job, dl % "/VapourSynth64-Portable-R73.zip"_a, vs));
        DO(unpack(job, vs % "/wheel/vapoursynth-73-cp312-abi3-win_amd64.whl"_a, whl, zip));
        DO(unpack(job, dl % "/msvc_runtime-14.51.36231-cp312-cp312-win_amd64.whl"_a, msvc, zip));
        DO(unpack(job, dl % "/python-3.12.10-embed-amd64.zip"_a, rt));
        const auto dlls = QDir(vs).entryList({ u"VSScript.dll"_q, u"portable.vs"_q, u"msvcp140*.dll"_q,
                                               u"vcruntime140*.dll"_q, u"concrt140.dll"_q }, QDir::Files);
        for (auto &name : dlls)
            DO(moveFile(vs % '/'_q % name, rt % '/'_q % name));
        DO(moveTree(vs % "/vs-coreplugins"_a, rt % "/vs-coreplugins"_a));
        DO(moveFile(whl % "/vapoursynth.pyd"_a, rt % "/vapoursynth.pyd"_a));
        DO(moveFile(whl % "/vapoursynth-73.data/data/Lib/site-packages/vapoursynth.dll"_a, rt % "/vapoursynth.dll"_a));
        DO(moveFile(msvc % "/msvc_runtime-14.51.36231.data/data/vcomp140.dll"_a, rt % "/vcomp140.dll"_a));
        // copies: the downloads stay complete until the end, so a failed installation can be repeated
        const QString model = rt % "/vs-plugins/models/rife-v4.6_ensembleFalse"_a;
        QDir().mkpath(model);
        if (!QFile::copy(dl % "/librife_windows_x86-64.dll"_a, rt % "/vs-plugins/librife_windows_x86-64.dll"_a)
                || !QFile::copy(dl % "/flownet.bin"_a, model % "/flownet.bin"_a)
                || !QFile::copy(dl % "/flownet.param"_a, model % "/flownet.param"_a))
            return Addons::tr("Could not write to %1").arg(QDir::toNativeSeparators(rt));
        DO(moveTree(rt, root, u"VSScript.dll"_q));
    } else if (id == Addons::TensorRt) {
        // the package also has other plugins, models and TensorRT RTX, which Bomi doesn't use
        DO(unpack(job, dl % "/vsmlrt-windows-x64-tensorrt.v16.4.test1.7z.001"_a, stage % "/trt"_a,
                  { u"vstrt.dll"_q, u"vsmlrt-cuda"_q, u"models\\rife"_q, u"-xr!tensorrt_*"_q }));
        DO(unpack(job, dl % "/scripts.v16.4.test1.7z"_a, stage % "/scripts"_a));
        for (auto &file : files(id)) {
            const auto name = QString::fromLatin1(file.name);
            if (name.endsWith(".whl"_a))
                DO(unpack(job, dl % '/'_q % name, stage % "/pylibs"_a, zip));
        }
        QString base;
        QDirIterator it(stage % "/trt"_a, { u"vstrt.dll"_q }, QDir::Files, QDirIterator::Subdirectories);
        if (it.hasNext())
            base = QFileInfo(it.next()).absolutePath();
        if (base.isEmpty())
            return Addons::tr("The download is incomplete: %1").arg(u"vstrt.dll"_q);
        DO(moveTree(stage % "/pylibs"_a, plugins % "/pylibs"_a));
        DO(moveTree(base % "/models/rife"_a, plugins % "/models/rife"_a));
        DO(moveTree(base % "/vsmlrt-cuda"_a, plugins % "/vsmlrt-cuda"_a));
        DO(moveFile(stage % "/scripts/vsmlrt.py"_a, plugins % "/vsmlrt.py"_a));
        DO(moveFile(base % "/vstrt.dll"_a, plugins % "/vstrt.dll"_a));
    } else {
        DO(unpack(job, dl % '/'_q % QString::fromLatin1(files(id).first().name), stage));
        const auto name = modelFile(id);
        DO(moveFile(stage % "/rife/"_a % name, plugins % "/models/rife/"_a % name));
    }
#undef DO
    return QString();
}

auto downloadAndInstall(Job &job, Addons::Id id, const QString &folder) -> QString
{
    auto error = Addons::checkFolder(folder);
    if (!error.isEmpty())
        return error;
    const auto dl = downloadDir(folder, id);
    if (!QDir().mkpath(dl))
        return Addons::tr("Could not write to %1").arg(QDir::toNativeSeparators(folder));
    QLockFile lock(folder % DownloadName % "/lock"_a);
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return Addons::tr("Another Bomi window is downloading right now");

    qint64 total = 0, done = 0, have = 0;
    for (auto &file : files(id)) {
        const QString path = dl % '/'_q % QString::fromLatin1(file.name);
        total += file.size;
        have += qMax(liveSize(path), liveSize(path % ".part"_a));
    }
    const qint64 need = total - have + unpackedSize(id);
    const qint64 available = QStorageInfo(folder).bytesAvailable();
    if (available >= 0 && available < need)
        return Addons::tr("Not enough space on the disk: %1 needed, %2 free")
                .arg(Addons::sizeText(need), Addons::sizeText(available));

    QElapsedTimer clock; clock.start();
    qint64 lastTime = 0, lastDone = have;
    double rate = 0;
    for (auto &file : files(id)) {
        const QString path = dl % '/'_q % QString::fromLatin1(file.name), part = path % ".part"_a;
        if (QFile::exists(path)) { // from an earlier try, or put there by the user: check it like a new one
            QFile::remove(part);
            QFile::rename(path, part);
        }
        for (int attempt = 0; !QFile::exists(path); ++attempt) {
            if (liveSize(part) > file.size)
                QFile::remove(part);
            if (liveSize(part) < file.size) {
                error = download(job, QString::fromLatin1(file.url), part, [&] () {
                    const qint64 now = done + liveSize(part), time = clock.elapsed();
                    if (time - lastTime >= 1000) {
                        const double current = qMax<qint64>(0, now - lastDone) * 1000.0 / (time - lastTime);
                        rate = rate > 0 ? rate * 0.7 + current * 0.3 : current;
                        lastTime = time;
                        lastDone = now;
                    }
                    job.report(Addons::Downloading, now, total, rate);
                });
                if (!error.isEmpty() || job.canceled)
                    return error;
            }
            job.report(Addons::Checking, done + file.size, total, 0);
            if (isIntact(job, part, file)) {
                if (!QFile::rename(part, path))
                    return Addons::tr("Could not write to %1").arg(QDir::toNativeSeparators(dl));
                break;
            }
            if (job.canceled)
                return QString();
            QFile::remove(part);
            if (attempt > 0)
                return Addons::tr("The downloaded file is damaged (%1)").arg(QString::fromLatin1(file.name));
        }
        done += file.size;
    }
    job.report(Addons::Installing, total, total, 0);
    error = install(job, id, dl, folder % RuntimeName);
    if (!error.isEmpty() || job.canceled) {
        QDir(dl % "/unpacked"_a).removeRecursively();
        return error;
    }
    QDir(dl).removeRecursively();
    return QString();
}

auto moveFolder(Job &job, const QString &from, const QString &to) -> QString // full paths of the runtime folder
{
    QDir().mkpath(QFileInfo(to).absolutePath());
    if (QDir().rename(from, to))
        return QString();
    // another drive: copy, then delete
    qint64 total = 0, done = 0;
    QStringList names;
    const QDir dir(from);
    for (QDirIterator it(from, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); it.hasNext(); ) {
        it.next();
        total += it.fileInfo().size();
        names.push_back(dir.relativeFilePath(it.filePath()));
    }
    const qint64 available = QStorageInfo(QFileInfo(to).absolutePath()).bytesAvailable();
    if (available >= 0 && available < total)
        return Addons::tr("Not enough space on the disk: %1 needed, %2 free")
                .arg(Addons::sizeText(total), Addons::sizeText(available));
    const QString temp = to % ".moving"_a; // incomplete until everything is copied
    QDir(temp).removeRecursively();
    for (auto &name : names) {
        const QString source = from % '/'_q % name, target = temp % '/'_q % name;
        QDir().mkpath(QFileInfo(target).absolutePath());
        if (job.canceled || !QFile::copy(source, target)) {
            QDir(temp).removeRecursively();
            return job.canceled ? QString() : Addons::tr("Could not copy %1").arg(name);
        }
        done += QFileInfo(source).size();
        job.report(Addons::Moving, done, total, 0);
    }
    if (!QDir().rename(temp, to)) {
        QDir(temp).removeRecursively();
        return Addons::tr("Could not write to %1").arg(QDir::toNativeSeparators(to));
    }
    QDir(from).removeRecursively();
    return QString();
}

} // namespace

struct Addons::Data {
    Addons *p = nullptr;
    QSettings *settings = nullptr;
    QString folder;         // absolute
    QString legacy;         // <exe>/vapoursynth of older builds, if it could not be moved
    Status status[Count];   // only what is going on or went wrong; the rest is read from the disk
    QList<int> queue;
    Job *job = nullptr;
    int current = -1;       // id of the running download, -1 = none or moving
    bool moving = false;
    QString moveError;

    static auto defaultFolder() -> QString { return QCoreApplication::applicationDirPath() % "/downloads"_a; }
    auto resolve(const QString &path) const -> QString
    {
        if (path.isEmpty())
            return defaultFolder();
        return QDir::cleanPath(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(path));
    }
    auto save(const QString &path) -> void
    {
        // relative inside Bomi's own folder, so that one can be moved around
        const QDir app(QCoreApplication::applicationDirPath());
        const auto relative = app.relativeFilePath(path);
        const bool inside = !relative.startsWith(".."_a) && QDir::isRelativePath(relative);
        folder = path;
        settings->setValue(u"folder"_q, path == defaultFolder() ? QString() : inside ? relative : path);
    }
    auto run(const std::function<QString(Job&)> &work, const std::function<void(QString, bool)> &done) -> void
    {
        job = new Job;
        job->work = work;
        auto p = this->p;
        job->report = [this, p] (State state, qint64 now, qint64 total, double rate) {
            QMetaObject::invokeMethod(p, [=] () {
                if (!job)
                    return;
                Status s; s.state = state; s.done = now; s.total = total; s.rate = rate;
                if (moving) {
                    for (auto &one : status) one = s;
                } else if (current >= 0)
                    status[current] = s;
                emit p->changed();
            }, Qt::QueuedConnection);
        };
        QObject::connect(job, &QThread::finished, p, [this, done] () {
            auto finished = job;
            job = nullptr;
            done(finished->error, finished->canceled);
            finished->deleteLater();
        });
        job->start(QThread::LowPriority);
    }
    auto next() -> void
    {
        if (job || moving)
            return;
        while (!queue.isEmpty()) {
            const auto id = static_cast<Id>(queue.takeFirst());
            const int dep = dependency(id);
            if (p->isInstalled(id)) {
                status[id] = Status();
                continue;
            }
            if (dep >= 0 && !p->isInstalled(static_cast<Id>(dep))) {
                status[id] = Status();
                if (status[dep].state == Failed) {
                    status[id].state = Failed;
                    status[id].error = tr("%1 has to be installed first").arg(name(static_cast<Id>(dep)));
                }
                continue;
            }
            current = id;
            status[id] = Status();
            status[id].state = Downloading;
            status[id].total = downloadSize(id);
            status[id].done = partial(id);
            const auto to = folder;
            _Info("Download %% to %%", name(id), to);
            run([=] (Job &job) { return downloadAndInstall(job, id, to); }, [=] (const QString &error, bool canceled) {
                current = -1;
                status[id] = Status();
                QDir().rmdir(to % DownloadName); // only works when nothing unfinished is left in it
                if (!canceled && !error.isEmpty()) {
                    _Error("%%: %%", name(id), error);
                    status[id].state = Failed;
                    status[id].error = error;
                    emit p->failed(id);
                } else if (!canceled && !p->isInstalled(id)) {
                    status[id].state = Failed;
                    status[id].error = tr("Some files are missing after the installation");
                    emit p->failed(id);
                } else if (!canceled)
                    emit p->installed(id);
                next();
                emit p->changed();
            });
            break;
        }
        emit p->changed();
    }
    auto partial(Id id) const -> qint64
    {
        qint64 sum = 0;
        const auto dl = downloadDir(folder, id);
        if (!QFileInfo::exists(dl))
            return 0;
        for (auto &file : files(id)) {
            const QString path = dl % '/'_q % QString::fromLatin1(file.name);
            sum += qMax(QFileInfo(path).size(), QFileInfo(path % ".part"_a).size());
        }
        return sum;
    }
    auto applyFolder(const QString &to, bool move) -> void
    {
        const QString from = legacy.isEmpty() ? QString(folder % RuntimeName) : legacy;
        const QString target = to % RuntimeName;
        if (!move || !QFileInfo::exists(from) || QFileInfo::exists(target)) {
            legacy.clear();
            save(to);
            emit p->changed();
            return;
        }
        moving = true;
        for (auto &s : status) {
            s = Status();
            s.state = Moving;
        }
        run([=] (Job &job) { return moveFolder(job, from, target); }, [=] (const QString &error, bool canceled) {
            moving = false;
            for (auto &s : status)
                s = Status();
            moveError = error;
            if (error.isEmpty() && !canceled) {
                legacy.clear();
                save(to);
                for (int id = 0; id < Count; ++id)
                    if (p->isInstalled(static_cast<Id>(id)))
                        emit p->installed(id);
            } else if (!error.isEmpty()) {
                _Error("Moving to %% failed: %%", target, error);
                status[Rife].state = Failed;
                status[Rife].error = tr("Moving the files failed, they stay where they were. %1").arg(error);
            }
            next();
            emit p->changed();
        });
        emit p->changed();
    }
};

Addons::Addons()
    : QObject(qApp), d(new Data)
{
    d->p = this;
    d->settings = new QSettings(_WritablePath(Location::Config) % "/addons.ini"_a, QSettings::IniFormat, this);
    d->folder = d->resolve(d->settings->value(u"folder"_q).toString());

    // builds before this feature had the files in <exe>/vapoursynth
    const QString old = QCoreApplication::applicationDirPath() % "/vapoursynth"_a;
    if (!isLoaded() && QFileInfo::exists(old % "/VSScript.dll"_a) && !hasFiles(d->folder)) {
        if (!QDir().mkpath(d->folder) || !QDir().rename(old, d->folder % RuntimeName))
            d->legacy = old; // another window uses it: leave it there for now
    }
    const auto pending = d->settings->value(u"pending-folder"_q).toString();
    if (!pending.isEmpty() && !isLoaded()) {
        const bool move = d->settings->value(u"pending-move"_q).toBool();
        d->settings->remove(u"pending-folder"_q);
        d->settings->remove(u"pending-move"_q);
        d->applyFolder(d->resolve(pending), move);
    }
}

Addons::~Addons()
{
    d->queue.clear();
    if (d->job) {
        disconnect(d->job, nullptr, this, nullptr);
        d->job->canceled = true;
        if (d->job->wait(8000))
            delete d->job;
    }
    delete d;
}

auto Addons::instance() -> Addons*
{
    static Addons *addons = new Addons;
    return addons;
}

auto Addons::name(Id id) -> QString
{
    switch (id) {
    case Rife:          return tr("RIFE frame generation");
    case TensorRt:      return u"TensorRT"_q;
    case ModelV422Lite: return tr("Model RIFE v4.22 lite");
    case ModelV425Lite: return tr("Model RIFE v4.25 lite");
    case ModelV425:     return tr("Model RIFE v4.25");
    case ModelV426:     return tr("Model RIFE v4.26");
    default:            return QString();
    }
}

auto Addons::description(Id id) -> QString
{
    switch (id) {
    case Rife:          return tr("Runs with Vulkan on any graphics card");
    case TensorRt:      return tr("Much faster on NVIDIA cards. Needs RIFE. Includes model v4.6");
    case ModelV422Lite: return tr("Fast. Needs TensorRT");
    case ModelV425Lite: return tr("Fast, newer. Needs TensorRT");
    case ModelV425:     return tr("Better quality. Needs TensorRT");
    case ModelV426:     return tr("Newest, slowest. Needs TensorRT");
    default:            return QString();
    }
}

auto Addons::downloadSize(Id id) -> qint64
{
    qint64 sum = 0;
    for (auto &file : files(id))
        sum += file.size;
    return sum;
}

auto Addons::sizeText(qint64 bytes) -> QString
{
    const double mb = bytes / 1e6;
    return mb >= 1000 ? tr("%1 GB").arg(mb / 1000, 0, 'f', 1) : tr("%1 MB").arg(mb, 0, 'f', mb < 10 ? 1 : 0);
}

auto Addons::folder() const -> QString { return d->folder; }

auto Addons::runtimeDir() const -> QString
{
    return QDir::toNativeSeparators(d->legacy.isEmpty() ? QString(d->folder % RuntimeName) : d->legacy);
}

auto Addons::isInstalled(Id id) const -> bool
{
    if (d->moving)
        return false;
    const auto dir = runtimeDir();
    auto has = [&] (const char *name) { return QFileInfo::exists(dir % '/'_q % QString::fromLatin1(name)); };
    switch (id) {
    case Rife:
        return has("VSScript.dll") && has("vapoursynth.dll") && has("python312.dll")
                && has("vs-plugins/librife_windows_x86-64.dll")
                && has("vs-plugins/models/rife-v4.6_ensembleFalse/flownet.bin");
    case TensorRt:
        return has("vs-plugins/vstrt.dll") && has("vs-plugins/vsmlrt.py") && has("vs-plugins/vsmlrt-cuda/trtexec.exe")
                && has("vs-plugins/pylibs/onnx/__init__.py");
    default:
        return QFileInfo::exists(dir % "/vs-plugins/models/rife/"_a % modelFile(id));
    }
}

auto Addons::status(Id id) const -> Status
{
    auto s = d->status[id];
    if (s.state != NotInstalled && s.state != Failed)
        return s;
    if (s.state == Failed && d->moveError.isEmpty() && isInstalled(id))
        s = Status();
    if (s.state == NotInstalled) {
        s.total = downloadSize(id);
        if (isInstalled(id))
            s.state = Installed;
        else if ((s.done = d->partial(id)) > 0)
            s.state = Paused;
    }
    return s;
}

auto Addons::statusText(Id id) const -> QString
{
    const auto s = status(id);
    const int percent = s.total > 0 ? int(s.done * 100 / s.total) : 0;
    switch (s.state) {
    case Installed:    return tr("%1: installed").arg(name(id));
    case Queued:       return tr("%1: waiting to download").arg(name(id));
    case Downloading:  return tr("%1: downloading %2% (%3 of %4, %5/s)").arg(name(id)).arg(percent)
                                .arg(sizeText(s.done), sizeText(s.total), sizeText(s.rate));
    case Checking:     return tr("%1: checking the download").arg(name(id));
    case Installing:   return tr("%1: installing").arg(name(id));
    case Paused:       return tr("%1: download paused at %2%").arg(name(id)).arg(percent);
    case Moving:       return tr("Moving the downloaded files, %1%").arg(percent);
    case Failed:       return tr("%1: %2").arg(name(id), s.error);
    default:           break;
    }
    if (d->folder != Data::defaultFolder() && !QFileInfo::exists(d->folder))
        return tr("Download folder not found: %1").arg(QDir::toNativeSeparators(d->folder));
    return tr("%1 is not installed (Preferences > Downloads)").arg(name(id));
}

auto Addons::missingFor(int backend, int model) const -> QVector<Id>
{
    QVector<Id> ids{ Rife };
    if (backend == 1) {
        ids.push_back(TensorRt);
        static const Id models[] = { TensorRt, ModelV422Lite, ModelV425Lite, ModelV425, ModelV426 };
        const auto id = models[qBound(0, model, 4)];
        if (id != TensorRt)
            ids.push_back(id);
    }
    QVector<Id> missing;
    for (auto id : ids)
        if (!isInstalled(id))
            missing.push_back(id);
    return missing;
}

auto Addons::download(Id id) -> void
{
    if (isInstalled(id) || d->current == id || d->queue.contains(id) || d->moving)
        return;
    const int dep = dependency(id);
    if (dep >= 0)
        download(static_cast<Id>(dep));
    d->moveError.clear();
    d->status[id] = Status();
    d->status[id].state = Queued;
    d->queue.push_back(id);
    d->next();
    emit changed();
}

auto Addons::pause(Id id) -> void
{
    if (d->current == id) {
        if (d->job)
            d->job->canceled = true;
    } else if (d->queue.removeOne(id))
        d->status[id] = Status();
    emit changed();
}

auto Addons::discard(Id id) -> void
{
    if (d->current == id)
        return;
    d->queue.removeOne(id);
    d->status[id] = Status();
    d->moveError.clear();
    QDir(downloadDir(d->folder, id)).removeRecursively();
    QDir().rmdir(d->folder % DownloadName);
    emit changed();
}

auto Addons::dependents(Id id) const -> QVector<Id>
{
    QVector<Id> ids;
    for (int i = 0; i < Count; ++i) {
        const auto one = static_cast<Id>(i);
        for (int dep = dependency(one); dep >= 0; dep = dependency(static_cast<Id>(dep)))
            if (dep == id && isInstalled(one))
                ids.push_back(one);
    }
    return ids;
}

auto Addons::remove(Id id) -> QString
{
    if (isLoaded())
        return tr("Frame generation was used since Bomi started, so its files are in use.\n"
                  "Turn frame generation off, restart Bomi, then remove it.");
    if (isBusy())
        return tr("Wait until the current download is finished, or pause it.");
    const QString root = runtimeDir(), plugins = root % "/vs-plugins"_a;
    const auto inUse = tr("Some files could not be deleted. Close all other Bomi windows and try again.");
    bool ok = true;
    if (id == Rife)
        ok = QDir(root).removeRecursively();
    else if (id == TensorRt) {
        // everything in there except the Vulkan RIFE
        ok &= !QFileInfo::exists(root % "/trt-engines"_a) || QDir(root % "/trt-engines"_a).removeRecursively();
        const auto clean = [&] (const QString &dir, const QStringList &keep) {
            for (auto &info : QDir(dir).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden)) {
                if (keep.contains(info.fileName()))
                    continue;
                ok &= info.isDir() ? QDir(info.filePath()).removeRecursively() : QFile::remove(info.filePath());
            }
        };
        clean(plugins, { u"librife_windows_x86-64.dll"_q, u"models"_q });
        clean(plugins % "/models"_a, { u"rife-v4.6_ensembleFalse"_q });
    } else
        ok = QFile::remove(plugins % "/models/rife/"_a % modelFile(id));
    emit changed();
    return ok ? QString() : inUse;
}

auto Addons::hasFiles(const QString &folder) -> bool
{
    return QFileInfo::exists(folder % RuntimeName);
}

auto Addons::checkFolder(const QString &folder) -> QString
{
    if (!QDir().mkpath(folder))
        return tr("The folder does not exist and can't be created: %1").arg(QDir::toNativeSeparators(folder));
    QTemporaryFile test(folder % "/bomi-XXXXXX"_a);
    if (!test.open())
        return tr("Bomi is not allowed to write to %1").arg(QDir::toNativeSeparators(folder));
    return QString();
}

auto Addons::setFolder(const QString &folder, bool move) -> bool
{
    const auto path = QDir::cleanPath(folder);
    if (isLoaded()) {
        d->settings->setValue(u"pending-folder"_q, path);
        d->settings->setValue(u"pending-move"_q, move);
        emit changed();
        return false;
    }
    if (path != d->folder && !isBusy())
        d->applyFolder(path, move);
    return true;
}

auto Addons::pendingFolder() const -> QString
{
    return d->settings->value(u"pending-folder"_q).toString();
}

auto Addons::isBusy() const -> bool { return d->job || !d->queue.isEmpty(); }

auto Addons::isLoaded() -> bool
{
#ifdef Q_OS_WIN
    return GetModuleHandleW(L"VSScript.dll") != nullptr;
#else
    return false;
#endif
}

auto Addons::activate() -> void
{
#ifdef Q_OS_WIN
    if (isLoaded())
        return;
    // mpv loads VSScript.dll from this path; Python and the VC++ runtime sit next to it
    const auto dir = runtimeDir();
    const QString dll = dir % "\\VSScript.dll"_a;
    SetDllDirectoryW(reinterpret_cast<const wchar_t*>(dir.utf16()));
    _wputenv_s(L"VSSCRIPT_PATH", reinterpret_cast<const wchar_t*>(dll.utf16()));
#endif
}
