#include "updatedialog.hpp"
#include "misc/addons.hpp"
#include "misc/job.hpp"
#include "misc/log.hpp"
#include "player/app.hpp"
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QLockFile>
#include <QProgressBar>
#include <QStorageInfo>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextList>
#include <QTextTable>
#include <QVersionNumber>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

DECLARE_LOG_CONTEXT(Update)

namespace {

const char *const Latest = "https://api.github.com/repos/syn-chromatic-forks/bomi/releases/latest";

struct Release {
    QVersionNumber version;
    QString page, notes, url;
    QByteArray sha256;
    qint64 size = 0;
};

auto appDir() -> QString { return QCoreApplication::applicationDirPath(); }
auto workDir() -> QString { return appDir() % "/update"_a; } // on the same drive, so that files can be renamed

auto versionText(const QVersionNumber &v) -> QString // 2.1.0 -> 2.1
{
    return v.microVersion() ? v.toString() : QString::number(v.majorVersion()) % '.'_q % QString::number(v.minorVersion());
}

auto currentVersion() -> QVersionNumber { return QVersionNumber::fromString(QString::fromLatin1(cApp.version())); }

// ---- in the job's thread ----

auto findLatest(Job &job, Release *release) -> QString
{
    auto error = Addons::checkFolder(workDir());
    if (!error.isEmpty())
        return error;
    const QString path = workDir() % "/latest.json"_a;
    QFile::remove(path);
    error = download(job, QString::fromLatin1(Latest), path, nullptr);
    if (!error.isEmpty() || job.canceled)
        return error;
    QFile file(path);
    file.open(QFile::ReadOnly);
    const auto json = QJsonDocument::fromJson(file.readAll()).object();
    auto tag = json[u"tag_name"_q].toString();
    if (tag.startsWith('v'_q, Qt::CaseInsensitive))
        tag.remove(0, 1);
    release->version = QVersionNumber::fromString(tag);
    release->page = json[u"html_url"_q].toString();
    release->notes = json[u"body"_q].toString();
    if (release->version.isNull())
        return UpdateDialog::tr("GitHub's answer could not be read");
    for (auto value : json[u"assets"_q].toArray()) {
        const auto asset = value.toObject();
        const auto name = asset[u"name"_q].toString(), digest = asset[u"digest"_q].toString();
        if (!name.startsWith("Bomi-"_a) || !name.endsWith("-win64.zip"_a))
            continue;
        release->url = asset[u"browser_download_url"_q].toString();
        release->size = qint64(asset[u"size"_q].toDouble());
        if (digest.startsWith("sha256:"_a))
            release->sha256 = digest.mid(7).toLatin1().toLower();
    }
    return QString();
}

auto fetch(Job &job, const Release &release) -> QString // to workDir()/new
{
    auto error = Addons::checkFolder(workDir());
    if (!error.isEmpty())
        return error;
    const qint64 available = QStorageInfo(workDir()).bytesAvailable(), need = release.size * 5;
    if (available >= 0 && available < need)
        return UpdateDialog::tr("Not enough space on the disk: %1 needed, %2 free")
                .arg(Addons::sizeText(need), Addons::sizeText(available));
    const QString zip = workDir() % "/bomi.zip"_a, stage = workDir() % "/new"_a;
    QFile::remove(zip); // may be from another version
    QElapsedTimer clock; clock.start();
    error = download(job, release.url, zip, [&] () {
        const auto done = liveSize(zip);
        job.report(0, done, release.size, done * 1000.0 / qMax<qint64>(1, clock.elapsed()));
    });
    if (!error.isEmpty() || job.canceled)
        return error;
    job.report(1, 0, 0, 0);
    if (!isIntact(job, zip, release.size, release.sha256))
        return job.canceled ? QString() : UpdateDialog::tr("The downloaded file is damaged");
    if (QFileInfo::exists(stage) && !QDir(stage).removeRecursively())
        return UpdateDialog::tr("Could not write to %1").arg(QDir::toNativeSeparators(stage));
    error = unpack(job, zip, stage);
    if (!error.isEmpty() || job.canceled)
        return error;
    if (!QFileInfo::exists(stage % "/Bomi/bomi.exe"_a) || !QFileInfo::exists(stage % "/Bomi/tools/7za.exe"_a))
        return UpdateDialog::tr("The downloaded file does not contain Bomi");
    return QString();
}

// ---- replacing the files ----

auto isRunningTwice() -> bool
{
#ifdef Q_OS_WIN
    const auto self = QFileInfo(QCoreApplication::applicationFilePath());
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    bool found = false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok && !found; ok = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == GetCurrentProcessId()
                || self.fileName().compare(QString::fromWCharArray(entry.szExeFile), Qt::CaseInsensitive))
            continue;
        if (const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID)) {
            wchar_t path[2048];
            DWORD size = 2048;
            found = QueryFullProcessImageNameW(process, 0, path, &size)
                    && QFileInfo(QString::fromWCharArray(path, size)) == self;
            CloseHandle(process);
        }
    }
    CloseHandle(snapshot);
    return found;
