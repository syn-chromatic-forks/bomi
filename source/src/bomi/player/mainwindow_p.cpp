#include "mainwindow_p.hpp"
#include "skin.hpp"
#include "app.hpp"
#include <QScreen>
#include "misc/trayicon.hpp"
#include "misc/stepactionpair.hpp"
#include "tmp/algorithm.hpp"
#include "video/kernel3x3.hpp"
#include "video/deintoption.hpp"
#include "video/videoformat.hpp"
#include "video/videopreview.hpp"
#include "audio/audionormalizeroption.hpp"
#include "subtitle/subtitleviewer.hpp"
#include "subtitle/subtitlemodel.hpp"
#include "subtitle/subtitle_parser.hpp"
#include "dialog/mbox.hpp"
#include "dialog/openmediafolderdialog.hpp"
#include "dialog/subtitlefinddialog.hpp"
#include "dialog/encoderdialog.hpp"
#include "avinfoobject.hpp"
#include "misc/smbauth.hpp"
#include "misc/filenamegenerator.hpp"
#include <QSessionManager>
#include <QProcess>
#include "os/gpuinfo.hpp"
#include "misc/addons.hpp"
#include "dialog/updatedialog.hpp"
#include "dialog/exportdialog.hpp"
#include "misc/apptheme.hpp"
#include "pref/prefdialog.hpp"
#include <QScreen>

auto MainWindow::Data::restoreState() -> void
{
    playlist.setVisible(as.playlist_visible);
    playlist.setRepeat(as.playlist_repeat, as.playlist_repeat_one);
    e.setLoopFile(playlist.repeatOne() || (playlist.repeat() && playlist.rows() == 1));
    playlist.setShuffled(as.playlist_shuffled);
    playlist.setList(recent.lastPlaylist());
    const bool loadLast = pref.load_last() || qEnvironmentVariableIsSet("BOMI_RESTART_LOAD_LAST");
    qunsetenv("BOMI_RESTART_LOAD_LAST"); // not for programs started from here
    if (loadLast && !recent.lastMrl().isEmpty()) {
        load(recent.lastMrl(), false);
        setOpen(recent.lastMrl());
    }
    updateRecentActions(recent.openList());
    history.setVisible(as.history_visible);

    auto &tool = menu(u"tool"_q);
    auto &pl = tool(u"playlist"_q);
    pl[u"shuffle"_q]->setChecked(as.playlist_shuffled);
    pl[u"repeat"_q]->setChecked(playlist.repeat());
    pl[u"repeat-one"_q]->setChecked(playlist.repeatOne());
    tool[u"auto-exit"_q]->setChecked(as.auto_exit);
    const auto mo = as.metaObject();
    for (int i = mo->propertyOffset(); i < mo->propertyCount(); ++i) {
        const auto p = mo->property(i);
        if (p.hasNotifySignal())
            p.notifySignal().invoke(&as, QGenericArgument(p.typeName(),
                                                          p.read(&as).constData()));
    }

    as.state.set_video_tracks(StreamList(StreamVideo));
    as.state.set_audio_tracks(StreamList(StreamAudio));
    as.state.set_sub_tracks(StreamList(StreamSubtitle));
    as.state.set_sub_tracks_inclusive(StreamList(StreamInclusiveSubtitle));
    e.restore(&as.state);
}

auto MainWindow::Data::initContextMenu() -> void
{
    auto addContextMenu = [this] (Menu &menu) { contextMenu.addMenu(&menu); };
    addContextMenu(menu(u"open"_q));
    contextMenu.addSeparator();
    addContextMenu(menu(u"play"_q));
    addContextMenu(menu(u"video"_q));
    addContextMenu(menu(u"audio"_q));
    addContextMenu(menu(u"subtitle"_q));
    contextMenu.addSeparator();
    addContextMenu(menu(u"tool"_q));
    addContextMenu(menu(u"window"_q));
    contextMenu.addSeparator();
    contextMenu.addAction(menu(u"video"_q)[u"export"_q]);
    contextMenu.addAction(menu[u"pref"_q]);
    contextMenu.addAction(menu[u"plain"_q]);
    contextMenu.addAction(menu(u"help"_q)[u"update"_q]);
    contextMenu.addAction(menu(u"help"_q)[u"about"_q]);
    contextMenu.addAction(menu[u"exit"_q]);
#ifdef Q_OS_MAC
////    qt_macOS::set_dock_menu(&menu);
    QMenuBar *mb = cApp.globalMenuBar();
    qDeleteAll(mb->actions());
    auto addMenuBar = [=] (Menu &menu)
        {mb->addMenu(menu.copied(mb));};
    addMenuBar(menu(u"open"_q));
    addMenuBar(menu(u"play"_q));
    addMenuBar(menu(u"video"_q));
    addMenuBar(menu(u"audio"_q));
    addMenuBar(menu(u"subtitle"_q));
    addMenuBar(menu(u"tool"_q));
    addMenuBar(menu(u"window"_q));
    addMenuBar(menu(u"help"_q));
#endif
}

auto MainWindow::Data::initTray() -> void
{
    if (!TrayIcon::isAvailable())
        return;
    tray = new TrayIcon(cApp.defaultIcon(), p);
    tray->setVisible(pref.enable_system_tray());
    connect(tray, &TrayIcon::activated, p, [=] (auto reason) {
        if (reason == TrayIcon::Trigger)
            p->setVisible(!p->isVisible());
        else if (reason == TrayIcon::Context)
            contextMenu.exec(QCursor::pos());
        else if (reason == TrayIcon::Show)
            p->setVisible(true);
        else if (reason == TrayIcon::Quit)
            p->exit();
    });
}

