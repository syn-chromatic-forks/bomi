#include "exportdialog.hpp"
#include "exportpreview.hpp"
#include "audio/audiofilters.hpp"
#include "audio/equalizerstate.hpp"
#include "dialog/mbox.hpp"
#include "export/exportsettings.hpp"
#include "misc/addons.hpp"
#include "misc/log.hpp"
#include "os/gpuinfo.hpp"
#include "pref/pref.hpp"
#include "widget/switchbutton.hpp"
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QInputDialog>
#include <QProcess>
#include <QProgressBar>
#include <QSaveFile>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTemporaryDir>

DECLARE_LOG_CONTEXT(Export)

static auto timeText(double seconds) -> QString
{
    const int ms = qRound(seconds * 1000), s = ms / 1000;
    const auto two = [] (int n) { return QString::number(n).rightJustified(2, '0'_q); };
    const QString text = two(s / 60 % 60) % ':'_q % two(s % 60) % '.'_q % QString::number(ms % 1000 / 100);
    return s >= 3600 ? QString(QString::number(s / 3600) % ':'_q % text) : text;
}

static auto leftText(double seconds) -> QString
{
    if (seconds < 60)
        return ExportDialog::tr("%1 s left").arg(qCeil(seconds));
    if (seconds < 3600)
        return ExportDialog::tr("%1 min left").arg(qCeil(seconds / 60));
    return ExportDialog::tr("%1 h %2 min left").arg(int(seconds / 3600)).arg(int(seconds / 60) % 60);
}

struct ExportDialog::Data {
    ExportDialog *p = nullptr;
    EqualizerState *eq = nullptr;
    Player player;
    QTemporaryDir folder;
    ExportOptions options{folder.path()};
    QString file;
    Encoder::Input source;
    bool first = true, filling = false;

    // ---- panel ----
    QStackedWidget *pages = nullptr;
    ExportPreview *view = nullptr;
    ExportTimeline *timeline = nullptr;
    QLabel *range = nullptr, *note = nullptr, *summary = nullptr;
    QComboBox *upscaler, *resolution, *supersample, *frameGen, *backend, *trtModel, *motion, *rifeGpu, *rotation, *crop, *deinterlace;
    QSpinBox *fps, *volume;
    VideoColor::Array<QSlider*> basic;
    QMap<QString, QSlider*> colors;
    QComboBox *audioTrack, *equalizer, *subtitle, *type, *encoder, *quality, *presets;
    QCheckBox *normalizer;
    SwitchButton *preventClipping;
    AudioNormalizerOption normalizerOption;
    QLineEdit *output;
    QString subtitleFile;
    QMap<QString, QWidget*> saved;  // what a preset contains
    VideoColor playerColor;

    // ---- preview process ----
    QProcess *previewer = nullptr;
    QTimer previewTimer;
    int request = 0, answered = 0, crashes = 0;
    bool pending = false;
    QSize sentExport, sentOriginal;
    QString originalKey;

    // ---- export process ----
    QProcess *exporter = nullptr;
    QLabel *title = nullptr, *detail = nullptr;
    QProgressBar *bar = nullptr;
    QPushButton *pause = nullptr, *cancel = nullptr, *playResult = nullptr, *showResult = nullptr, *back = nullptr;
    QString part, target, error;
    bool paused = false, canceled = false;
    double length = 0;
    QElapsedTimer clock;
    qint64 pausedMs = 0, pauseStart = 0;

    /**************************************************************************/