#else
    return false;
#endif
}

auto rename(const QString &from, const QString &to) -> bool
{
    for (int i = 0; i < 15; ++i) { // a virus scanner may have the new files open for a moment
        if (QDir().rename(from, to))
            return true;
        QThread::msleep(200);
    }
    return false;
}

// A running program can't be overwritten, but it can be renamed. So the old files move to workDir()/old, and back again
// if anything fails.
class Swap {
public:
    auto run() -> QString
    {
        const QString from = workDir() % "/new/Bomi"_a, old = workDir() % "/old"_a;
        if (QFileInfo::exists(old) && !QDir(old).removeRecursively())
            return UpdateDialog::tr("Could not write to %1").arg(QDir::toNativeSeparators(old));
        QDir().mkpath(old);
        const auto names = QDir(from).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
        for (auto &name : names) {
            // these belong to the user
            if (!name.compare("config"_a, Qt::CaseInsensitive) || !name.compare("downloads"_a, Qt::CaseInsensitive)
                    || !name.compare("bomi.ini"_a, Qt::CaseInsensitive))
                continue;
            const QString target = appDir() % '/'_q % name, backup = old % '/'_q % name;
            const bool exists = QFileInfo::exists(target);
            if (exists && !rename(target, backup)) {
                undo();
                return UpdateDialog::tr("%1 is in use and could not be replaced. Bomi was not changed.").arg(name);
            }
            if (exists)
                m_moved.push_back({ backup, target });
            if (!rename(from % '/'_q % name, target)) {
                undo();
                return UpdateDialog::tr("%1 could not be installed. Bomi was not changed.").arg(name);
            }
            m_added.push_back({ target, from % '/'_q % name });
        }
        // skins that the user put next to Bomi's own
        const QDir skins(old % "/skins"_a);
        for (auto &name : skins.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString target = appDir() % "/skins/"_a % name;
            if (!QFileInfo::exists(target) && QDir().rename(skins.filePath(name), target))
                m_skins.push_back({ target, skins.filePath(name) });
        }
        return QString();
    }
    auto undo() -> void
    {
        for (auto list : { &m_skins, &m_added, &m_moved }) {
            for (int i = list->size() - 1; i >= 0; --i)
                if (!rename(list->at(i).first, list->at(i).second))
                    _Error("Could not move %% back to %%", list->at(i).first, list->at(i).second);
            list->clear();
        }
    }
private:
    QVector<QPair<QString, QString>> m_skins, m_added, m_moved; // from, to: how to undo it
};

} // namespace

// Markdown with some air: Qt puts everything close together and draws tables with double lines
static auto showNotes(QTextBrowser *view, const QString &markdown) -> void
{
    view->setMarkdown(markdown);
    auto doc = view->document();
    doc->setDocumentMargin(14);
    const double size = view->font().pointSizeF();
    for (auto frame : doc->rootFrame()->childFrames()) {
        const auto table = qobject_cast<QTextTable*>(frame);
        if (!table)
            continue;
        bool empty = table->rows() > 1;
        for (int c = 0; c < table->columns() && empty; ++c) {
            const auto cell = table->cellAt(0, c);
            empty = cell.firstCursorPosition() == cell.lastCursorPosition();
        }
        if (empty) // GitHub's tables need a header, even without text
            table->removeRows(0, 1);
        auto format = table->format();
        format.setBorder(0);
        format.setCellSpacing(0);
        format.setCellPadding(4);
        format.setTopMargin(4);
        format.setBottomMargin(8);
        table->setFormat(format);
    }
    for (auto block = doc->begin(); block.isValid(); block = block.next()) {
        QTextCursor cursor(block);
        if (cursor.currentTable())
            continue;
        const int level = block.blockFormat().headingLevel();
        QTextBlockFormat format;
        format.setLineHeight(120, QTextBlockFormat::ProportionalHeight);
        format.setTopMargin(level && block != doc->begin() ? 14 : 0);
        format.setBottomMargin(level ? 6 : block.textList() ? 3 : 8);
        cursor.mergeBlockFormat(format);
        if (level) {
            QTextCharFormat text;
            text.setFontPointSize(size * (level < 3 ? 1.3 : 1.15));
            text.setProperty(QTextFormat::FontSizeAdjustment, 0);
            cursor.select(QTextCursor::BlockUnderCursor);
            cursor.mergeCharFormat(text);
        }
    }
    view->moveCursor(QTextCursor::Start);
}

