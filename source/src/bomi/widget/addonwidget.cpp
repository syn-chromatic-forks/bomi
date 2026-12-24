#include "addonwidget.hpp"
#include "misc/addons.hpp"
#include "misc/apptheme.hpp"
#include "dialog/mbox.hpp"
#include <QDesktopServices>
#include <QFileDialog>
#include <QProgressBar>

namespace {
struct Row {
    QLabel *status = nullptr;
    QProgressBar *bar = nullptr;
    QPushButton *action = nullptr, *discard = nullptr;
};
}

struct AddonWidget::Data {
    QLineEdit *folder = nullptr;
    QLabel *folderNote = nullptr;
    QPushButton *change = nullptr, *reset = nullptr;
    Row rows[Addons::Count];
};

AddonWidget::AddonWidget(QWidget *parent)
    : QWidget(parent), d(new Data)
{
    auto addons = Addons::instance();
    auto layout = new QVBoxLayout(this);

    auto folderBox = new QGroupBox(tr("Download folder"));
    auto folderLayout = new QGridLayout(folderBox);
    d->folder = new QLineEdit;
    d->folder->setReadOnly(true);
    d->change = new QPushButton(tr("Change..."));
    auto open = new QPushButton(tr("Open"));
    d->folderNote = new QLabel;
    d->folderNote->setWordWrap(true);
    folderLayout->addWidget(d->folder, 0, 0);
    folderLayout->addWidget(d->change, 0, 1);
    folderLayout->addWidget(open, 0, 2);
    folderLayout->addWidget(d->folderNote, 1, 0, 1, 3);
    layout->addWidget(folderBox);

    auto box = new QGroupBox(tr("Frame generation"));
    auto grid = new QGridLayout(box);
    grid->setColumnStretch(0, 1);
    grid->setColumnMinimumWidth(2, 190);
    for (int i = 0; i < Addons::Count; ++i) {
        const auto id = static_cast<Addons::Id>(i);
        auto &row = d->rows[i];
        auto title = new QLabel("<b>"_a % Addons::name(id).toHtmlEscaped() % "</b><br><small>"_a
                                % Addons::description(id).toHtmlEscaped() % "</small>"_a);
        title->setWordWrap(true);
        row.status = new QLabel;
        row.status->setWordWrap(true);
        row.bar = new QProgressBar;
        row.bar->setTextVisible(false);
        row.bar->setMaximumHeight(8);
        row.bar->setRange(0, 1000);
        auto cell = new QVBoxLayout;
        cell->setSpacing(2);
        cell->addWidget(row.bar);
        cell->addWidget(row.status);
        row.action = new QPushButton;
        row.discard = new QPushButton(tr("Discard"));
        row.discard->setToolTip(tr("Delete the unfinished download"));
        auto buttons = new QVBoxLayout;
        buttons->setSpacing(2);
        buttons->addWidget(row.action);
        buttons->addWidget(row.discard);
        grid->addWidget(title, i, 0);
        grid->addWidget(new QLabel(Addons::sizeText(Addons::downloadSize(id))), i, 1);
        grid->addLayout(cell, i, 2);
        grid->addLayout(buttons, i, 3);
        connect(row.action, &QPushButton::clicked, this, [=] () {
            switch (addons->status(id).state) {
            case Addons::Installed:
                removeAddon(i);
                break;
            case Addons::Queued: case Addons::Downloading: case Addons::Checking: case Addons::Installing:
                addons->pause(id);
                break;
            case Addons::Moving:
                break;
            default:
                addons->download(id);
            }
        });
        connect(row.discard, &QPushButton::clicked, this, [=] () { addons->discard(id); });
    }
    layout->addWidget(box);
    layout->addStretch();

    connect(d->change, &QPushButton::clicked, this, [=] () { changeFolder(); });
    connect(open, &QPushButton::clicked, this, [=] () {
        const auto error = Addons::checkFolder(addons->folder());
        if (error.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(addons->folder()));
        else
            MBox::error(this, tr("Downloads"), error, {BBox::Ok});
    });
    connect(addons, &Addons::changed, this, [=] () { if (isVisible()) refresh(); });
    // also notices a drive that was plugged in or out
    auto timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [=] () { if (isVisible()) refresh(); });
    timer->start(2000);
    refresh();
}

AddonWidget::~AddonWidget()
{
    delete d;
}