    auto presetFile() const -> QString { return _WritablePath(Location::Config) % "/export.json"_a; }
    auto loadPresets() const -> QJsonObject
    {
        QFile f(presetFile());
        return f.open(QFile::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
    }
    auto savePresets(const QJsonObject &json) -> void
    {
        QSaveFile f(presetFile());
        if (!f.open(QFile::WriteOnly) || f.write(QJsonDocument(json).toJson()) < 0 || !f.commit())
            _Error("Could not write %%", presetFile());
    }
    auto fillPresets(const QString &select = QString()) -> void
    {
        presets->blockSignals(true);
        presets->clear();
        presets->addItem(tr("Presets"));
        presets->addItems(loadPresets().keys());
        presets->setCurrentIndex(qMax(0, presets->findText(select)));
        presets->blockSignals(false);
    }
    auto toJson() const -> QJsonObject
    {
        QJsonObject json;
        for (auto it = saved.begin(); it != saved.end(); ++it) {
            if (auto c = qobject_cast<QComboBox*>(*it)) json[it.key()] = c == equalizer ? QJsonValue(c->currentText()) : QJsonValue(c->currentIndex());
            else if (auto s = qobject_cast<QSpinBox*>(*it)) json[it.key()] = s->value();
            else if (auto l = qobject_cast<QSlider*>(*it)) json[it.key()] = l->value();
            else if (auto b = qobject_cast<QAbstractButton*>(*it)) json[it.key()] = b->isChecked();
        }
        return json;
    }
    auto fromJson(const QJsonObject &json) -> void
    {
        filling = true;
        for (auto it = saved.begin(); it != saved.end(); ++it) {
            const auto v = json[it.key()];
            if (v.isUndefined())
                continue;
            if (auto c = qobject_cast<QComboBox*>(*it)) c->setCurrentIndex(c == equalizer ? qMax(0, c->findText(v.toString())) : v.toInt());
            else if (auto s = qobject_cast<QSpinBox*>(*it)) s->setValue(v.toInt());
            else if (auto l = qobject_cast<QSlider*>(*it)) l->setValue(v.toInt());
            else if (auto b = qobject_cast<QAbstractButton*>(*it)) b->setChecked(v.toBool());
        }
        filling = false;
        changed();
    }

    auto settings() const -> ExportSettings
    {
        static const double scales[] = { 1, 1.5, 2, 3, 4 };
        ExportSettings s;
        s.upscaler = upscaler->currentIndex();
        s.resolution = resolution->currentIndex();
        s.supersample = scales[qBound(0, supersample->currentIndex(), 4)];
        s.frameGen = frameGen->currentIndex();
        s.fps = fps->value();
        s.backend = backend->currentIndex();
        s.trtModel = trtModel->currentIndex();
        s.motion = motion->currentIndex();
        s.rifeGpu = rifeGpu->currentIndex();
        s.rotation = rotation->currentIndex() * 90;
        s.crop = crop->currentData().toDouble();
        s.deinterlace = deinterlace->currentIndex();
        VideoColor::for_type([&] (VideoColor::Type type) { s.color.set(type, basic[type]->value()); });
        for (auto it = colors.begin(); it != colors.end(); ++it)
            s.values[it.key()] = (*it)->value();
        s.audioTrack = audioTrack->currentIndex() - 1;
        QList<QByteArray> sound;
        if (normalizer->isChecked())
            sound << normalizerFilter(normalizerOption);
        if (equalizer->currentIndex() > 0) {
            const auto filter = equalizerFilter(equalizer->currentData().value<AudioEqualizer>(), preventClipping->isChecked());
            if (!filter.isEmpty())
                sound << filter;
        }
        if (volume->value() != 100)
            sound << "volume=" + QByteArray::number(volume->value() / 100.0, 'f', 3);
        s.audioFilter = sound.join(',');
        s.subtitle = subtitle->currentIndex() <= source.subtitles.size() ? subtitle->currentIndex() - 1 : -1;
        if (subtitle->currentIndex() > source.subtitles.size())
            s.subtitleFile = subtitleFile;
        s.encoder = encoder->currentData().toString();
        s.quality = quality->currentData().toInt();
        return s;
    }

    // why the current settings can't be exported; empty: they can
    auto problem(const ExportSettings &s, bool *download = nullptr) const -> QString
    {
        const bool nvidia = Gpu::indexOfVendor(0x10DE) >= 0;
        if (s.upscaler == 13 && !nvidia)
            return tr("RTX Video needs an NVIDIA graphics card.");
        if (s.frameGen > 0) {
            if (s.backend == 1 && !nvidia)
                return tr("TensorRT needs an NVIDIA graphics card. Choose Vulkan instead.");
            const auto missing = Addons::instance()->missingFor(s.backend, s.trtModel);
            if (!missing.isEmpty()) {
                if (download)
                    *download = true;
                return Addons::instance()->statusText(missing.first());
            }
        }
        return QString();
    }

    auto changed() -> void
    {
        if (filling || file.isEmpty())
            return;
        const auto s = settings();
        fps->setEnabled(s.frameGen == 3);
        for (QWidget *w : { (QWidget*)backend, (QWidget*)motion })
            w->setEnabled(s.frameGen > 0);
        trtModel->setEnabled(s.frameGen > 0 && s.backend == 1);
        rifeGpu->setEnabled(s.frameGen > 0 && s.backend == 0);
        bool download = false;
        const auto text = problem(s, &download);
        note->setText(!download ? text.toHtmlEscaped()
                                : QString(text.toHtmlEscaped() % "<br><a href=\"downloads\">"_a % tr("Open Downloads...") % "</a>"_a));
        note->setVisible(!text.isEmpty());
        const auto size = s.outputSize(source);
        const auto rate = [] (double v) { return QString::number(v, 'f', qAbs(v - qRound(v)) < 0.01 ? 0 : 2); };
        const QString line = tr("%1 x %2, %3 fps, %4").arg(size.width()).arg(size.height())
                .arg(rate(s.outputFps(source)), timeText(timeline->end() - timeline->start()));
        summary->setText(line);
        view->setLabels(tr("Original %1 x %2").arg(source.size.width()).arg(source.size.height()),
                        tr("Export %1 x %2").arg(size.width()).arg(size.height()));
        previewTimer.start();
    }

    auto updateRange() -> void
    {
        range->setText(tr("%1  |  Export: %2 to %3").arg(timeText(timeline->position()), timeText(timeline->start()),
                                                          timeText(timeline->end())));
    }

    /**************************************************************************/

    auto stopPreview() -> void
    {
        previewTimer.stop();
        if (!previewer)
            return;
        previewer->disconnect(p);
        previewer->kill();
        previewer->deleteLater();
        previewer = nullptr;
        answered = request;
        pending = false;
        originalKey.clear();
    }
    auto startPreview() -> void
    {
        previewer = new QProcess(p);
        previewer->setProgram(QCoreApplication::applicationFilePath());
        previewer->setArguments({ u"--export-preview"_q });
        connect(previewer, &QProcess::readyReadStandardOutput, p, [this] () {
            while (previewer && previewer->canReadLine())
                showPreview(QJsonDocument::fromJson(previewer->readLine()).object());
        });
        connect(previewer, &QProcess::readyReadStandardError, p, [this] () { _Debug("preview: %%", previewer->readAllStandardError()); });
        connect(previewer, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), p, [this] () {
            stopPreview();
            view->setMessage(tr("The preview stopped working"));
            if (++crashes < 3)
                _Error("The preview process ended");
        });
        previewer->start();
    }
    auto requestPreview() -> void
    {
        if (file.isEmpty() || exporter || !p->isVisible())
            return;
        if (request != answered) { // one at a time, always with the newest settings
            pending = true;
            return;
        }
        const auto s = settings();
        if (!previewer) {
            if (crashes >= 3)
                return;
            startPreview();
        }
        auto e = s;
        if (e.upscaler == 13 && Gpu::indexOfVendor(0x10DE) < 0)
            e.upscaler = 0;
        QJsonObject json { { u"id"_q, ++request }, { u"input"_q, file }, { u"time"_q, timeline->position() },
                           { u"supersample"_q, s.supersample } };
        const auto side = [&] (const char *name, const QSize &size, const MpvOptions &o) -> QJsonObject {
            return { { u"file"_q, folder.filePath(_L(name)) }, { u"width"_q, size.width() }, { u"height"_q, size.height() },
                     { u"mpv"_q, ::toJson(o) } };
        };
        sentExport = s.outputSize(source);
        json[u"export"_q] = side("export.rgba", sentExport, options.make(e, source, true));
        const auto o = options.makeOriginal(s, source);
        const QString key = QString::number(timeline->position()) % QString::fromUtf8(QJsonDocument(::toJson(o)).toJson());
        sentOriginal = QSize();
        if (key != originalKey) {
            originalKey = key;
            sentOriginal = s.cropped(source);
            json[u"original"_q] = side("original.rgba", sentOriginal, o);
        }
        previewer->write(QJsonDocument(json).toJson(QJsonDocument::Compact) + '\n');
        const int id = request;
        QTimer::singleShot(400, p, [=] () { if (answered < id && request == id) view->setMessage(tr("Loading...")); });
    }
    auto showPreview(const QJsonObject &json) -> void
    {
        if (!json.contains(u"id"_q)) {
            if (json.contains(u"error"_q))
                view->setMessage(json[u"error"_q].toString());
            return;
        }
        answered = json[u"id"_q].toInt();
        crashes = 0;
        const auto read = [&] (const char *name, const QSize &size) {
            QFile f(folder.filePath(_L(name)));
            if (size.isEmpty() || !f.open(QFile::ReadOnly))
                return QImage();
            const auto data = f.readAll();
            if (data.size() != size.width() * size.height() * 4)
                return QImage();
            return QImage(reinterpret_cast<const uchar*>(data.constData()), size.width(), size.height(), size.width() * 4,
                          QImage::Format_RGBX8888).copy();
        };
        const auto error = json[u"error"_q].toString();
        if (error.isEmpty())
            view->setImages(read("original.rgba", sentOriginal), read("export.rgba", sentExport));
        view->setMessage(error);
        if (pending) {
            pending = false;
            requestPreview();
        }
    }

