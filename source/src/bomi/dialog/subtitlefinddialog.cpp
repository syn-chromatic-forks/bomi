#include "subtitlefinddialog.hpp"
#include "mbox.hpp"
#include "player/mrl.hpp"
#include "misc/simplelistmodel.hpp"
#include "misc/objectstorage.hpp"
#include "subtitle/opensubtitlesfinder.hpp"
#include "misc/locale.hpp"
#include "ui_subtitlefinddialog.h"
#include <QFileDialog>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QSortFilterProxyModel>

enum CustomRole {
    FileIdRole = Qt::UserRole + 1,
    FileNameRole,
    LangCodeRole,
    PageRole
};

class SubtitleLinkModel
        : public SimpleListModel<SubtitleLink, QVector<SubtitleLink>> {
public:
    enum Column { Language, FileName, Date, ColumnCount };
    SubtitleLinkModel(QObject *parent = nullptr)
        : SimpleListModel(ColumnCount, parent) { }
    auto header(int column) const -> QString {
        switch (column) {
        case Language: return qApp->translate("SubtitleLinkModel", "Language");
        case FileName: return qApp->translate("SubtitleLinkModel", "File Name");
        case Date:     return qApp->translate("SubtitleLinkModel", "Date");
        default:       return QString();
        }
    }
    auto roleData(int row, int /*column*/, int role) const -> QVariant {
        if (role == FileIdRole)      return at(row).fileId;
        if (role == FileNameRole) return at(row).fileName;
        if (role == LangCodeRole) return at(row).langCode;
        if (role == PageRole)     return at(row).page;
        return QVariant();
    }
    auto displayData(int row, int column) const -> QVariant {
        switch (column) {
        case Language: return at(row).language;
        case FileName: return at(row).fileName;
        case Date:     return at(row).date;
        default:       return QVariant();
        }
    }
};

class LanguageFilterModel : public QSortFilterProxyModel {
public:
    auto filterAcceptsRow(int srow, const QModelIndex &) const -> bool final
    {
        auto m = static_cast<SubtitleLinkModel*>(sourceModel());
        return std::binary_search(langCodes.begin(), langCodes.end(), m->at(srow).langCode);
    }
    QStringList langCodes;
};

struct DownloadInfo {
    bool temp = false;
    QString fileName;
    QUrl page;
};

// the server has a few codes of its own, like pt-br: they need the server's name
SIA languageName(const QString &code, const QString &name) -> QString
{
    if (!name.isEmpty() && (code.size() > 3 || code == "at"_a || code == "ze"_a || code == "sx"_a))
        return name;
    const auto lang = Locale::isoToNativeName(code);
    if (!lang.isEmpty() && lang != code)
        return lang;
    return name.isEmpty() ? code : name;
}

struct SubtitleFindDialog::Data {
    SubtitleFindDialog *p = nullptr;
    Ui::SubtitleFindDialog ui;
    OpenSubtitlesFinder *finder = nullptr;
    SubtitleLinkModel model;
    LanguageFilterModel proxy;
    DownloadInfo download;
    QMap<QString, QString> languages; // code, name
    QString message;
    bool highlight = false;
    QTemporaryDir temp;
    QFileInfo mediaFile;
    struct {
        bool preserve;
        QString format, fallback;
    } options;
    ObjectStorage storage;
    Load load;