auto MainWindow::Data::plugEngine() -> void
{
    connect(&e, &PlayEngine::mrlChanged, p, [=] (const Mrl &mrl) {
        ab.stop(); // the times belong to the file before
        ab.setA(-1);
        ab.setB(-1);
        updateMrl(mrl);
    });
    connect(&e, &PlayEngine::stateChanged, p, [this] (PlayEngine::State state) {
        stateChanging = true;
        if (state == PlayEngine::Error) {
            waiter.stop();
            showMessageBox(tr("Error!\nCannot open the media."));
        }
        if (state != PlayEngine::Paused)
            pausedByHiding = false;
#ifdef Q_OS_WIN
        auto prog = taskbar.progress();
        switch (state) {
        case PlayEngine::Error:
            prog->setRange(0, 1);
            prog->setValue(1);
        case PlayEngine::Stopped:
            prog->stop();
            break;
        case PlayEngine::Paused:
            prog->setPaused(true);
            break;
        default:
            prog->setRange(e.begin(), e.end());
            prog->setValue(e.time());
            prog->resume();
            break;
        }
#endif
        const auto playing = e.isPlaying();
        const auto running = e.isRunning();
        menu(u"video"_q)(u"track"_q).setEnabled(running);
        menu(u"audio"_q)(u"track"_q).setEnabled(running);
        menu(u"subtitle"_q)(u"track"_q).setEnabled(running);
        menu(u"video"_q)(u"aspect"_q)[u"increase"_q]->setEnabled(running);
        menu(u"video"_q)(u"aspect"_q)[u"decrease"_q]->setEnabled(running);
        OS::setScreensaverEnabled(!pref.disable_screensaver() || !playing);
        updateStaysOnTop();
        stateChanging = false;
    });
    connect(&e, &PlayEngine::waitingChanged, p, [=] (auto waiting) {
        if (waiting) { waiter.start(); }
        else { waiter.stop(); this->showMessageBox(QString()); }
#ifdef Q_OS_WIN
        auto prog = taskbar.progress();
        switch (waiting) {
        case PlayEngine::Loading:
        case PlayEngine::Buffering:
            prog->setRange(0, 0);
            prog->resume();
            break;
        default:
            if (prog->maximum() == 0) {
                prog->setRange(e.begin(), e.end());
                prog->setValue(e.time());
                prog->resume();
            }
        }
#endif
    });
#ifdef Q_OS_WIN
    connect(&e, &PlayEngine::beginChanged, p, [=] () {
        taskbar.progress()->setRange(e.begin(), e.end());
    });
    connect(&e, &PlayEngine::endChanged, p, [=] () {
        taskbar.progress()->setRange(e.begin(), e.end());
    });
#endif
    connect(&e, &PlayEngine::tick, p, [=] (int time) {
        if (ab.check(time)) e.seek(ab.a());
#ifdef Q_OS_WIN
        taskbar.progress()->setValue(time);
#endif
    });
    connect(&e, &PlayEngine::beginSyncMrlState, p, [=] () { noMessage = true; });
    connect(&e, &PlayEngine::endSyncMrlState, p, [=] () {
        noMessage = false; const auto recorded = e.params()->resume_position() > 0;
        menu(u"play"_q)(u"seek"_q)[u"record"_q]->setEnabled(recorded);
    });
    connect(Addons::instance(), &Addons::installed, p, [=] (int id)
        { showMessage(Addons::name(static_cast<Addons::Id>(id)), tr("Installed")); });
    connect(Addons::instance(), &Addons::failed, p, [=] (int id)
        { showMessage(tr("Download failed"), Addons::instance()->statusText(static_cast<Addons::Id>(id))); });
    connect(&e, &PlayEngine::started, p, [=] (const Mrl &mrl) {
        setOpen(mrl);
        queueNext();
        if (encoder && !encoder->isBusy())
            encoder->hide();
    });
    connect(&e, &PlayEngine::finished, p, [=] (const Mrl &/*mrl*/, bool eof) {
        if (!eof) return;
        const auto next = playlist.checkNextMrl();
        if (!next.isEmpty()) load(next, true, !pref.resume_ignore_in_playlist());
    });

    connect(e.media(), &MediaObject::nameChanged, p, [=] () { updateTitle(); });

    connect(e.video()->output(), &VideoFormatObject::sizeChanged, p, [=] (const QSize &s)
        { if (pref.fit_to_video() && !s.isEmpty()) setVideoSize(s); });
    connect(&e, &PlayEngine::videoScreenRectChanged, [=] (const QRectF &r) {
        if (r.isEmpty())
            return;
        const auto num = [] (qreal n) { return _N(qRound(n)); };
        const auto w = num(r.width()), h = num(r.height());
        const auto forced = pref.osd_theme().message.show_on_resized;
        showMessage(w % u'×'_q % h, &forced);
    });
    connect(&e, &PlayEngine::volumeChanged,
            p, [=] () { if (pref.auto_unmute()) e.setAudioMuted(false); });
}

auto MainWindow::Data::initItems() -> void
{
    recent.setUpdateFunc([=] (auto &list) { this->updateRecentActions(list); });
    connect(&history, &HistoryModel::playRequested,
            p, [this] (const Mrl &mrl) { openMrl(mrl); });
    connect(&playlist, &PlaylistModel::playRequested,
            p, [this] (int row) { openMrl(playlist.at(row)); });
    // repeating one file or a one-item playlist: let mpv loop the file itself (no reload, no black frame)
    auto updateLoop = [this] ()
        { e.setLoopFile(playlist.repeatOne() || (playlist.repeat() && playlist.rows() == 1)); };
    connect(&playlist, &PlaylistModel::repeatChanged, p, updateLoop);
    connect(&playlist, &PlaylistModel::countChanged, p, updateLoop);
    connect(&playlist, &PlaylistModel::repeatChanged, p, [this] () { queueNext(); });
    connect(&playlist, &PlaylistModel::countChanged, p, [this] () { queueNext(); });
    connect(&playlist, &PlaylistModel::shuffledChanged, p, [this] () { queueNext(); });

    hider.setSingleShot(true);
    connect(&hider, &QTimer::timeout, p, [this] () { setCursorVisible(false); });

    waiter.setInterval(500);
    waiter.setSingleShot(true);
    connect(&waiter, &QTimer::timeout, p, [=] () { updateWaitingMessage(); });

    mouse = WindowObject::getMouse();
    connect(mouse, &MouseObject::hidingCursorBlockedChanged, p, [=] (bool b) {
        if (b) {
            hider.stop();
            setCursorVisible(true);
        } else {
            if (hidingCursorPended)
                readyToHideCursor();
            else
                cancelToHideCursor();
        }
    });

#ifdef Q_OS_WIN
    dialogWorkaround.setSingleShot(true);
    dialogWorkaround.setInterval(1);
    connect(&dialogWorkaround, &QTimer::timeout, p, [=] () {
        if (adapter && adapter->isAlwaysOnTop()) {
            adapter->setAlwaysOnTop(false);
            adapter->setAlwaysOnTop(true);
        }
    });
#endif
}

auto MainWindow::Data::updateWaitingMessage() -> void
{
    QString message;
    if (e.isWaiting())
        message = tr("%1 ...\nPlease wait for a while.").arg(e.waitingText());
    showMessageBox(message);
}

auto MainWindow::Data::openWith(const OpenMediaInfo &mode,
                                const QList<Mrl> &mrls, const QString &sub) -> void
{
    if (mrls.isEmpty())
        return;
    const auto mrl = mrls.first();
    auto checkAndPlay = [&] (const Mrl &mrl) {
        if (mrl != e.mrl())
            return false;
        if (!e.isPlaying())
            load(mrl, true, true, sub);
        return true;
    };
    if (!checkAndPlay(mrl)) {
        Playlist pl;
        if (mrl.isCueTrack())
            pl.load(mrl.cueSheet());

        switch (mode.behavior) {
        case OpenMediaBehavior::Append:
            pl.append(mrls);
            break;
        case OpenMediaBehavior::ClearAndAppend:
            playlist.clear();
            pl.append(mrls);
            break;
        case OpenMediaBehavior::NewPlaylist:
            playlist.clear();
            pl += generatePlaylist(mrl);
            break;
        }
        auto list = playlist.list();
        for (auto mrl : pl) {
            if (!list.contains(mrl))
                list.append(mrl);
        }
        playlist.setList(list);
        load(mrl, mode.start_playback, true, sub);
        if (!mrl.isDvd())
            recent.stack(mrl);
    }
    if (!p->isVisible())
        p->show();
}