    /**************************************************************************/

    auto startExport() -> void
    {
        if (file.isEmpty()) {
            MBox::info(p, tr("Export Video"), tr("Open a video first."), {BBox::Ok});
            return;
        }
        const auto s = settings();
        bool download = false;
        const auto text = problem(s, &download);
        if (!text.isEmpty()) {
            if (!download)
                MBox::warn(p, tr("Export Video"), text, {BBox::Ok});
            else if (MBox::ask(p, tr("Export Video"), QString(text % u"\n\n"_q % tr("Open Downloads?")), {BBox::Yes, BBox::No},
                               BBox::Yes) == BBox::Yes)
                player.openDownloads();
            return;
        }
        const QString ext = type->currentIndex() ? u".mkv"_q : u".mp4"_q;
        if (!chooseOutput())
            return;
        target = QDir::fromNativeSeparators(output->text().trimmed());
        const QFileInfo to(target);
        if (target.isEmpty() || !to.isAbsolute()) {
            MBox::warn(p, tr("Export Video"), tr("Choose where to save the file."), {BBox::Ok});
            return;
        }
        if (to == QFileInfo(file)) {
            MBox::warn(p, tr("Export Video"), tr("The export can't replace the video it is made from. Choose another name."), {BBox::Ok});
            return;
        }
        const auto e = Addons::checkFolder(to.absolutePath());
        if (!e.isEmpty()) {
            MBox::error(p, tr("Export Video"), e, {BBox::Ok});
            return;
        }
        part = target.left(target.size() - ext.size()) % ".part"_a % ext;
        auto job = options.makeJob(s, source, file);
        job.output = part;
        job.start = timeline->start();
        const double end = timeline->end();
        job.end = end >= timeline->duration() - 0.05 ? 0 : end;
        length = qMax(0.1, end - job.start);
        QFile f(folder.filePath(u"job.json"_q));
        if (!f.open(QFile::WriteOnly) || f.write(QJsonDocument(job.toJson()).toJson()) < 0) {
            MBox::error(p, tr("Export Video"), tr("Could not write to %1").arg(folder.path()), {BBox::Ok});
            return;
        }
        f.close();
        stopPreview();
        player.setBusy(true);
        paused = canceled = false;
        pausedMs = 0;
        error.clear();
        exporter = new QProcess(p);
        exporter->setProgram(QCoreApplication::applicationFilePath());
        exporter->setArguments({ u"--export"_q, f.fileName() });
        connect(exporter, &QProcess::readyReadStandardOutput, p, [this] () {
            while (exporter && exporter->canReadLine())
                progress(QJsonDocument::fromJson(exporter->readLine()).object());
        });
        connect(exporter, &QProcess::readyReadStandardError, p, [this] () { _Warn("export: %%", exporter->readAllStandardError()); });
        connect(exporter, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), p, [this] () {
            while (exporter->canReadLine())
                progress(QJsonDocument::fromJson(exporter->readLine()).object());
            finished();
        });
        connect(exporter, &QProcess::errorOccurred, p, [this] (QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart) {
                error = tr("The export could not be started.");
                finished();
            }
        });
        title->setText(tr("Exporting %1").arg(QFileInfo(target).fileName()));
        detail->setText(tr("Starting..."));
        bar->setRange(0, 0);
        bar->show();
        pause->setText(tr("Pause"));
        for (auto b : { pause, cancel })
            b->show();
        for (auto b : { playResult, showResult, back })
            b->hide();
        pages->setCurrentIndex(1);
        clock.start();
        exporter->start();
    }
    auto engineText(const QJsonObject &json) const -> QString
    {
        // name: v4.25_lite-768x1280-full
        const auto name = json[u"name"_q].toString().split('-'_q);
        const int step = json[u"step"_q].toInt(), elapsed = json[u"elapsed"_q].toInt();
        const QString what = step < 0 ? tr("Bomi is already preparing this in the background, waiting for it")
                           : step < 2 ? tr("Step 1 of 3: loading the model")
                           : step < 3 ? tr("Step 2 of 3: finding the fastest way to run it on your graphics card. This is the longest step.")
                                      : tr("Step 3 of 3: checking and saving");
        const QString time = QString::number(elapsed / 60) % ':'_q % QString::number(elapsed % 60).rightJustified(2, '0'_q);
        return tr("Preparing TensorRT: RIFE %1 at %2").arg(name.value(0).replace('_'_q, ' '_q), name.value(1)) % "\n\n"_a % what
                % '\n'_q % tr("Running for %1. It usually takes from half a minute to a few minutes.").arg(time) % "\n\n"_a
                % tr("Only needed once for each model and video size. If you cancel, it starts again next time.\n"
                     "To export without waiting, cancel and choose the Vulkan backend.");
    }
    auto progress(const QJsonObject &json) -> void
    {
        if (json.contains(u"stage"_q)) {
            const bool engine = json[u"stage"_q].toString() == "engine"_a;
            pause->setVisible(!engine); // TensorRT can't be paused
            if (canceled)
                return;
            detail->setText(engine ? engineText(json) : tr("Starting..."));
            clock.start();
            pausedMs = 0;
        } else if (json.contains(u"error"_q))
            error = json[u"error"_q].toString();
        else if (json.contains(u"done"_q)) {
            const double time = qMax(0.001, json[u"time"_q].toDouble());
            const auto ms = [&] (const char *key) { return QString::number(json[_L(key)].toDouble(), 'f', 1); };
            result = tr("%1 fps, %2x real time, on %3 with %4.")
                    .arg(json[u"frames"_q].toInt() / time, 0, 'f', 1).arg(length / time, 0, 'f', 2)
                    .arg(json[u"gpu"_q].toString(), json[u"encoder"_q].toString());
            const auto timings = tr("Per frame: source and frame generation %1 ms, picture %2 ms, copying %3 ms, encoder %4 ms.")
                    .arg(ms("decode"), ms("render"), ms("readback"), ms("encode"));
            _Info("%% %%", result, timings);
        } else if (json.contains(u"seconds"_q) && !canceled) {
            const double done = qBound(0.0, json[u"seconds"_q].toDouble(), length);
            const double elapsed = qMax(0.001, (clock.elapsed() - pausedMs) / 1000.0);
            bar->setRange(0, 1000);
            bar->setValue(int(done / length * 1000));
            detail->setText(tr("%1 of %2, %3 fps, %4x real time, %5").arg(timeText(done), timeText(length))
                            .arg(json[u"frames"_q].toInt() / elapsed, 0, 'f', 1).arg(done / elapsed, 0, 'f', 2)
                            .arg(done > 0 ? leftText((length - done) * elapsed / done) : QString()));
        }
    }
    QString result;
    auto finished() -> void
    {
        if (!exporter)
            return;
        const bool ok = exporter->error() != QProcess::FailedToStart && exporter->exitStatus() == QProcess::NormalExit
                && exporter->exitCode() == 0 && error.isEmpty() && !canceled;
        exporter->disconnect(p);
        exporter->deleteLater();
        exporter = nullptr;
        player.setBusy(false);
        bar->hide();
        for (auto b : { pause, cancel })
            b->hide();
        if (canceled) {
            QFile::remove(part);
            showPanel();
            return;
        }
        back->show();
        if (!ok) {
            QFile::remove(part);
            title->setText(tr("The export failed"));
            detail->setText(error.isEmpty() ? tr("The export stopped unexpectedly.") : error);
            _Error("Export failed: %%", error);
            return;
        }
        const auto size = QFileInfo(part).size();
        if ((QFile::exists(target) && !QFile::remove(target)) || !QFile::rename(part, target)) {
            title->setText(tr("The export is finished, but the file could not be renamed"));
            detail->setText(QDir::toNativeSeparators(part));
            return;
        }
        title->setText(tr("The export is finished"));
        detail->setText(QDir::toNativeSeparators(target) % u" ("_q % Addons::sizeText(size) % u")\n\n"_q % result);
        playResult->show();
        showResult->show();
    }
    auto showPanel() -> void
    {
        pages->setCurrentIndex(0);
        changed();
    }
    auto cancelExport() -> void
    {
        canceled = true;
        detail->setText(tr("Canceling..."));
        if (!exporter)
            return;
        exporter->write("cancel\n");
        const auto proc = exporter;
        QTimer::singleShot(4000, proc, [=] () { proc->kill(); }); // if it doesn't react
    }

    /**************************************************************************/

    auto chooseOutput() -> bool // asks before replacing a file
    {
        const QString ext = type->currentIndex() ? u"mkv"_q : u"mp4"_q;
        const auto name = QFileDialog::getSaveFileName(p, tr("Save as"), output->text(), QString(ext.toUpper() % " (*."_a % ext % ')'_q));
        if (name.isEmpty())
            return false;
        const bool complete = name.endsWith(QString('.'_q % ext), Qt::CaseInsensitive);
        const QString path = complete ? name : QString(name % '.'_q % ext);
        if (!complete && QFileInfo::exists(path) // Windows asked about the name without the extension
                && MBox::ask(p, tr("Save as"), tr("%1 already exists. Replace it?").arg(QFileInfo(path).fileName()),
                             {BBox::Yes, BBox::No}, BBox::No) != BBox::Yes)
            return false;
        output->setText(QDir::toNativeSeparators(path));
        return true;
    }
    auto suggestOutput() -> void
    {
        const QFileInfo from(file);
        const QString ext = type->currentIndex() ? u".mkv"_q : u".mp4"_q;
        output->setText(QDir::toNativeSeparators(from.absolutePath() % '/'_q % from.completeBaseName() % " export"_a % ext));
    }
    auto remember(const char *name, QWidget *w) -> void { saved[_L(name)] = w; }
    auto combo(QFormLayout *form, const QString &label, const char *name, const QStringList &items) -> QComboBox*
    {
        auto c = new QComboBox;
        c->addItems(items);
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        c->setMinimumContentsLength(20);
        form->addRow(label, c);
        connect(c, QOverload<int>::of(&QComboBox::currentIndexChanged), p, [this] () { changed(); });
        if (name)
            remember(name, c);
        return c;
    }
    auto slider(QFormLayout *form, const QString &label, const QString &name, int min, int max, int def) -> QSlider*
    {
        auto s = new QSlider(Qt::Horizontal);
        s->setRange(min, max);
        s->setValue(def);
        auto value = new QLabel(QString::number(def));
        value->setMinimumWidth(32);
        auto row = new QHBoxLayout;
        row->addWidget(s);
        row->addWidget(value);
        form->addRow(label, row);
        connect(s, &QSlider::valueChanged, p, [=] (int v) { value->setNum(v); changed(); });
        saved["color-"_a % name] = s;
        return s;
    }
    auto takePlayerColors() -> void
    {
        filling = true;
        VideoColor::for_type([&] (VideoColor::Type type) { basic[type]->setValue(playerColor[type]); });
        QSettings ini(_WritablePath(Location::Config) % "/advanced-color.ini"_a, QSettings::IniFormat);
        for (auto &c : colorControls())
            colors[_L(c.key)]->setValue(ini.value(_L(c.key), c.def).toInt());
        filling = false;
        changed();
    }
    auto resetColors() -> void
    {
        filling = true;
        VideoColor::for_type([&] (VideoColor::Type type) { basic[type]->setValue(0); });
        for (auto &c : colorControls())
            colors[_L(c.key)]->setValue(c.def);
        filling = false;
        changed();
    }
    auto fillEqualizers() -> void
    {
        const auto old = equalizer->currentText();
        equalizer->blockSignals(true);
        equalizer->clear();
        equalizer->addItem(tr("Off"));
        const auto add = [&] (const QString &name, const AudioEqualizer &gains)
            { equalizer->addItem(name, QVariant::fromValue(gains)); };
        add(tr("As in the player now"), eq->current());
        for (auto &name : eq->userPresets())
            add(name, eq->gains(EqualizerState::userKey(name)));
        for (int i = 1; i < AudioEqualizer::MaxPreset; ++i)
            add(AudioEqualizer::name(static_cast<AudioEqualizer::Preset>(i)), AudioEqualizer(static_cast<AudioEqualizer::Preset>(i)));
        equalizer->setCurrentIndex(qMax(0, equalizer->findText(old)));
        equalizer->blockSignals(false);
    }

    auto makeTabs() -> QWidget*
    {
        auto tabs = new QTabWidget;
        const auto page = [&] (const QString &name) {
            auto w = new QWidget;
            auto form = new QFormLayout(w);
            auto scroll = new QScrollArea;
            scroll->setFrameShape(QFrame::NoFrame);
            scroll->setWidgetResizable(true);
            scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            scroll->setWidget(w);
            tabs->addTab(scroll, name);
            return form;
        };
        const auto section = [] (QFormLayout *form, const QString &name) {
            auto label = new QLabel("<b>"_a % name.toHtmlEscaped() % "</b>"_a);
            label->setContentsMargins(0, form->rowCount() ? 10 : 0, 0, 0);
            form->addRow(label);
        };
        // ---- video ----
        auto form = page(tr("Video"));
        section(form, tr("Upscaling"));
        upscaler = combo(form, tr("Upscaler"), "upscaler", {
            tr("None"), tr("Sharp (Lanczos + CAS)"), tr("Smooth (EWA Lanczos)"), tr("Strong (EWA Lanczos + strong CAS)"),
            tr("FSR 1 (AMD FidelityFX)"), tr("FSRCNNX x2 Fast (live action)"), tr("FSRCNNX x2 HQ (live action, heavy)"),
            tr("Anime4K A Fast (1080p anime)"), tr("Anime4K A HQ (1080p anime, heavy)"), tr("Anime4K B Fast (720p / soft anime)"),
            tr("Anime4K B HQ (720p / soft anime, heavy)"), tr("Anime4K C Fast (480p anime)"), tr("Anime4K C HQ (480p anime, heavy)"),
            tr("RTX Video Super Resolution (NVIDIA)") });
        resolution = combo(form, tr("Resolution"), "resolution", ExportSettings::resolutions());
        supersample = combo(form, tr("Render scale"), "render-scale", { tr("1x"), tr("1.5x"), tr("2x"), tr("3x (heavy)"), tr("4x (very heavy)") });
        supersample->setToolTip(tr("Draws the picture larger than it is exported and reduces it. Smoother edges, but slower."));
        section(form, tr("Frame generation (RIFE)"));
        frameGen = combo(form, tr("Frame rate"), "frame-gen", { tr("Like the video"), tr("Double"), tr("60 fps"), tr("Custom") });
        fps = new QSpinBox;
        fps->setRange(10, 480);
        fps->setValue(60);
        fps->setSuffix(tr(" fps"));
        form->addRow(tr("Custom rate"), fps);
        connect(fps, QOverload<int>::of(&QSpinBox::valueChanged), p, [this] () { changed(); });
        remember("fps", fps);
        backend = combo(form, tr("Backend"), "backend", { tr("Vulkan (any graphics card)"), tr("TensorRT (NVIDIA, fastest)") });
        trtModel = combo(form, tr("TensorRT model"), "trt-model", { tr("RIFE v4.6"), tr("RIFE v4.22 lite (fast)"), tr("RIFE v4.25 lite (fast, newer)"),
                                                                 tr("RIFE v4.25 (better quality)"), tr("RIFE v4.26 (newest, slowest)") });
        motion = combo(form, tr("Motion quality"), "motion", { tr("Auto"), tr("Full resolution (best)"), tr("Half resolution (fast)") });
        rifeGpu = combo(form, tr("Graphics card"), "rife-gpu", { tr("Auto"), u"NVIDIA"_q, u"AMD"_q });
        note = new QLabel;
        note->setWordWrap(true);
        note->hide();
        connect(note, &QLabel::linkActivated, p, [this] () { player.openDownloads(); });
        form->addRow(note);
        section(form, tr("Picture"));
        rotation = combo(form, tr("Rotate"), "rotate", { tr("No"), tr("90° right"), tr("180°"), tr("90° left") });
        crop = combo(form, tr("Crop to"), "crop", {});
        crop->blockSignals(true);
        for (auto &c : QVector<QPair<QString, double>>{ { tr("No crop"), 0 }, { u"16:9"_q, 16 / 9. }, { u"21:9"_q, 64 / 27. }, { u"2.35:1"_q, 2.35 },
                                                        { u"1.85:1"_q, 1.85 }, { u"4:3"_q, 4 / 3. }, { u"1:1"_q, 1 }, { u"9:16"_q, 9 / 16. } })
            crop->addItem(c.first, c.second);
        crop->blockSignals(false);
        deinterlace = combo(form, tr("Deinterlace"), "deinterlace", { tr("Auto"), tr("On"), tr("Off") });
        // ---- color ----
        form = page(tr("Color"));
        auto like = new QPushButton(tr("Like the player")), none = new QPushButton(tr("Reset all"));
        for (auto b : { like, none })
            b->setAutoDefault(false);
        auto row = new QHBoxLayout;
        row->addWidget(like);
        row->addWidget(none);
        form->addRow(row);
        connect(like, &QPushButton::clicked, p, [this] () { takePlayerColors(); });
        connect(none, &QPushButton::clicked, p, [this] () { resetColors(); });
        section(form, tr("Basic"));
        VideoColor::for_type([&] (VideoColor::Type type) {
            basic[type] = slider(form, VideoColor::description(type), VideoColor::name(type), -100, 100, 0);
        });
        QByteArray tab;
        for (auto &c : colorControls()) {
            if (tab != c.tab)
                section(form, qApp->translate("AdvancedColorDialog", (tab = c.tab).constData()));
            colors[_L(c.key)] = slider(form, qApp->translate("AdvancedColorDialog", c.label), _L(c.key), c.min, c.max, c.def);
        }
        // ---- sound ----
        form = page(tr("Sound"));
        audioTrack = combo(form, tr("Track"), nullptr, {});
        equalizer = combo(form, tr("Equalizer"), "equalizer", { tr("Off") });
        preventClipping = new SwitchButton(tr("Prevent clipping"));
        preventClipping->setChecked(true);
        connect(preventClipping, &QAbstractButton::toggled, p, [this] () { changed(); });
        remember("prevent-clipping", preventClipping);
        form->addRow(QString(), preventClipping);
        volume = new QSpinBox;
        volume->setRange(0, 400);
        volume->setValue(100);
        volume->setSuffix(u" %"_q);
        connect(volume, QOverload<int>::of(&QSpinBox::valueChanged), p, [this] () { changed(); });
        remember("volume", volume);
        form->addRow(tr("Volume"), volume);
        normalizer = new QCheckBox(tr("Normalizer, as set in Preferences"));
        connect(normalizer, &QCheckBox::toggled, p, [this] () { changed(); });
        remember("normalizer", normalizer);
        form->addRow(QString(), normalizer);
        auto hint = new QLabel(tr("Without any of these, the original sound is copied and loses no quality."));
        hint->setWordWrap(true);
        form->addRow(hint);
        // ---- subtitles ----
        form = page(tr("Subtitles"));
        subtitle = combo(form, tr("Draw into the picture"), nullptr, {});
        auto choose = new QPushButton(tr("Choose a file..."));
        choose->setAutoDefault(false);
        form->addRow(QString(), choose);
        connect(choose, &QPushButton::clicked, p, [this] () {
            const auto name = _GetOpenFile(p, tr("Open Subtitle"), SubtitleExt);
            if (name.isEmpty())
                return;
            subtitleFile = name;
            while (subtitle->count() > source.subtitles.size() + 1)
                subtitle->removeItem(subtitle->count() - 1);
            subtitle->addItem(QFileInfo(name).fileName());
            subtitle->setCurrentIndex(subtitle->count() - 1);
            changed();
        });
        // ---- file ----
        form = page(tr("File"));
        type = combo(form, tr("Type"), "type", { u"MP4"_q, u"MKV"_q });
        encoder = combo(form, tr("Encoder"), "encoder", {});
        encoder->blockSignals(true);
        for (auto &e : QVector<QPair<QString, QString>>{
                { tr("Auto: H.264 on the graphics card"), QString() }, { tr("H.264, NVIDIA"), u"h264_nvenc"_q }, { tr("HEVC, NVIDIA"), u"hevc_nvenc"_q },
                { tr("AV1, NVIDIA (RTX 40 and newer)"), u"av1_nvenc"_q }, { tr("H.264, AMD"), u"h264_amf"_q }, { tr("HEVC, AMD"), u"hevc_amf"_q },
                { tr("H.264, Windows (AMD, Intel)"), u"h264_mf"_q }, { tr("HEVC, Windows (AMD, Intel)"), u"hevc_mf"_q },
                { tr("H.264, processor"), u"libx264"_q } })
            encoder->addItem(e.first, e.second);
        encoder->blockSignals(false);
        quality = combo(form, tr("Quality"), "quality", {});
        quality->blockSignals(true);
        for (auto &q : QVector<QPair<QString, int>>{ { tr("Very high (large file)"), 15 }, { tr("High"), 19 }, { tr("Good"), 23 }, { tr("Small file"), 28 } })
            quality->addItem(q.first, q.second);
        quality->setCurrentIndex(1);
        quality->blockSignals(false);
        output = new QLineEdit;
        auto browse = new QPushButton(tr("..."));
        browse->setAutoDefault(false);
        browse->setFixedWidth(36);
        row = new QHBoxLayout;
        row->addWidget(output);
        row->addWidget(browse);
        form->addRow(tr("Save as"), row);
        connect(browse, &QPushButton::clicked, p, [this] () {
            chooseOutput();
        });
        connect(type, QOverload<int>::of(&QComboBox::currentIndexChanged), p, [this] (int i) {
            auto name = output->text();
            const int dot = name.lastIndexOf('.'_q);
            if (dot > name.lastIndexOf('\\'_q))
                output->setText(name.left(dot) % (i ? ".mkv"_a : ".mp4"_a));
        });
        int widest = 340; // so that nothing is cut off
        for (auto scroll : tabs->findChildren<QScrollArea*>())
            if (scroll->widget())
                widest = qMax(widest, scroll->widget()->minimumSizeHint().width());
        tabs->setMinimumWidth(qMin(widest + p->style()->pixelMetric(QStyle::PM_ScrollBarExtent) + 8, 520));
        return tabs;
    }
};