struct UpdateDialog::Data {
    UpdateDialog *p = nullptr;
    std::function<bool()> restart;
    Release release;
    Job *job = nullptr;
    QScopedPointer<QLockFile> lock;
    QLabel *title = nullptr, *text = nullptr;
    QTextBrowser *notes = nullptr;
    QProgressBar *bar = nullptr;
    QPushButton *page = nullptr, *close = nullptr, *action = nullptr;
    std::function<void()> onAction;

    // everything that is not mentioned is hidden
    auto show(const QString &title, const QString &text, const QString &action = QString(),
              const std::function<void()> &onAction = nullptr) -> void
    {
        this->title->setText(title);
        this->text->setText(text);
        this->text->setVisible(!text.isEmpty());
        this->action->setText(action);
        this->action->setVisible(!action.isEmpty());
        this->onAction = onAction;
        notes->hide();
        bar->hide();
        page->setVisible(!release.page.isEmpty());
        close->setText(job ? UpdateDialog::tr("Cancel") : UpdateDialog::tr("Close"));
        p->adjustSize();
    }
    auto run(const std::function<QString(Job&)> &work, const std::function<void(QString)> &done) -> void
    {
        job = new Job;
        job->work = work;
        job->report = [this] (int step, qint64 now, qint64 total, double rate) {
            QMetaObject::invokeMethod(p, [=] () {
                if (!job || job->canceled)
                    return;
                bar->setRange(0, step ? 0 : 1000);
                bar->setValue(total > 0 ? int(now * 1000 / total) : 0);
                text->setText(step ? UpdateDialog::tr("Checking and unpacking...")
                                   : UpdateDialog::tr("%1 of %2, %3/s").arg(Addons::sizeText(now), Addons::sizeText(total),
                                                                            Addons::sizeText(qint64(rate))));
            }, Qt::QueuedConnection);
        };
        QObject::connect(job, &QThread::finished, p, [this, done] () {
            const auto finished = job;
            job = nullptr;
            if (finished->canceled)
                lock.reset();
            else
                done(finished->error);
            finished->deleteLater();
        });
        job->start();
    }
    auto takeLock() -> bool
    {
        lock.reset(new QLockFile(appDir() % "/update.lock"_a));
        lock->setStaleLockTime(0);
        return lock->tryLock(0) || lock->error() != QLockFile::LockFailedError; // other errors are reported later
    }
    auto failed(const QString &title, const QString &error, const std::function<void()> &again) -> void
    {
        _Error("%%: %%", title, error);
        lock.reset();
        show(title, error, UpdateDialog::tr("Retry"), again);
    }
    auto showRelease() -> void
    {
        const auto now = currentVersion();
        lock.reset();
        if (release.version.normalized() <= now.normalized()) {
            show(UpdateDialog::tr("Bomi %1 is the newest version.").arg(versionText(now)), QString());
            return;
        }
        const auto title = UpdateDialog::tr("Bomi %1 is available").arg(versionText(release.version));
        const bool ok = release.url.startsWith("https://github.com/"_a) && release.size > 0 && release.sha256.size() == 64;
        if (ok)
            show(title, UpdateDialog::tr("You have %1. Download: %2").arg(versionText(now), Addons::sizeText(release.size)),
                 UpdateDialog::tr("Update and restart"), [this] () { install(); });
        else
            show(title, UpdateDialog::tr("You have %1. This release can't be installed from here, but you can get it on GitHub.")
                 .arg(versionText(now)));
        close->setText(UpdateDialog::tr("Later"));
        showNotes(notes, release.notes);
        notes->show();
        p->adjustSize();
    }
    auto install() -> void
    {
        const auto again = [this] () { install(); };
        const auto title = UpdateDialog::tr("Could not update");
        if (Addons::instance()->isBusy())
            return failed(title, UpdateDialog::tr("A download in Preferences > Downloads is still running. "
                                                  "Wait until it is finished, or pause it."), again);
        if (isRunningTwice())
            return failed(title, UpdateDialog::tr("Close all other Bomi windows first."), again);
        if (!takeLock())
            return failed(title, UpdateDialog::tr("Another Bomi window is updating right now."), again);
        const auto release = this->release;
        run([=] (Job &job) { return fetch(job, release); }, [=] (const QString &error) {
            if (!error.isEmpty())
                return failed(title, error, again);
            if (isRunningTwice())
                return failed(title, UpdateDialog::tr("Close all other Bomi windows first."), again);
            Swap swap;
            auto e = swap.run();
            if (e.isEmpty()) {
                _Info("Updated from %% to %%", versionText(currentVersion()), versionText(release.version));
                lock.reset();
                if (restart())
                    return;
                swap.undo();
                e = UpdateDialog::tr("The new version could not be started. Bomi was not changed.");
            }
            failed(title, e, again);
        });
        show(UpdateDialog::tr("Downloading Bomi %1").arg(versionText(release.version)), UpdateDialog::tr("Starting..."));
        bar->setRange(0, 1000);
        bar->setValue(0);
        bar->show();
        p->adjustSize();
    }
};