auto MainWindow::Data::setVideoSize(const QSize &video) -> void
{
    if (p->isFullScreen() || p->adapter()->state() == Qt::WindowMaximized)
        return;
    if (p->rootObject()->width() != p->width())
        p->rootObject()->setWidth(p->width());
    if (p->rootObject()->height() != p->height())
        p->rootObject()->setHeight(p->height());
    // patched by Handrake
    const QSizeF vs(e.screen()->width(), e.screen()->height());
    const QSize size = (p->size() - vs.toSize() + video);
    if (size == p->size())
        return;
    const auto s = p->screen()->availableGeometry().adjusted(0, 0, 1, 1);
    const auto g = p->screen()->geometry().adjusted(0, 0, 1, 1);
    const auto m = adapter->frameMargins();
    auto pos = p->position();
    const auto prev = pos + QPoint(p->width() + m.right(), p->height() + m.bottom());
    const auto br = pos + QPoint(size.width() + m.right(), size.height() + m.bottom());
    p->resize(size);
    auto in = [] (int min, int v, int max) { return min < v && v < max; };
    if (prev.x() == s.right() || in(prev.x(), s.right(), br.x()))
        pos.rx() = qMax(s.left(), s.right() - m.right() - size.width());
    else if (prev.x() == g.right() || in(prev.x(), g.right(), br.x()))
        pos.rx() = qMax(g.left(), g.right() - m.right() - size.width());
    if (prev.y() == s.bottom() || in(prev.y(), s.bottom(), br.y()))
        pos.ry() = qMax(s.top(), s.bottom() - m.bottom() - size.height());
    else if (prev.y() == g.bottom() || in(prev.y(), g.bottom(), br.y()))
        pos.ry() = qMax(g.top(), g.bottom() - m.bottom() - size.height());
    if (pos != p->position())
        p->setPosition(pos);
}

auto MainWindow::Data::trigger(QAction *action) -> void
{
    if (!action)
        return;
    if (top->isVisible()) {
        if (unblockedActions.isEmpty()) {
            // allow only next actions when top level item shown
            unblockedActions += menu(u"window"_q).actions();
            tmp::sort(unblockedActions);
        }
        if (!tmp::contains_binary(unblockedActions, action))
            return;
    }
    action->trigger();
}

auto MainWindow::Data::setCursorVisible(bool visible) -> void
{
    if (visible && p->cursor().shape() == Qt::BlankCursor)
        p->unsetCursor();
    else if (!visible && p->cursor().shape() != Qt::BlankCursor)
        p->setCursor(Qt::BlankCursor);
    mouse->updateCursor(p->cursor().shape());
    emit p->cursorChanged(p->cursor());
}

auto MainWindow::Data::readyToHideCursor() -> void
{
    if (pref.hide_cursor()
            && (p->isFullScreen() || !pref.hide_cursor_fs_only())) {
        if (mouse->isHidingCursorBlocked())
            hidingCursorPended = true;
        else
            hider.start(pref.hide_cursor_delay_sec() * 1000);
    } else
        cancelToHideCursor();
}

auto MainWindow::Data::cancelToHideCursor() -> void
{
    hidingCursorPended = false;
    hider.stop();
    setCursorVisible(true);
}

auto MainWindow::Data::commitData() -> void
{
    static bool first = true;
    if (first) {
        recent.setLastPlaylist(playlist.list());
        recent.setLastMrl(e.mrl());
        e.shutdown();
        as.updateWindowGeometry(p);
        as.playlist_visible = playlist.isVisible();
        as.playlist_shuffled = playlist.isShuffled();
        as.playlist_repeat = playlist.repeat();
        as.playlist_repeat_one = playlist.repeatOne();
        as.history_visible = history.isVisible();
        as.state.copyFrom(e.params());
        as.save();
        e.waitUntilTerminated();
        cApp.processEvents();
        first = false;
    }
}

auto MainWindow::Data::showTimeLine() -> void
{
    if (player && pref.osd_theme().timeline.show_on_seeking)
        QMetaObject::invokeMethod(player, "showTimeLine");
}

auto MainWindow::Data::showMessageBox(const QVariant &msg) -> void
{
    if (player)
        QMetaObject::invokeMethod(player, "showMessageBox", Q_ARG(QVariant, msg));
}

auto MainWindow::Data::showOSD(const QVariant &msg) -> void
{
    if (player)
        QMetaObject::invokeMethod(player, "showOSD", Q_ARG(QVariant, msg));
}

auto MainWindow::Data::screenSize() const -> QSize
{
    return p->screen()->availableVirtualSize();
}

auto MainWindow::Data::openDir(const QString &dir) -> void
{
    auto dlg = dialog<OpenMediaFolderDialog>();
    dlg->setFolder(dir);
    if (dlg->exec()) {
        const auto list = dlg->playlist();
        if (!list.isEmpty()) {
            playlist.setList(list);
            load(list.first());
            recent.stack(list.first());
        }
    }
}

auto MainWindow::Data::openMrl(const Mrl &mrl) -> void
{
    if (mrl == e.mrl()) {
        if (!e.isRunning())
            load(mrl);
    } else {
        if (playlist.rowOf(mrl) < 0)
            playlist.setList(generatePlaylist(mrl));
        load(mrl);
        if (!mrl.isDvd())
            recent.stack(mrl);
    }
}