ExportDialog::ExportDialog(EqualizerState *eq, const Player &player, QWidget *parent)
    : QDialog(parent), d(new Data)
{
    d->p = this;
    d->eq = eq;
    d->player = player;
    setWindowFlags(windowFlags() | Qt::WindowMaximizeButtonHint);

    // ---- settings and preview ----
    auto panel = new QWidget;
    auto body = new QHBoxLayout;
    auto left = new QVBoxLayout;
    d->view = new ExportPreview;
    d->timeline = new ExportTimeline;
    d->range = new QLabel;
    auto startHere = new QPushButton(tr("Start here")), endHere = new QPushButton(tr("End here")), whole = new QPushButton(tr("Whole video"));
    auto row = new QHBoxLayout;
    row->addWidget(d->range, 1);
    if (player.open) {
        auto open = new QPushButton(tr("Open video..."));
        open->setAutoDefault(false);
        row->insertWidget(0, open);
        connect(open, &QPushButton::clicked, this, [=] () {
            const auto name = _GetOpenFile(this, tr("Open video"), VideoExt);
            if (!name.isEmpty())
                d->player.open(name);
        });
        setAcceptDrops(true);
        d->view->setMessage(tr("Drop a video here, or click \"Open video...\""));
    }
    for (auto b : { startHere, endHere, whole }) {
        b->setAutoDefault(false);
        row->addWidget(b);
    }
    left->addWidget(d->view, 1);
    left->addWidget(d->timeline);
    left->addLayout(row);
    body->addLayout(left, 1);
    body->addWidget(d->makeTabs());
    d->summary = new QLabel;
    d->presets = new QComboBox;
    auto save = new QPushButton(tr("Save preset...")), remove = new QPushButton(tr("Delete preset"));
    auto start = new QPushButton(tr("Export"));
    auto bottom = new QHBoxLayout;
    bottom->addWidget(d->summary, 1);
    bottom->addWidget(d->presets);
    for (auto b : { save, remove, start }) {
        b->setAutoDefault(false);
        bottom->addWidget(b);
    }
    auto layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(body, 1);
    layout->addLayout(bottom);

    // ---- progress ----
    auto working = new QWidget;
    auto column = new QVBoxLayout(working);
    d->title = new QLabel;
    auto font = d->title->font();
    font.setPointSizeF(font.pointSizeF() * 1.4);
    d->title->setFont(font);
    d->title->setAlignment(Qt::AlignCenter);
    d->detail = new QLabel;
    d->detail->setAlignment(Qt::AlignCenter);
    d->detail->setWordWrap(true);
    d->detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    d->bar = new QProgressBar;
    d->bar->setTextVisible(false);
    d->pause = new QPushButton(tr("Pause"));
    d->cancel = new QPushButton(tr("Cancel"));
    d->playResult = new QPushButton(tr("Play"));
    d->showResult = new QPushButton(tr("Show in folder"));
    d->back = new QPushButton(tr("Back"));
    auto buttons = new QHBoxLayout;
    buttons->addStretch();
    for (auto b : { d->pause, d->cancel, d->playResult, d->showResult, d->back }) {
        b->setAutoDefault(false);
        buttons->addWidget(b);
    }
    buttons->addStretch();
    column->addStretch();
    column->addWidget(d->title);
    column->addSpacing(8);
    column->addWidget(d->bar);
    column->addWidget(d->detail);
    column->addSpacing(8);
    column->addLayout(buttons);
    column->addStretch();

    d->pages = new QStackedWidget;
    d->pages->addWidget(panel);
    d->pages->addWidget(working);
    auto box = new QVBoxLayout(this);
    box->addWidget(d->pages);
    resize(1120, 680);

    d->previewTimer.setSingleShot(true);
    d->previewTimer.setInterval(60);
    connect(&d->previewTimer, &QTimer::timeout, this, [=] () { d->requestPreview(); });
    d->timeline->onMoved = [=] () { d->updateRange(); d->previewTimer.start(); };
    d->timeline->onRange = [=] () { d->changed(); };
    connect(startHere, &QPushButton::clicked, this, [=] () {
        const auto t = d->timeline->position();
        d->timeline->setRange(t, qMax(t + 0.1, d->timeline->end()));
        d->updateRange();
        d->changed();
    });
    connect(endHere, &QPushButton::clicked, this, [=] () {
        const auto t = d->timeline->position();
        d->timeline->setRange(qMin(d->timeline->start(), qMax(0.0, t - 0.1)), t);
        d->updateRange();
        d->changed();
    });
    connect(whole, &QPushButton::clicked, this, [=] () {
        d->timeline->setRange(0, d->timeline->duration());
        d->updateRange();
        d->changed();
    });
    connect(d->presets, QOverload<int>::of(&QComboBox::activated), this, [=] (int i) {
        if (i > 0)
            d->fromJson(d->loadPresets()[d->presets->currentText()].toObject());
    });
    connect(save, &QPushButton::clicked, this, [=] () {
        bool ok = false;
        const auto old = d->presets->currentIndex() > 0 ? d->presets->currentText() : QString();
        const auto name = QInputDialog::getText(this, tr("Save preset"), tr("Name"), QLineEdit::Normal, old, &ok).trimmed();
        if (!ok || name.isEmpty())
            return;
        auto json = d->loadPresets();
        if (json.contains(name) && name != old && MBox::ask(this, tr("Save preset"), tr("Replace the preset \"%1\"?").arg(name),
                                                            {BBox::Yes, BBox::No}, BBox::No) != BBox::Yes)
            return;
        json[name] = d->toJson();
        d->savePresets(json);
        d->fillPresets(name);
    });
    connect(remove, &QPushButton::clicked, this, [=] () {
        const auto name = d->presets->currentText();
        if (d->presets->currentIndex() < 1 || MBox::ask(this, tr("Delete preset"), tr("Delete the preset \"%1\"?").arg(name),
                                                        {BBox::Yes, BBox::No}, BBox::No) != BBox::Yes)
            return;
        auto json = d->loadPresets();
        json.remove(name);
        d->savePresets(json);
        d->fillPresets();
    });
    connect(start, &QPushButton::clicked, this, [=] () { d->startExport(); });
    connect(d->pause, &QPushButton::clicked, this, [=] () {
        if (!d->exporter)
            return;
        d->paused = !d->paused;
        d->exporter->write(d->paused ? "pause\n" : "resume\n");
        d->pause->setText(d->paused ? tr("Resume") : tr("Pause"));
        if (d->paused)
            d->pauseStart = d->clock.elapsed();
        else
            d->pausedMs += d->clock.elapsed() - d->pauseStart;
    });
    connect(d->cancel, &QPushButton::clicked, this, [=] () { d->cancelExport(); });
    connect(d->back, &QPushButton::clicked, this, [=] () { d->showPanel(); });
    connect(d->playResult, &QPushButton::clicked, this, [=] () { d->player.play(d->target); });
    connect(d->showResult, &QPushButton::clicked, this, [=] () {
        QProcess::startDetached(u"explorer.exe"_q, { u"/select,"_q, QDir::toNativeSeparators(d->target) });
    });
    connect(Addons::instance(), &Addons::changed, this, [=] () { if (isVisible() && !d->exporter) d->changed(); });
    d->fillPresets();
    _SetWindowTitle(this, tr("Export Video"));
}