auto AddonWidget::refresh() -> void
{
    const bool dark = AppTheme::isDark();
    auto addons = Addons::instance();
    const auto folder = QDir::toNativeSeparators(addons->folder());
    if (d->folder->text() != folder)
        d->folder->setText(folder);
    d->change->setEnabled(!addons->isBusy());
    const auto pending = addons->pendingFolder();
    if (!pending.isEmpty())
        d->folderNote->setText(tr("Changes to %1 when Bomi starts the next time.").arg(QDir::toNativeSeparators(pending)));
    else
        d->folderNote->setText(tr("Can be anywhere, also on another drive. TensorRT needs about 7 GB free while it installs."));

    for (int i = 0; i < Addons::Count; ++i) {
        auto &row = d->rows[i];
        const auto s = addons->status(static_cast<Addons::Id>(i));
        QString text, action = tr("Download"), color;
        bool bar = false, enabled = true;
        const auto amount = tr("%1 of %2").arg(Addons::sizeText(s.done), Addons::sizeText(s.total));
        switch (s.state) {
        case Addons::NotInstalled:
            text = tr("Not installed");
            break;
        case Addons::Queued:
            text = tr("Waiting");
            action = tr("Cancel");
            break;
        case Addons::Downloading: {
            text = amount;
            if (s.rate > 0) {
                const int left = int(qMin(1e6, (s.total - s.done) / s.rate));
                text += tr(", %1/s").arg(Addons::sizeText(s.rate));
                text += u"\n"_q % (left >= 60 ? tr("%1 min left").arg((left + 59) / 60) : tr("%1 s left").arg(left));
            }
            action = tr("Pause");
            bar = true;
            break;
        } case Addons::Checking:
            text = tr("Checking the download...");
            action = tr("Cancel");
            bar = true;
            break;
        case Addons::Installing:
            text = tr("Installing...");
            action = tr("Cancel");
            bar = true;
            break;
        case Addons::Paused:
            text = tr("Paused, %1").arg(amount);
            action = tr("Resume");
            bar = true;
            break;
        case Addons::Failed:
            text = s.error;
            action = tr("Retry");
            color = dark ? u"color: #ff7a66;"_q : u"color: #d0402b;"_q;
            break;
        case Addons::Installed:
            text = tr("Installed");
            action = tr("Remove");
            color = dark ? u"color: #7cc47f;"_q : u"color: #3f9142;"_q;
            break;
        case Addons::Moving:
            text = tr("Moving the files, %1").arg(amount);
            bar = true;
            enabled = false;
            break;
        }
        row.status->setText(text);
        if (row.status->styleSheet() != color)
            row.status->setStyleSheet(color);
        row.bar->setVisible(bar);
        // while installing there is no percentage
        row.bar->setRange(0, s.state == Addons::Installing ? 0 : 1000);
        row.bar->setValue(s.total > 0 ? int(s.done * 1000 / s.total) : 0);
        row.action->setText(action);
        row.action->setEnabled(enabled);
        row.discard->setVisible(s.state == Addons::Paused);
    }
}

auto AddonWidget::changeFolder() -> void
{
    auto addons = Addons::instance();
    const auto folder = QFileDialog::getExistingDirectory(this, tr("Download folder"), addons->folder());
    if (folder.isEmpty() || QDir::cleanPath(folder) == addons->folder())
        return;
    const auto error = Addons::checkFolder(folder);
    if (!error.isEmpty()) {
        MBox::error(this, tr("Download folder"), error, {BBox::Ok});
        return;
    }
    bool installed = false, move = false;
    for (int i = 0; i < Addons::Count; ++i)
        installed |= addons->isInstalled(static_cast<Addons::Id>(i));
    if (Addons::hasFiles(folder)) {
        if (MBox::ask(this, tr("Download folder"), tr("This folder already has Bomi downloads. Use them?\n"
                      "The files in the old folder stay where they are."), {BBox::Yes, BBox::Cancel}, BBox::Yes) != BBox::Yes)
            return;
    } else if (installed) {
        const auto answer = MBox::ask(this, tr("Download folder"), tr("Move the installed files to the new folder?\n"
                                      "With No, the new folder starts empty and the files stay where they are."),
                                      {BBox::Yes, BBox::No, BBox::Cancel}, BBox::Yes);
        if (answer != BBox::Yes && answer != BBox::No)
            return;
        move = answer == BBox::Yes;
    }
    if (!addons->setFolder(folder, move))
        MBox::info(this, tr("Download folder"), tr("Frame generation was used since Bomi started, so its files are in use.\n"
                   "The folder changes when Bomi starts the next time."), {BBox::Ok});
    refresh();
}

auto AddonWidget::removeAddon(int i) -> void
{
    auto addons = Addons::instance();
    const auto id = static_cast<Addons::Id>(i);
    auto text = tr("Delete %1 from the disk? You can download it again at any time.").arg(Addons::name(id));
    const auto others = addons->dependents(id);
    if (!others.isEmpty()) {
        QStringList names;
        for (auto other : others)
            names.push_back(Addons::name(other));
        text += u"\n\n"_q % tr("This also deletes: %1").arg(names.join(u", "_q));
    }
    if (id == Addons::TensorRt || id == Addons::Rife)
        text += u"\n"_q % tr("The TensorRT engines built for your videos are deleted too.");
    if (MBox::ask(this, tr("Downloads"), text, {BBox::Yes, BBox::No}, BBox::No) != BBox::Yes)
        return;
    const auto error = addons->remove(id);
    if (!error.isEmpty())
        MBox::warn(this, tr("Downloads"), error, {BBox::Ok});
    refresh();
}