auto MainWindow::Data::openMimeData(const QMimeData *md) -> void
{
    auto urls = md->urls();
    if (md->hasText()) {
        const auto lines = md->text().split(QRegEx(uR"([\n\r]+)"_q), QString::SkipEmptyParts);
        for (auto &line : lines) {
            QUrl url(line.trimmed());
            if (!url.scheme().isEmpty() && url.isValid() && !urls.contains(url))
                urls.push_back(url);
        }
    }
    Playlist playlist;
    QStringList subList;

    auto addPlaylist = [&] (const QUrl &url, const QString &suffix) -> bool {
        if (!url.isLocalFile() && _IsSuffixOf(PlaylistExt, suffix)) { // streams use these too (HLS)
            playlist.append(url);
            return true;
        }
        if (_IsSuffixOf(PlaylistExt, suffix)) {
            Playlist list;
            list.load(url);
            playlist += list;
            return true;
        }
        if (!_IsSuffixOf(VideoExt, suffix) && !_IsSuffixOf(AudioExt, suffix))
            return false;
        playlist.append(url);
        return true;
    };

    for (auto &url : urls) {
        if (url.isLocalFile()) {
            const QFileInfo fileInfo(url.toLocalFile());
            if (!fileInfo.exists())
                continue;
            auto path = fileInfo.absoluteFilePath();
            if (fileInfo.isFile()) {
                const auto suffix = fileInfo.suffix();
                if (!addPlaylist(url, suffix) && _IsSuffixOf(SubtitleExt, suffix))
                    subList << path;
            } else if (fileInfo.isDir()) {
                if (!fileInfo.fileName().compare("VIDEO_TS"_a, Qt::CaseInsensitive)
                        && !QDir(path).entryList(QStringList(u"*.ifo"_q), QDir::Files).isEmpty()) {
                    as.dvd_device = path;
                    openMrl(Mrl::fromDisc(u"dvdnav"_q, as.dvd_device, -1, true));
                } else
                    openDir(path);
                return;
            }
        } else
            addPlaylist(url, QFileInfo(url.path()).suffix().toLower());
    }
    if (!playlist.isEmpty()) {
        openWith(pref.open_media_by_drag_and_drop(), playlist);
    } else if (!subList.isEmpty())
        e.addSubtitleFiles(subList, pref.sub_enc());
}

auto MainWindow::Data::generatePlaylist(const Mrl &mrl) const -> Playlist
{
    if (mrl.isCueTrack())
        { Playlist list;  list.load(mrl.cueSheet()); return list; }
    if (!mrl.isLocalFile() || !pref.enable_generate_playlist())
        return Playlist(mrl);

    Playlist list;
    const auto mode = pref.generate_playlist();
    const QFileInfo file(mrl.toLocalFile());
    const QDir dir = file.dir();
    const auto filter = _ToNameFilter(pref.exclude_images() ? VideoExt | AudioExt : MediaExt);
    if (mode == GeneratePlaylist::Folder) {
        const auto files = dir.entryList(filter, QDir::Files, QDir::Name);
        for (int i=0; i<files.size(); ++i)
            list.push_back(dir.absoluteFilePath(files[i]));
    } else {
        const auto files = dir.entryInfoList(filter, QDir::Files, QDir::Name);
        const auto fileName = file.fileName();
        bool prefix = false, suffix = false;
        auto it = files.cbegin();
        for(; it != files.cend(); ++it) {
            static QRegEx rxs(uR"((\D*)\d+(.*))"_q);
            const auto ms = rxs.match(fileName);
            if (!ms.hasMatch())
                continue;
            static QRegEx rxt(uR"((\D*)\d+(.*))"_q);
            const auto mt = rxt.match(it->fileName());
            if (!mt.hasMatch())
                continue;
            if (!prefix && !suffix) {
                if (ms.capturedRef(1) == mt.capturedRef(1))
                    prefix = true;
                else if (ms.capturedRef(2) == mt.capturedRef(2))
                    suffix = true;
                else
                    continue;
            } else if (prefix) {
                if (ms.capturedRef(1) != mt.capturedRef(1))
                    continue;
            } else if (suffix) {
                if (ms.capturedRef(2) != mt.capturedRef(2))
                    continue;
            }
            list.append(it->absoluteFilePath());
        }
    }

    if (list.size()) {
        list.sort();
        return list;
    } else {
        return Playlist(mrl);
    }
}

auto MainWindow::Data::showMessage(const QString &msg, const bool *force) -> void
{
    if (noMessage)
        return;
    if (force) {
        if (!*force)
            return;
    } else if (!pref.osd_theme().message.show_on_action)
        return;
    if (p->m_sgInit)
        showOSD(msg);
}


static const char *const s_upscalerNames[] = {
    QT_TR_NOOP("Off"),
    QT_TR_NOOP("Sharp (Lanczos + CAS)"),
    QT_TR_NOOP("Smooth (EWA Lanczos)"),
    QT_TR_NOOP("Strong (EWA Lanczos + strong CAS)"),
    QT_TR_NOOP("FSR 1 (AMD FidelityFX)"),
    QT_TR_NOOP("FSRCNNX x2 Fast (live action)"),
    QT_TR_NOOP("FSRCNNX x2 HQ (live action, heavy)"),
    QT_TR_NOOP("Anime4K A Fast (1080p anime)"),
    QT_TR_NOOP("Anime4K A HQ (1080p anime, heavy)"),
    QT_TR_NOOP("Anime4K B Fast (720p / soft anime)"),
    QT_TR_NOOP("Anime4K B HQ (720p / soft anime, heavy)"),
    QT_TR_NOOP("Anime4K C Fast (480p anime)"),
    QT_TR_NOOP("Anime4K C HQ (480p anime, heavy)"),
    QT_TR_NOOP("RTX Video Super Resolution (NVIDIA)"),
};
static constexpr int UpscalerCount = 14;

auto MainWindow::Data::setUpscaler(int mode, bool save) -> void
{
    mode = qBound(0, mode, UpscalerCount - 1);
    e.setUpscaler(mode);
    static const char *const ids[] = {"off", "sharp", "smooth", "strong", "fsr", "fsrcnnx-fast", "fsrcnnx-hq", "a4k-a-fast", "a4k-a-hq", "a4k-b-fast", "a4k-b-hq", "a4k-c-fast", "a4k-c-hq", "rtx-vsr"};
    menu(u"video"_q)(u"upscaler"_q)[QString::fromLatin1(ids[mode])]->setChecked(true);
    if (save) {
        pref.setProperty("video_upscaler", mode);
        pref.save();
        showMessage(tr("Upscaler"), qApp->translate("MainWindow", s_upscalerNames[mode]));
    }
}

static const double s_renderScales[] = {1.0, 1.5, 2.0, 3.0, 4.0};

auto MainWindow::Data::setRenderScale(int index, bool save) -> void
{
    index = qBound(0, index, 4);
    renderScaleIndex = index;
    e.setRenderScale(s_renderScales[index]);
    static const char *const ids[] = {"rs-100", "rs-150", "rs-200", "rs-300", "rs-400"};
    menu(u"video"_q)(u"upscaler"_q)[QString::fromLatin1(ids[index])]->setChecked(true);
    if (save) {
        pref.setProperty("video_render_scale", index);
        pref.save();
        showMessage(tr("Render Scale"), QString::number(s_renderScales[index]) % u"x"_q);
    }
}

auto MainWindow::Data::setUpscalerStats(bool on, bool save) -> void
{
    upscalerStats = on;
    e.setGpuTiming(on);
    menu(u"video"_q)(u"upscaler"_q)[u"stats"_q]->setChecked(on);
    if (on) {
        upscalerStatsTimer.start();
        showUpscalerStats();
    } else {
        upscalerStatsTimer.stop();
        if (save)
            showMessage(tr("Upscaler Stats"), false);
    }
    if (save) {
        pref.setProperty("video_upscaler_stats", on);
        pref.save();
    }
}