ExportDialog::~ExportDialog()
{
    d->stopPreview();
    if (d->exporter) {
        d->exporter->disconnect(this);
        d->exporter->kill();
        d->exporter->waitForFinished(3000);
        QFile::remove(d->part);
    }
    delete d;
}

auto ExportDialog::isExporting() const -> bool { return d->exporter; }

auto ExportDialog::setSource(const QString &file, double time, int audioTrack, const VideoColor &color, const Pref &pref) -> void
{
    if (d->exporter)
        return;
    d->playerColor = color;
    d->normalizerOption = pref.audio_normalizer();
    d->fillEqualizers();
    if (d->file != file) {
        d->source = Encoder::probe(file);
        if (!d->source.error.isEmpty() || d->source.size.isEmpty()) {
            d->file.clear();
            d->view->setMessage(d->source.error.isEmpty() ? tr("This file has no picture") : d->source.error);
            return;
        }
        d->filling = true;
        d->file = file;
        d->timeline->setDuration(d->source.duration);
        d->audioTrack->clear();
        d->audioTrack->addItem(tr("No sound"));
        d->audioTrack->addItems(d->source.audio);
        d->audioTrack->setCurrentIndex(qBound(0, audioTrack + 1, d->audioTrack->count() - 1));
        d->subtitle->clear();
        d->subtitle->addItem(tr("None"));
        d->subtitle->addItems(d->source.subtitles);
        d->suggestOutput();
        d->filling = false;
    }
    if (d->first) {
        d->first = false;
        d->filling = true;
        d->upscaler->setCurrentIndex(pref.video_upscaler());
        d->resolution->setCurrentIndex(pref.video_upscaler() > 0 ? 2 : 0);
        d->backend->setCurrentIndex(pref.video_frame_gen_backend());
        d->trtModel->setCurrentIndex(pref.video_frame_gen_trt_model());
        d->motion->setCurrentIndex(pref.video_frame_gen_motion());
        d->rifeGpu->setCurrentIndex(pref.video_frame_gen_gpu());
        const int mode = pref.video_frame_gen(); // the display's rate makes no sense in a file
        d->frameGen->setCurrentIndex(mode == 4 ? 3 : mode == 3 ? 2 : mode);
        d->fps->setValue(pref.video_frame_gen_fps());
        d->equalizer->setCurrentIndex(d->eq->isEnabled() && !d->eq->current().isZero() ? 1 : 0);
        d->preventClipping->setChecked(d->eq->autoGain());
        d->filling = false;
        d->takePlayerColors();
    }
    d->timeline->setPosition(time);
    d->updateRange();
    d->crashes = 0;
    if (d->pages->currentIndex())
        d->showPanel();
    else
        d->changed();
}

auto ExportDialog::dragEnterEvent(QDragEnterEvent *event) -> void
{
    if (!d->exporter && event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

auto ExportDialog::dropEvent(QDropEvent *event) -> void
{
    for (auto &url : event->mimeData()->urls()) {
        if (url.isLocalFile() && !d->exporter) {
            event->acceptProposedAction();
            d->player.open(url.toLocalFile());
            break;
        }
    }
}

auto ExportDialog::reject() -> void
{
    if (d->exporter) {
        if (MBox::ask(this, tr("Export Video"), tr("Cancel the export?"), {BBox::Yes, BBox::No}, BBox::No) == BBox::Yes)
            d->cancelExport();
        return;
    }
    d->stopPreview();
    QDialog::reject();
}
