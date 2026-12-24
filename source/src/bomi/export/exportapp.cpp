#include "exporter.hpp"
#include "audio/equalizerstate.hpp"
#include "dialog/exportdialog.hpp"
#include "misc/apptheme.hpp"
#include "pref/pref.hpp"
#include "video/videocolor.hpp"
#include "widget/addonwidget.hpp"
#include <QPointer>
#include <QProcess>

// bomi-export.exe: the export window without the player. Reads the player's settings, but never writes them.
auto exportWindowMain(const QString &file) -> int
{
    Pref pref;
    pref.initialize();
    pref.load();
    AppTheme::setMode(pref.app_theme());
    EqualizerState eq;
    QPointer<QDialog> downloads;
    ExportDialog *dialog = nullptr;

    ExportDialog::Player player;
    player.setBusy = [] (bool) { };
    player.play = [] (const QString &path)
        { QProcess::startDetached(QCoreApplication::applicationFilePath(), { QDir::toNativeSeparators(path) }); };
    player.openDownloads = [&] () {
        if (!downloads) {
            downloads = new QDialog(dialog);
            auto layout = new QVBoxLayout(downloads);
            layout->addWidget(new AddonWidget);
            _SetWindowTitle(downloads, ExportDialog::tr("Downloads"));
        }
        downloads->show();
        downloads->raise();
    };
    player.open = [&] (const QString &path) { dialog->setSource(path, 0, 0, VideoColor(), pref); };

    dialog = new ExportDialog(&eq, player);
    QObject::connect(dialog, &QDialog::finished, qApp, &QCoreApplication::quit);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
    if (!file.isEmpty())
        QTimer::singleShot(0, dialog, [&] () { player.open(file); });
    const int result = qApp->exec();
    delete dialog; // ends its processes and removes the temporary files
    return result;
}