static const char *const s_decoderIds[] = {"dec-auto", "dec-dxva2", "dec-d3d11", "dec-nvdec"};
static const char *const s_renderIds[] = {"render-auto", "render-saving", "render-perf"};

auto MainWindow::Data::syncGpuMenu() -> void
{
    auto &gpu = menu(u"video"_q)(u"gpu"_q);
    if (!e.isHwAccEnabled())
        gpu[u"dec-cpu"_q]->setChecked(true);
    else
        gpu[QString::fromLatin1(s_decoderIds[qBound(0, e.decoder(), 3)])]->setChecked(true);
    gpu[QString::fromLatin1(s_renderIds[qBound(0, Gpu::renderPreference(), 2)])]->setChecked(true);
}

auto MainWindow::Data::setDecoderMode(int mode, bool save) -> void
{
    mode = qBound(-1, mode, 3);
    e.setHwAccEnabled(mode >= 0);
    if (mode >= 0)
        e.setDecoder(mode);
    syncGpuMenu();
    if (save) {
        pref.setProperty("enable_hwaccel", mode >= 0);
        if (mode >= 0)
            pref.setProperty("video_decoder", mode);
        pref.save();
        static const char *const names[] = {
            QT_TR_NOOP("CPU"), QT_TR_NOOP("Auto"), QT_TR_NOOP("DXVA2 zero-copy"),
            QT_TR_NOOP("D3D11VA copy"), QT_TR_NOOP("NVIDIA NVDEC")
        };
        showMessage(tr("Decoder"), qApp->translate("MainWindow", names[mode + 1]));
    }
}

auto MainWindow::Data::canExit() -> bool
{
    const bool exportRuns = exporting && exporting->isExporting(), clipRuns = encoder && encoder->isBusy();
    if (!exportRuns && !clipRuns)
        return true;
    if (MBox::ask(nullptr, cApp.displayName(), tr("A video is still being exported. Close Bomi and cancel it?"),
                  {BBox::Yes, BBox::No}, BBox::No) != BBox::Yes)
        return false;
    exporting.clear(); // ends the export and removes the unfinished file
    return true;
}

auto MainWindow::Data::showExport() -> void
{
    if (exporting && exporting->isExporting()) {
        exporting->show();
        exporting->raise();
        return;
    }
    const auto mrl = e.mrl();
    if (!mrl.isLocalFile() || !e.hasVideo()) {
        MBox::info(nullptr, tr("Export Video"), tr("Open a video from this PC first."), {BBox::Ok});
        return;
    }
    if (!exporting) {
        ExportDialog::Player player;
        player.setBusy = [this] (bool busy) {
            static Mrl playing;
            static int time = 0;
            if (busy) { // the export gets the whole graphics card
                playing = e.isStopped() ? Mrl() : e.mrl();
                time = e.time();
                e.stop();
            } else {
                // not when something else was opened in the meantime
                if (!playing.isEmpty() && e.isStopped() && e.mrl() == playing)
                    e.loadPaused(playing, time);
                playing = Mrl();
            }
        };
        player.play = [this] (const QString &file) { openMrl(Mrl(file)); };
        player.openDownloads = [this] () {
            menu[u"pref"_q]->trigger();
            prefDlg->showDownloads();
            prefDlg->raise();
        };
        exporting = dialog<ExportDialog>(eqState, player);
    }
    e.pause();
    int track = 0, index = 0;
    const auto tracks = e.params()->audio_tracks();
    for (auto &t : tracks) {
        if (t.isSelected())
            track = index;
        ++index;
    }
    exporting->setSource(mrl.toLocalFile(), e.time() / 1000.0, track, e.params()->video_color(), pref);
    exporting->show();
    exporting->raise();
}

// the new bomi waits for this one to exit (single instance), then resumes the file from history
auto MainWindow::Data::restart(bool playFile) -> bool
{
    if (!canExit())
        return false; // the user wants to stay
    QProcess proc;
    proc.setProgram(QCoreApplication::applicationFilePath());
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(u"BOMI_RESTART_WAIT_PID"_q, QString::number(QCoreApplication::applicationPid()));
    const auto mrl = e.mrl();
    if (!mrl.isEmpty()) {
        if (playFile)
            proc.setArguments({ mrl.toString() });
        else
            env.insert(u"BOMI_RESTART_LOAD_LAST"_q, u"1"_q);
    }
    proc.setProcessEnvironment(env);
    if (!proc.startDetached())
        return false;
    p->exit();
    return true;
}

auto MainWindow::Data::setRenderGpu(int pref_, bool fromUser) -> void
{
    pref_ = qBound(0, pref_, 2);
    if (Gpu::renderPreference() != pref_) {
        if (!Gpu::setRenderPreference(pref_)) {
            MBox::error(nullptr, tr("Render GPU"), tr("Could not save the GPU preference for bomi."), {BBox::Ok});
            syncGpuMenu();
            return;
        }
    }
    pref.setProperty("video_render_gpu", pref_);
    pref.save();
    syncGpuMenu();
    if (!fromUser)
        return;
    if (MBox::ask(nullptr, tr("Render GPU"),
                  tr("bomi has to restart to render on the other GPU. Restart now?"),
                  {BBox::Yes, BBox::No}, BBox::Yes) != BBox::Yes || !canExit())
        return;
    if (!restart(true))
        MBox::error(nullptr, tr("Render GPU"), tr("Could not restart bomi. Please restart it yourself."), {BBox::Ok});
}

auto MainWindow::Data::setFrameGenBackend(int backend, bool save) -> void
{
    backend = qBound(0, backend, 1);
    e.setFrameGenBackend(backend, pref.video_frame_gen_trt_model());
    menu(u"video"_q)(u"frame-gen"_q)[backend ? u"backend-trt"_q : u"backend-vulkan"_q]->setChecked(true);
    if (save) {
        pref.setProperty("video_frame_gen_backend", backend);
        pref.save();
        showMessage(tr("Frame Generation"), backend ? tr("RIFE Backend: TensorRT") : tr("RIFE Backend: Vulkan"));
        offerDownloads();
    }
}