    auto addLanguages(const QStringList &codes) -> void
    {
        QSet<QString> known;
        bool all = true; // somebody who picked languages doesn't want the new ones too
        for (int i = 0; i < ui.language->count(); ++i) {
            known.insert(ui.language->data(i).toString());
            all &= ui.language->isChecked(i);
        }
        const auto size = known.size();
        for (auto &code : codes) {
            if (code.isEmpty() || known.contains(code))
                continue;
            known.insert(code);
            ui.language->addItem(languageName(code, languages[code]), code);
            ui.language->setChecked(ui.language->count() - 1, all);
        }
        if (size != known.size())
            ui.language->sortItems();
    }
    auto applyLanguages() -> void
    {
        proxy.langCodes.clear();
        for (auto &lang : ui.language->checkedData())
            proxy.langCodes.push_back(lang.toString());
        proxy.langCodes.sort();
        proxy.invalidate();
        const bool all = proxy.langCodes.size() == ui.language->count();
        finder->setLanguages(all ? QStringList() : proxy.langCodes);
    }
    auto updateState() -> void
    {
        const bool ok = finder->isAvailable();
        ui.open->setEnabled(ok);
        ui.find_file->setEnabled(ok);
        ui.find_info->setEnabled(ok);
        ui.find_name->setEnabled(ok);
        ui.language->setEnabled(ok);
        ui.get->setEnabled(ok);
        ui.view->setEnabled(ok);
        const bool busy = finder->state() & (OpenSubtitlesFinder::Finding | OpenSubtitlesFinder::Downloading);
        ui.prog->setVisible(busy);
        if (busy) {
            message.clear();
            highlight = false;
        }
        auto text = [&] () -> QString {
            switch (finder->state()) {
            case OpenSubtitlesFinder::Finding:
                return tr("Finding...");
            case OpenSubtitlesFinder::Downloading:
                return tr("Downloading...");
            case OpenSubtitlesFinder::Unavailable:
            case OpenSubtitlesFinder::Error:
                return finder->error();
            default:
                return message;
            }
        };
        ui.state->setText(text());
        ui.state->setStyleSheet(highlight && ok ? QString("color: "_a % accent()) : QString());
    }
    auto accent() const -> QString
    {
        const bool dark = p->palette().color(QPalette::Window).lightness() < 128;
        return dark ? u"#f0994a"_q : u"#b0560f"_q;
    }
    auto setMessage(const QString &text, bool important = false) -> void
    {
        message = text;
        highlight = important;
        updateState();
    }
    auto getNameToPreserve(const QString &subName) -> QString
    {
        Q_ASSERT(options.preserve);

        auto dir = mediaFile.dir();
        QTemporaryFile temp(dir.absoluteFilePath(u"XXXXXX"_q));
        if (!temp.open())
            dir = QDir(options.fallback);

        const QFileInfo remoteFile(subName);
        auto fileName = options.format;
        fileName.replace(u"%MEDIA_NAME%"_q, mediaFile.completeBaseName());
        fileName.replace(u"%SUBTITLE_NAME%"_q, remoteFile.completeBaseName());
        fileName.replace(u"%SUBTITLE_EXT%"_q, remoteFile.suffix());
        auto file = dir.absoluteFilePath(fileName);
        const QFileInfo info(file);
        if (info.exists()) {
            MBox mbox(p, MBox::Icon::Question, tr("Find Subtitle"),
                      tr("A file with the same name already exists. "
                         "Do you want overwrite it?"));
            mbox.addButton(tr("Overwrite"), BBox::AcceptRole);
            mbox.addButton(tr("Save as..."), BBox::ActionRole);
            mbox.addButton(BBox::Cancel);
            mbox.exec();
            switch (mbox.clickedRole()) {
            case BBox::ActionRole: {
                const QString suffix = '.'_q % info.suffix();
                const QString filter = tr("Subtitle Files")
                                       % " (*"_a % suffix % ')'_q;
                file = QFileDialog::getSaveFileName(p, tr("Save As..."), file, filter);
                if (file.isEmpty())
                    return QString();
                if (!file.endsWith(suffix))
                    file += suffix;
                file = _ToAbsFilePath(file);
            } case BBox::AcceptRole:
                break;
            default:
                return QString();
            }
        }
        return file;
    }
    auto showLimit(const QDateTime &renewal) -> void
    {
        QString text = tr("OpenSubtitles.com allows you no more downloads today.");
        if (renewal.isValid()) {
            const int min = qMax<qint64>(0, QDateTime::currentDateTime().secsTo(renewal) + 59) / 60;
            text += '\n'_q % tr("You get new ones at %1, in %2 h %3 min.")
                    .arg(QLocale().toString(renewal.time(), QLocale::ShortFormat)).arg(min / 60).arg(min % 60);
        }
        setMessage(tr("No downloads left today"), true);
        const auto page = download.page;
        MBox mbox(p, MBox::Icon::Information, tr("Find Subtitle"), text);
        if (page.isValid()) {
            const QString url = page.toString(QUrl::FullyEncoded).toHtmlEscaped();
            const QString link = "<a href=\""_a % url % "\" style=\"color: "_a % accent() % "\">"_a % url % "</a>"_a;
            mbox.setInformativeText(tr("You can still try to download this subtitle on their website:") % "<br>"_a % link);
        }
        mbox.addButton(BBox::Close);
        mbox.exec();
    }
    auto writeData(const DownloadInfo &info, const QByteArray &data) -> void
    {
        if (data.isEmpty() || info.fileName.isEmpty())
            return;
        QScopedPointer<QFile> file;
        if (info.temp) {
            auto tfile = new QTemporaryFile(temp.path() % "/XXXXXX_"_a % info.fileName);
            tfile->setAutoRemove(false);
            tfile->open();
            file.reset(tfile);
        } else {
            file.reset(new QFile(info.fileName));
            if (!file->open(QFile::WriteOnly | QFile::Truncate)) {
                MBox::error(p, tr("Find Subtitle"),
                               tr("Cannot write file!") % '\n'_q % file->fileName(),
                               { BBox::Ok });
                return;
            }
        }
        file->write(data);
        file->close();
        if (load)
            load(file->fileName());
    }
};