UpdateDialog::UpdateDialog(const std::function<bool()> &restart, QWidget *parent)
    : QDialog(parent), d(new Data)
{
    d->p = this;
    d->restart = restart;
    d->title = new QLabel;
    auto font = d->title->font();
    font.setPointSizeF(font.pointSizeF() * 1.3);
    d->title->setFont(font);
    d->text = new QLabel;
    d->text->setWordWrap(true);
    d->notes = new QTextBrowser;
    d->notes->setOpenExternalLinks(true);
    d->notes->setMinimumHeight(260);
    d->bar = new QProgressBar;
    d->bar->setTextVisible(false);
    d->page = new QPushButton(tr("Open on GitHub"));
    d->close = new QPushButton;
    d->action = new QPushButton;
    d->page->setAutoDefault(false);
    auto buttons = new QHBoxLayout;
    buttons->addWidget(d->page);
    buttons->addStretch();
    buttons->addWidget(d->close);
    buttons->addWidget(d->action);
    auto vbox = new QVBoxLayout(this);
    vbox->addWidget(d->title);
    vbox->addWidget(d->text);
    vbox->addWidget(d->notes, 1);
    vbox->addWidget(d->bar);
    vbox->addLayout(buttons);
    setMinimumWidth(480);
    connect(d->page, &QPushButton::clicked, this, [=] () { QDesktopServices::openUrl(QUrl(d->release.page)); });
    connect(d->close, &QPushButton::clicked, this, [=] () { reject(); });
    connect(d->action, &QPushButton::clicked, this, [=] () { const auto action = d->onAction; if (action) action(); });
    _SetWindowTitle(this, tr("Update"));
}

UpdateDialog::~UpdateDialog()
{
    if (d->job) {
        disconnect(d->job, nullptr, this, nullptr);
        d->job->canceled = true;
        if (d->job->wait(8000))
            delete d->job;
    }
    delete d;
}

auto UpdateDialog::reject() -> void
{
    if (d->job)
        d->job->canceled = true;
    QDialog::reject();
}

auto UpdateDialog::check() -> void
{
    if (d->job) // still running, or being canceled
        return;
    d->release = Release();
    if (!d->takeLock()) {
        d->failed(tr("Could not check for updates"), tr("Another Bomi window is updating right now."), [=] () { check(); });
        return;
    }
    auto release = QSharedPointer<Release>::create();
    d->run([=] (Job &job) { return findLatest(job, release.data()); }, [=] (const QString &error) {
        if (error.isEmpty()) {
            d->release = *release;
            d->showRelease();
        } else
            d->failed(tr("Could not check for updates"), error, [=] () { check(); });
    });
    d->show(tr("Checking for updates..."), QString());
}

auto UpdateDialog::cleanUp() -> void
{
    if (!QFileInfo::exists(workDir()))
        return;
    QLockFile lock(appDir() % "/update.lock"_a);
    lock.setStaleLockTime(0);
    if (lock.tryLock(0))
        QDir(workDir()).removeRecursively(); // what is still in use goes the next time
}