// Frame generation was turned on without the files it needs: ask, never download by itself.
auto MainWindow::Data::offerDownloads() -> void
{
    static QVector<Addons::Id> declined; // don't ask for the same things twice
    if (e.frameGeneration() <= 0)
        return;
    auto addons = Addons::instance();
    QVector<Addons::Id> ids;
    QStringList lines;
    qint64 size = 0;
    for (auto id : addons->missingFor(pref.video_frame_gen_backend(), pref.video_frame_gen_trt_model())) {
        const auto s = addons->status(id);
        if (s.state != Addons::NotInstalled && s.state != Addons::Paused)
            continue; // on its way, or it failed and says so in Downloads
        ids.push_back(id);
        lines.push_back(u"  "_q % Addons::name(id) % u": "_q % Addons::sizeText(s.total - s.done));
        size += s.total - s.done;
    }
    if (ids.isEmpty() || ids == declined)
        return;
    const auto text = tr("Frame generation needs files that are not installed:") % u"\n\n"_q % lines.join('\n'_q) % u"\n\n"_q
            % tr("Download them now (%1)? They go to %2.\nYou can change that in Preferences > Downloads.")
              .arg(Addons::sizeText(size), QDir::toNativeSeparators(addons->folder()));
    QWidget *parent = prefDlg && prefDlg->isVisible() ? prefDlg.data() : nullptr;
    if (MBox::ask(parent, tr("Frame Generation"), text, {BBox::Yes, BBox::No}, BBox::Yes) != BBox::Yes) {
        declined = ids;
        return;
    }
    for (auto id : ids)
        addons->download(id);
}

auto MainWindow::Data::setRtxOutput(int mode, bool save) -> void
{
    mode = qBound(0, mode, 1);
    e.setRtxOutputFast(mode == 1);
    menu(u"video"_q)(u"upscaler"_q)[mode ? u"rtx-fast"_q : u"rtx-quality"_q]->setChecked(true);
    if (save) {
        pref.setProperty("video_rtx_output", mode);
        pref.save();
        showMessage(tr("RTX Video"), mode ? tr("Output: Fast (NV12)") : tr("Output: Quality (BGRA)"));
    }
}

auto MainWindow::Data::setFrameGenGpu(int gpu, bool save) -> void
{
    gpu = qBound(0, gpu, 2);
    e.setFrameGenGpu(gpu);
    static const char *const ids[] = {"gpu-auto", "gpu-nvidia", "gpu-amd"};
    menu(u"video"_q)(u"frame-gen"_q)[QString::fromLatin1(ids[gpu])]->setChecked(true);
    if (save) {
        static const char *const names[] = { QT_TR_NOOP("RIFE GPU: Auto"), QT_TR_NOOP("RIFE GPU: NVIDIA"),
                                             QT_TR_NOOP("RIFE GPU: AMD") };
        pref.setProperty("video_frame_gen_gpu", gpu);
        pref.save();
        showMessage(tr("Frame Generation"), qApp->translate("MainWindow", names[gpu]));
    }
}

auto MainWindow::Data::setFrameGen(int mode, bool save) -> void
{
    mode = qBound(0, mode, 4);
    const int fps = qBound(2, pref.video_frame_gen_fps(), 480);
    e.setFrameGenMotion(pref.video_frame_gen_motion());
    e.setFrameGenCustomFps(fps);
    e.setFrameGeneration(mode);
    static const char *const ids[] = {"off", "x2", "fps60", "display", "custom"};
    auto &fg = menu(u"video"_q)(u"frame-gen"_q);
    fg[QString::fromLatin1(ids[mode])]->setChecked(true);
    fg[u"custom"_q]->setText(tr("To Custom Frame Rate (%1 fps)").arg(fps)); // visible in the right-click menu
    if (save) {
        static const char *const names[] = {
            QT_TR_NOOP("Off"), QT_TR_NOOP("RIFE 2x frame rate"), QT_TR_NOOP("RIFE to 60 fps"),
            QT_TR_NOOP("RIFE to display refresh rate"), QT_TR_NOOP("RIFE to custom frame rate")
        };
        pref.setProperty("video_frame_gen", mode);
        pref.save();
        auto msg = qApp->translate("MainWindow", names[mode]);
        if (mode == 4)
            msg += u" ("_q % QString::number(fps) % u" fps)"_q;
        showMessage(tr("Frame Generation"), msg);
        offerDownloads();
    }
}

auto MainWindow::Data::showGpuInfo() -> void
{
    const auto status = Gpu::describeHwdec(e.hwdecCurrent());
    const bool force = true;
    showMessage(status, &force);
}

auto MainWindow::Data::showUpscalerStats() -> void
{
    if (!upscalerStats)
        return;
    const int mode = e.upscaler();
    QString text = tr("Upscaler: %1").arg(qApp->translate("MainWindow", s_upscalerNames[mode]));
    const auto st = e.renderStats(); // mpv port: from libmpv properties instead of patched mpv globals
    const int bomi_gl_src_w = st.srcW, bomi_gl_src_h = st.srcH;
    const int bomi_gl_dst_w = st.dstW, bomi_gl_dst_h = st.dstH;
    const double bomi_gl_render_ms = st.gpuMs;
    if (bomi_gl_src_w > 0 && bomi_gl_dst_w > 0) {
        const double rs = s_renderScales[renderScaleIndex];
        const double f = double(bomi_gl_dst_w) / bomi_gl_src_w;
        text += u"\n"_q % tr("%1x%2 -> %3x%4 (%5x)").arg(bomi_gl_src_w).arg(bomi_gl_src_h)
                .arg(bomi_gl_dst_w).arg(bomi_gl_dst_h).arg(f, 0, 'f', 2);
        if (rs > 1.0)
            text += tr(" -> %1x%2 on screen (render scale %3x)")
                    .arg(qRound(bomi_gl_dst_w / rs)).arg(qRound(bomi_gl_dst_h / rs)).arg(rs);
    }
    if (bomi_gl_render_ms >= 0) {
        double hz = p->screen() ? p->screen()->refreshRate() : 60.0;
        if (hz < 1)
            hz = 60.0;
        const double budget = 1000.0 / hz;
        text += u"\n"_q % tr("GPU video render: %1 ms (%2% of a %3 Hz frame)")
                .arg(bomi_gl_render_ms, 0, 'f', 2)
                .arg(100.0 * bomi_gl_render_ms / budget, 0, 'f', 0).arg(qRound(hz));
    } else
        text += u"\n"_q % tr("GPU video render: measuring...");
    text += u"\n"_q % Gpu::describeHwdec(e.hwdecCurrent());
    const auto fg = e.frameGenStats();
    if (!fg.isEmpty())
        text += u"\n"_q % fg;
    const bool force = true;
    showMessage(text, &force);
}