SubtitleFindDialog::SubtitleFindDialog(QWidget *parent)
: QDialog(parent), d(new Data) {
    d->p = this;
    d->ui.setupUi(this);

    d->proxy.setSourceModel(&d->model);
    d->proxy.setFilterKeyColumn(d->model.Language);
    d->proxy.setFilterRole(LangCodeRole);
    d->ui.view->setModel(&d->proxy);
    d->ui.view->header()->resizeSection(0, 100);
    d->ui.view->header()->resizeSection(1, 450);
    d->ui.view->header()->resizeSection(2, 150);
    d->finder = new OpenSubtitlesFinder;
    d->ui.open->set(PathButton::SingleFile, PathButton::Open);
    d->ui.prog->setRange(0, 0);
    d->ui.state->setWordWrap(true);
    d->ui.state->setTextFormat(Qt::PlainText);
    connect(d->ui.open, &PathButton::fileSelected,
            [this] (const QString &file) { if (!file.isEmpty()) find(file); });
    connect(d->ui.find_file, &QPushButton::clicked, this, [=] () {
        if (d->mediaFile.isFile())
            find(d->mediaFile.absoluteFilePath());
    });
    connect(d->ui.find_info, &QPushButton::clicked, this, [=] () {
        d->finder->find(d->ui.query->text(),
                        d->ui.season->value(), d->ui.episode->value());
    });
    connect(d->ui.find_name, &QPushButton::clicked,
            this, [=] () { d->finder->find(d->ui.tag->text()); });
    connect(d->ui.language, &CheckListWidget::checkedItemsChanged, [=] () {
        d->applyLanguages();
    });
    connect(d->ui.get, &QPushButton::clicked, [this] () {
        const auto index = d->ui.view->currentIndex();
        if (!index.isValid())
            return;
        DownloadInfo info;
        info.temp = !d->options.preserve;
        info.page = index.data(PageRole).toUrl();
        info.fileName = index.data(FileNameRole).toString();
        if (d->options.preserve) {
            info.fileName = d->getNameToPreserve(info.fileName);
            if (info.fileName.isEmpty())
                return;
        }
        if (d->finder->download(index.data(FileIdRole).toLongLong()))
            d->download = info;
    });
    connect(d->finder, &OpenSubtitlesFinder::stateChanged, this,
            [this] () { d->updateState(); });
    connect(d->finder, &OpenSubtitlesFinder::languagesFound, this,
            [this] (const QMap<QString, QString> &names) {
        d->languages = names;
        d->addLanguages(names.keys());
    });
    connect(d->finder, &OpenSubtitlesFinder::found, this,
            [this] (QVector<SubtitleLink> links, bool exact) {
        QStringList codes;
        for (auto &link : links) {
            link.language = languageName(link.langCode, d->languages[link.langCode]);
            codes.push_back(link.langCode);
        }
        d->addLanguages(codes);
        d->model.setList(links);
        d->applyLanguages();
        d->ui.view->setCurrentIndex(d->proxy.index(0, 0));
        if (links.isEmpty())
            d->setMessage(tr("Nothing found"));
        else if (exact)
            d->setMessage(tr("Found %1, made for this file").arg(links.size()));
        else
            d->setMessage(tr("Found %1 by name").arg(links.size()));
    });
    connect(d->finder, &OpenSubtitlesFinder::limitReached, this,
            [this] (const QDateTime &renewal) { d->showLimit(renewal); });
    connect(d->finder, &OpenSubtitlesFinder::downloaded, this,
            [this] (const QByteArray &data, int remaining) {
        if (remaining >= 0)
            d->setMessage(tr("Downloaded. OpenSubtitles.com allows you %1 more today").arg(remaining), true);
        else
            d->setMessage(tr("Downloaded"), true);
        d->writeData(d->download, data);
    });
    d->updateState();

    _SetWindowTitle(this, tr("Find Subtitle from OpenSubtitles.com"));
    d->storage.setObject(this, u"subtitle_find_dialog"_q);
    d->storage.add("languages", [=] () { return d->ui.language->toVariant(CheckListData); },
                   [=] (auto &var) { d->ui.language->setFromVariant(var, CheckListData); });
    d->storage.restore();
    for (int i = 0; i < d->ui.language->count(); ++i) {
        auto item = d->ui.language->item(i);
        item->setText(languageName(d->ui.language->data(i).toString(), item->text()));
    }
    d->ui.language->setHeaderCheckBox(d->ui.languageCheckBox);
    d->applyLanguages();
    d->ui.view->setSortingEnabled(true);
}

SubtitleFindDialog::~SubtitleFindDialog() {
    d->storage.save();
    delete d->finder;
    delete d;
}

auto SubtitleFindDialog::setOptions(bool preserve, const QString &format,
                                    const QString &fb) -> void
{
    d->options.preserve = preserve;
    d->options.format = format;
    d->options.fallback = fb;
}

auto SubtitleFindDialog::find(const Mrl &mrl) -> void
{
    if (!mrl.isLocalFile()) { // nothing to find it by, but it can still be searched by its title
        d->mediaFile = QFileInfo();
        d->ui.fileName->clear();
        return;
    }
    d->mediaFile = QFileInfo(mrl.toLocalFile());
    d->ui.fileName->setText(d->mediaFile.fileName());
    d->ui.tag->setText(d->mediaFile.completeBaseName());
    if (d->finder->isAvailable() && !d->finder->find(mrl))
        MBox::warn(this, tr("Find Subtitle"),
                   tr("Cannot find subtitles for %1.").arg(mrl.displayName()),
                   { BBox::Ok });
}

auto SubtitleFindDialog::setLoadFunc(Load &&load) -> void
{
    d->load = std::move(load);
}