auto MainWindow::Data::applyPref() -> void
{
    pref.save();
    const Pref &p = pref;
    AppTheme::setMode(p.app_theme());
    setUpscaler(p.video_upscaler(), false);
    setUpscalerStats(p.video_upscaler_stats(), false);
    setRenderScale(p.video_render_scale(), false);
    setRtxOutput(p.video_rtx_output(), false);
    setFrameGenGpu(p.video_frame_gen_gpu(), false);
    setFrameGenBackend(p.video_frame_gen_backend(), false);
    setFrameGen(p.video_frame_gen(), false);
    // render GPU: the Windows preference is the truth at startup (it may have been changed in
    // Windows settings); afterwards a changed preference is written and bomi offers to restart
    if (!renderGpuSynced) {
        renderGpuSynced = true;
        if (p.video_render_gpu() != Gpu::renderPreference()) {
            pref.setProperty("video_render_gpu", Gpu::renderPreference());
            pref.save();
        }
    } else if (p.video_render_gpu() != Gpu::renderPreference()) {
        QMetaObject::invokeMethod(this->p, [=] () { setRenderGpu(pref.video_render_gpu(), true); },
                                  Qt::QueuedConnection);
    }

    OS::setScreensaverMethod(p.screensaver_method());
    const auto acc = p.sub_enc_autodetection() ? p.sub_enc_accuracy() * 1e-2 : -1;
    EncodingInfo::setDefault(EncodingInfo::Subtitle, p.sub_enc(), acc);

    const auto &controls = p.controls_theme();

    e.preview()->setShowKeyframe(controls.showKeyframeForPreview);
    history.setRememberImage(p.remember_image());
    history.setPropertiesToRestore(p.restore_properties());
    history.setShowMediaTitleInName(controls.showMediaTitleForLocalFilesInHistory,
                                    controls.showMediaTitleForUrlsInHistory);
    if (subFindDlg)
        subFindDlg->setOptions(pref.preserve_downloaded_subtitles(),
                               pref.preserve_file_name_format(),
                               pref.preserve_fallback_folder());
    SubtitleParser::setMsPerCharactor(p.ms_per_char());
    cApp.setMprisActivated(p.use_mpris2());

    if (p.jr_use()) {
        _Renew(jrServer, p.jr_connection(), p.jr_protocol());
        jrServer->setInterface(&jrPlayer);
        jrServer->setErrorHandler([=] (auto) {
            MBox::error(nullptr, tr("JSON-RPC Server Error"),
                        jrServer->errorString(), {BBox::Ok});
        });
        jrServer->listen(p.jr_address(), p.jr_port());
    } else
        _Delete(jrServer);

    MouseBehavior context = MouseBehavior::NoBehavior;
    contextMenuModifier = KeyModifier::None;
    const auto map = p.mouse_action_map();
    for (auto it = map.begin(); it != map.end(); ++it) {
        for (auto iit = it->begin(); iit != it->end(); ++iit) {
            if (iit.value() != "context-menu"_a)
                continue;
            context = it.key();
            contextMenuModifier = iit.key();
            break;
        }
        if (context != MouseBehavior::NoBehavior)
            break;
    }
    if (context == MouseBehavior::NoBehavior) {
        _Warn("No mouse behavior bound for context menu. Enforce right click.");
        contextMenuButton = Qt::RightButton;
    } else {
        int button = _EnumData(context);
        if (button < 0)
            button = Qt::NoButton;
        contextMenuButton = static_cast<Qt::MouseButton>(button);
    }

    menu.retranslate();
    menu.setShortcutMap(p.shortcut_map());
    auto &play = menu(u"play"_q);
    play(u"speed"_q).s()->setValue(p.steps().speed_pct);
    auto &seek = play(u"seek"_q);
    seek.s(u"seek1"_q)->setValue(p.steps().seek1_sec);
    seek.s(u"seek2"_q)->setValue(p.steps().seek2_sec);
    seek.s(u"seek3"_q)->setValue(p.steps().seek3_sec);
    auto &video = menu(u"video"_q);
    video(u"aspect"_q).s()->setValue(p.steps().aspect_ratio);
    video(u"zoom"_q).s()->setValue(p.steps().zoom_pct);
    video(u"move"_q).s(u"horizontal"_q)->setValue(p.steps().video_offset_pct);
    video(u"move"_q).s(u"vertical"_q)->setValue(p.steps().video_offset_pct);
    auto &color = video(u"color"_q);
    color.s(u"brightness"_q)->setValue(p.steps().color_pct);
    color.s(u"contrast"_q)->setValue(p.steps().color_pct);
    color.s(u"hue"_q)->setValue(p.steps().color_pct);
    color.s(u"saturation"_q)->setValue(p.steps().color_pct);
    color.s(u"red"_q)->setValue(p.steps().color_pct);
    color.s(u"green"_q)->setValue(p.steps().color_pct);
    color.s(u"blue"_q)->setValue(p.steps().color_pct);
    auto &audio = menu(u"audio"_q);
    audio(u"sync"_q).s()->setValue(p.steps().audio_sync_sec);
    audio(u"volume"_q).s()->setValue(p.steps().volume_pct);
    audio(u"amp"_q).s()->setValue(p.steps().amp_pct);
    auto &sub = menu(u"subtitle"_q);
    sub(u"position"_q).s()->setValue(p.steps().sub_pos_pct);
    sub(u"sync"_q).s()->setValue(p.steps().sub_sync_sec);
    sub(u"scale"_q).s()->setValue(p.steps().sub_scale_pct);

    auto &win = menu(u"window"_q);
    for (int i = 0; i < p.window_sizes().size(); ++i)
        p.window_sizes()[i].fillAction(win["size"_a % _N(i)]);

    theme.set(p.osd_theme());
    theme.set(controls);
    reloadSkin();
    if (tray)
        tray->setVisible(p.enable_system_tray());

    auto cache = [&] () {
        CacheInfo cache;
        cache.local.kb = p.cache_local_mb() * 1024.0;
        cache.network.kb = p.cache_network_mb() * 1024.0;
        cache.disc.kb = p.cache_disc_mb() * 1024.0;
        cache.local.sec = p.cache_local_sec();
        cache.network.sec = p.cache_network_sec();
        cache.disc.sec = p.cache_disc_sec();
        cache.local.file = p.cache_local_file();
        cache.network.file = p.cache_network_file();
        cache.disc.file = p.cache_disc_file();
        cache.file_kb = p.cache_file_size_mb() * 1024.0;
        cache.min_playback_kb = p.cache_min_playback_kb();
        cache.min_seeking_kb = p.cache_min_seeking_kb();
        cache.remotes = p.network_folders();
        return cache;
    };
    auto smb = [&] () {
        SmbAuth smb;
        smb.setUsername(p.smb_username());
        smb.setPassword(p.smb_password());
        smb.setGetAuthInfo([=] (SmbAuth *smb) -> bool {
            QMutex mutex; QWaitCondition cond;
            bool res = false;
            mutex.lock();
            _PostEvent(this->p, GetSmbAuth, smb, &res, &cond);
            cond.wait(&mutex);
            mutex.unlock();
            return res;
        });
        return smb;
    };

    e.lock();
    e.preview()->setActive(controls.showPreviewOnMouseOverSeekBar);

    e.setResume_locked(p.remember_stopped());
    e.setPreciseSeeking_locked(p.precise_seeking());
    e.setCache_locked(cache());
    e.setSmbAuth_locked(smb());
    e.setPriority_locked(p.audio_priority(), p.sub_priority());
    e.setAutoloader_locked(p.audio_autoload(), p.sub_autoload_v2());

    e.setHwAcc_locked(p.enable_hwaccel(), p.video_decoder(), p.hwaccel_codecs());
    syncGpuMenu();
    e.setDeintOptions_locked(p.deinterlacing());
    e.setMotionIntrplOption_locked(p.motion_interpolation());

    e.setAudioDevice_locked(p.audio_device());
    e.setVolumeNormalizerOption_locked(p.audio_normalizer());
    e.setChannelLayoutMap_locked(p.channel_manipulation());
    e.setVolumeControl_locked(p.volume_scale(), p.soft_clip());
    e.setResyncAvWhenFilterToggled_locked(p.audio_filter_resync());

    e.setSubtitleStyle_locked(p.sub_style());
    e.setAutoselectMode_locked(p.sub_enable_autoselect(), p.sub_autoselect(),
                               p.sub_ext(), p.sub_prefer_external());
    e.unlock();
    e.reload();
}

auto MainWindow::Data::updateStaysOnTop() -> void
{
    if (p->adapter()->state() & Qt::WindowMinimized)
        return;
    const auto id = as.win_stays_on_top;
    bool onTop = !p->isFullScreen();
    onTop &= (id == StaysOnTop::Always)
          || (id == StaysOnTop::Playing && e.isPlaying());
    adapter->setAlwaysOnTop(onTop);
}

auto MainWindow::Data::videoSize(const WindowSize &hint) -> QSize
{
    auto area = [] (const QSizeF &s) { return s.width()*s.height(); };
    double r = hint.rate;
    const QSizeF video = e.videoSizeHint();
    if (hint.display_based)
        r = area(screenSize()) * hint.rate / area(video);
    return e.renderSizeHint((video * qSqrt(r)).toSize());
}

auto MainWindow::Data::queueNext() -> void
{
    if (!e.isRunning())
        return;
    e.setNextMrl(playlist.nextMrl(), !pref.resume_ignore_in_playlist());
}

auto MainWindow::Data::load(const Mrl &mrl, bool play, bool tryResume,
                            const QString &sub) -> void
{
    if (play)
        e.load(mrl, tryResume, sub);
    else
        e.setMrl(mrl);
}

auto MainWindow::Data::clear() -> void
{
    this->player = nullptr;
    p->setSource(QUrl());
    p->qmlEngine()->clearComponentCache();
    p->releaseResources();
}

auto MainWindow::Data::reloadSkin() -> void
{
    clear();
    Skin::apply(p, pref.skin_name());
    if (p->status() == QQuickView::Error) {
        QString msg;
        for (auto &error : p->errors())
            msg += error.toString() % '\n'_q;
        MBox::error(nullptr, tr("Error on loading skin"), msg, {BBox::Ok});
        return;
    }
    auto app = p->rootObject();
    if (!app)
        return;
    auto min = app->property("minimumSize").toSize();
    if (min.width() < 300)
        min.rwidth() = 300;
    if (min.height() < 200)
        min.rheight() = 200;
    p->setMinimumSize(min);
    if (p->width() < min.width() || p->height() < min.height())
        p->resize(min);
    QQmlProperty pplayer(app, u"player"_q);
    if (pplayer.isValid()) {
        pplayer.connectNotifySignal(p, SLOT(setupSkinPlayer()));
        p->setupSkinPlayer();
    }
}

auto MainWindow::Data::updateRecentActions(const QList<Mrl> &list) -> void
{
    Menu &recent = menu(u"open"_q)(u"recent"_q);
    ActionGroup *group = recent.g();
    const int diff = group->actions().size() - list.size();
    if (diff < 0) {
        const auto acts = recent.actions();
        QAction *sprt = acts[acts.size()-2];
        Q_ASSERT(sprt->isSeparator());
        for (int i=0; i<-diff; ++i) {
            QAction *action = new QAction(&recent);
            recent.insertAction(sprt, action);
            recent.g()->addAction(action);
        }
    } else if (diff > 0) {
        auto acts = recent.g()->actions();
        for (int i=0; i<diff; ++i)
            delete acts.takeLast();
    }
    const auto acts = group->actions();
    for (int i=0; i<list.size(); ++i) {
        QAction *act = acts[i];
        act->setData(list[i].location());
        act->setText(list[i].displayName().replace('&'_q, "&&"_a));
        act->setVisible(!list[i].isEmpty());
    }
}

auto MainWindow::Data::updateMrl(const Mrl &mrl) -> void
{
    const auto disc = mrl.isDisc();
    playlist.setLoaded(mrl);
    auto action = menu(u"play"_q)[u"disc-menu"_q];
    action->setEnabled(disc);
    action->setVisible(disc);

    filePath.clear();
    if (mrl.isLocalFile()) {
        const QFileInfo file(mrl.toLocalFile());
        filePath = file.absoluteFilePath();
        if (p->isVisible())
            p->setFilePath(filePath);
    } else
        p->setFilePath(QString());
}

auto MainWindow::Data::updateTitle() -> void
{
    cApp.setWindowTitle(p, e.media()->name());
}

auto MainWindow::Data::doVisibleAction(bool visible) -> void
{
    if (visible) {
        if (pausedByHiding) {
            e.unpause();
            pausedByHiding = false;
        }
        p->setFilePath(filePath);
#ifndef Q_OS_MAC
        p->setIcon(cApp.defaultIcon());
#endif
        e.updateVideoGeometry();
    } else {
        if (!pref.pause_minimized() || !e.isPlaying())
            return;
        if (pref.pause_video_only() && e.isAudioOnly())
            return;
        pausedByHiding = true;
        e.pause();
    }
}

auto MainWindow::Data::updateWindowState(Qt::WindowState ws) -> void
{
    p->setFilePath(filePath);
    adapter->endMoveByDrag();
    readyToHideCursor();
    auto changed = [&] (Qt::WindowState state) -> bool
        { return !(prevWindowState & state) != !(ws & state); };
    if (!stateChanging && changed(Qt::WindowMinimized))
        doVisibleAction(ws != Qt::WindowMinimized);
    const bool fsChanged = changed(Qt::WindowFullScreen);
    if (fsChanged)
        emit p->fullscreenChanged(p->isFullScreen());
    updateStaysOnTop();
#ifdef Q_OS_WIN
    const bool restore = startedInFullScreen; // else the window is already back in its old place
#else
    const bool restore = true;
#endif
    if (restore && fsChanged && !p->isFullScreen() && ws != Qt::WindowMaximized)
        as.restoreLastWindowGeometry(p);
    prevWindowState = ws;
}

auto MainWindow::Data::fileNameGenerator(const QTime &end) const -> FileNameGenerator
{
    FileNameGenerator g;
    g.dateTime = QDateTime::currentDateTime();
    g.start = QTime::fromMSecsSinceStartOfDay(e.time());
    g.end = end.isNull() ? g.start : end;
    g.unix_ = QDateTime::currentMSecsSinceEpoch();
    g.mrl = e.mrl();
    g.mediaName = e.media()->name();
    return g;
}
