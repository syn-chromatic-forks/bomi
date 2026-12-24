#include "playengine.hpp"
#include "playengine_p.hpp"
#include "app.hpp"
#include "audio/audionormalizeroption.hpp"
#include "subtitle/subtitlemodel.hpp"
#include "os/os.hpp"
#include "videosettings.hpp"
#include "os/gpuinfo.hpp"
#include "misc/addons.hpp"
#include <QOpenGLFunctions>
#include <QQuickWindow>

PlayEngine::PlayEngine()
: d(new Data(this)) {
    d->cleanTemp(false); // leftovers of crashed runs (older than a day)
    _Debug("Create audio/video plugins");
    d->ac = new AudioController(this);
    d->vp = new VideoProcessor;
    d->ac->setMpv(&d->mpv);
    d->vp->setMpv(&d->mpv);
    d->sr = new SubtitleRenderer;
    d->vr = new VideoRenderer;
    d->preview = new VideoPreview;
    d->vr->setOverlay(d->sr);
    d->vr->setRenderFrameFunction([this] (Fbo *frame, Fbo* osd, const QMargins &m)
        { d->renderVideoFrame(frame, osd, m); });
    d->updateVideoRendererFboFormat();
    d->info.video.setScreen(d->vr);
    // mpv port: subtitles on letterbox -> mpv renders the full window with video margins
    connect(d->vr, &VideoRenderer::mpvMarginsChanged, this, [=] (bool on, const QRectF &m, double aspect) {
        if (!d->mpv.isInitialized())
            return;
        // mpv only applies the margins with keepaspect=yes; the aspect override makes mpv's
        // fitted video fill exactly bomi's video box (bomi aspect/crop/zoom stay in control)
        d->mpv.setAsync("keepaspect", on);
        if (on && aspect > 0)
            d->mpv.setAsync("video-aspect-override", QByteArray::number(aspect, 'f', 6));
        else
            d->mpv.setAsync("video-aspect-override", "no"_b);
        d->mpv.setAsync("video-margin-ratio-left", on ? m.left() : 0.0);
        d->mpv.setAsync("video-margin-ratio-top", on ? m.top() : 0.0);
        d->mpv.setAsync("video-margin-ratio-right", on ? m.right() : 0.0);
        d->mpv.setAsync("video-margin-ratio-bottom", on ? m.bottom() : 0.0);
        d->mpv.setAsync("sub-use-margins", on);
        d->mpv.update();
    });

    d->params.m_mutex = &d->mutex;

    auto isAss = [=] () {
        auto track = d->params.sub_tracks().selection();
        return track && track->codec().toLower() == "ass"_a;
    };

    connect(&d->params, &MrlState::video_offset_changed, d->vr, &VideoRenderer::setOffset);
    connect(&d->params, &MrlState::video_aspect_ratio_changed, d->vr, &VideoRenderer::setAspectRatio);
    connect(&d->params, &MrlState::video_crop_ratio_changed, d->vr, &VideoRenderer::setCropRatio);
    connect(&d->params, &MrlState::video_rotation_changed, d->vr, &VideoRenderer::setRotation);
    auto updateLetterBox = [=] (bool override)
        { d->mpv.setAsync("sub-ass-force-margins", d->vr->overlayOnLetterbox() && override); };
    connect(&d->params, &MrlState::sub_display_changed, d->vr, [=] (auto sd) {
        d->vr->setOverlayOnLetterbox(sd == SubtitleDisplay::OnLetterbox);
        updateLetterBox(d->params.sub_override_ass_position());
        d->mpv.update();
    });
    connect(&d->params, &MrlState::video_zoom_changed, this, &PlayEngine::zoomChanged);
    auto setAlignment = [=] () {
        const auto v = _EnumData(d->params.video_vertical_alignment());
        const auto h = _EnumData(d->params.video_horizontal_alignment());
        d->vr->setAlignment(v | h);
    };
    connect(&d->params, &MrlState::video_horizontal_alignment_changed, d->vr, setAlignment);
    connect(&d->params, &MrlState::video_vertical_alignment_changed, d->vr, setAlignment);
    connect(&d->params, &MrlState::video_effects_changed, d->vr, [=] (auto e)
        { d->vr->setFlipped(e & VideoEffect::FlipH, e & VideoEffect::FlipV); });
    connect(&d->params, &MrlState::video_tracks_changed, this, [=] (StreamList list) {
        if (_Change(d->hasVideo, !list.isEmpty()))
            emit hasVideoChanged();
        d->info.video.setTracks(list);
    });
    connect(&d->params, &MrlState::video_interpolator_changed, this, [=] () { d->updateVideoScaler(); });
    connect(&d->params, &MrlState::video_interpolator_down_changed, this, [=] () { d->updateVideoScaler(); });

    connect(&d->params, &MrlState::audio_volume_changed, this, &PlayEngine::volumeChanged);
    connect(&d->params, &MrlState::audio_muted_changed, this, &PlayEngine::mutedChanged);
    connect(&d->params, &MrlState::play_speed_changed, this, &PlayEngine::speedChanged);
    connect(&d->params, &MrlState::audio_tracks_changed, this,
            [=] (StreamList list) { d->info.audio.setTracks(list); });
//    connect(&d->params, &MrlState::audio_volume_normalizer_changed,
//            d->ac, &AudioController::setNormalizerActivated);
    connect(&d->params, &MrlState::audio_equalizer_changed,
            d->ac, &AudioController::setEqualizer);

    connect(&d->params, &MrlState::sub_sync_changed, d->sr, &SubtitleRenderer::setDelay);
    connect(&d->params, &MrlState::sub_hidden_changed, d->sr, &SubtitleRenderer::setHidden);

    auto updatePos = [=] (double p, bool o) {
        d->mpv.setAsync("sub-pos", o || !isAss() ? qRound(p * 100) : 100);
        updateLetterBox(o);
        d->mpv.update();
    };
    auto updateScale = [=] (double s, bool o) {
        d->mpv.setAsync("sub-scale", o || !isAss() ? qMax(0., 1. + s) : 1.);
        d->mpv.update();
    };

    connect(&d->params, &MrlState::sub_override_ass_position_changed, this,
            [=] (bool override) { updatePos(d->params.sub_position(), override); });
    connect(&d->params, &MrlState::sub_position_changed, d->sr, [=] (double pos)
        { d->sr->setPos(pos); updatePos(pos,d->params.sub_override_ass_position()); });
    connect(&d->params, &MrlState::sub_alignment_changed, d->sr, [=] (auto a) {
        const auto top = a == VerticalAlignment::Top;
        d->sr->setTopAligned(top);
    });
    connect(&d->params, &MrlState::sub_style_overriden_changed, this, [=] (bool o) {
        d->mpv.setAsync("sub-ass-override", o ? "force"_b : "yes"_b);
        d->mpv.update();
    });
    connect(&d->params, &MrlState::sub_scale_changed, this, [=] (double s) {
        auto style = d->subStyle;
        style.font.size = qBound(0.0, style.font.size * (1.0 + s), 1.0);
        d->sr->setStyle(style);
        updateScale(s, d->params.sub_override_ass_scale());
    });

    auto set_subs = [=] ()
        { d->info.subtitle.setTracks(d->params.sub_tracks(), d->params.sub_tracks_inclusive()); };
    connect(&d->params, &MrlState::sub_tracks_changed, this, [=] () {
        set_subs();
        updatePos(d->params.sub_position(), d->params.sub_override_ass_position());
        updateScale(d->params.sub_scale(), d->params.sub_override_ass_scale());
    });
    connect(&d->params, &MrlState::sub_tracks_inclusive_changed, this, set_subs);

    connect(this, &PlayEngine::beginChanged, this, &PlayEngine::endChanged);
    connect(this, &PlayEngine::durationChanged, this, &PlayEngine::endChanged);
    connect(this, &PlayEngine::endChanged, this,
            [=] () { if (_Change(d->end_s, end()/1000)) emit end_sChanged(); });

    connect(d->vr, &VideoRenderer::screenRectChanged, this, &PlayEngine::videoScreenRectChanged);
    connect(d->vr, &VideoRenderer::screenRectChanged, this, [=] () { if (!d->resizing) d->updateRtx(); });
    connect(d->vr, &VideoRenderer::resizingChanged, this, [=] (bool on) {
        d->resizing = on;
        d->mpv.setRenderBlocking(!on);
        if (!on)
            d->updateRtx();
    });
    auto checkDeint = [=] () {
        auto act = Unavailable;
        if (d->vp->isInputInterlaced())
            act = d->vp->isOutputInterlaced() ? Deactivated : Activated;
        d->info.video.deint()->setState(act);
    };
    connect(d->vp, &VideoProcessor::inputInterlacedChanged, this, checkDeint);
    connect(d->vp, &VideoProcessor::outputInterlacedChanged, this, checkDeint);
    connect(d->vp, &VideoProcessor::deintMethodChanged, this,
            [=] (auto m) { d->info.video.deint()->setDriver(_EnumName(m)); });
    connect(d->vp, &VideoProcessor::inputColorSpaceChanged,
            d->info.video.filter(), &VideoFormatObject::setSpace, Qt::QueuedConnection);
    connect(d->vp, &VideoProcessor::inputColorRangeChanged,
            d->info.video.filter(), &VideoFormatObject::setRange, Qt::QueuedConnection);
    connect(d->vp, &VideoProcessor::outputColorSpaceChanged,
            d->info.video.output(), &VideoFormatObject::setSpace, Qt::QueuedConnection);
    connect(d->vp, &VideoProcessor::outputColorRangeChanged,
            d->info.video.output(), &VideoFormatObject::setRange, Qt::QueuedConnection);
    connect(d->vp, &VideoProcessor::skippingChanged, this, [=] (bool skipping) {
        if (skipping) {
            d->pauseAfterSkip = isPaused();
            d->mpv.setAsync("mute", true);
            d->mpv.setAsync("pause", false);
            d->mpv.setAsync("speed", 100.0);
        } else {
            d->mpv.setAsync("speed", d->params.play_speed());
            d->mpv.setAsync("pause", d->pauseAfterSkip);
            d->mpv.setAsync("mute", d->params.audio_muted());
        }
        d->updateVideoSubOptions();
        d->post(Searching, skipping);
    }, Qt::DirectConnection);
    connect(d->vp, &VideoProcessor::seekRequested, this, &PlayEngine::seek);
    connect(d->vp, &VideoProcessor::fpsManimulated, &d->info.video,
            &VideoObject::setFpsManimulation, Qt::QueuedConnection);
    connect(d->vp, &VideoProcessor::hwdecChanged, this, [=] (const QString &api)
    {
        auto &video = d->info.video;
        auto hwState = [&] () {
            if (!d->hwdec) {
                Q_ASSERT(api.isEmpty());
                return Deactivated;
            }
            if (!api.isEmpty()) {
                Q_ASSERT(api == OS::hwAcc()->name());
                return Activated;
            }
            const auto codec = CodecIdInfo::fromData(video.codec()->type());
            if (OS::hwAcc()->supports(codec) && !d->hwCodecs.contains(codec))
                return Deactivated;
            return Unavailable;
        };
        auto hwacc = video.hwacc();
        hwacc->setState(hwState());
        hwacc->setDriver(api);
        Gpu::setStatus(Gpu::describeHwdec(api));
        emit hwdecCurrentChanged(api);
    }, Qt::QueuedConnection);

    connect(d->ac, &AudioController::inputFormatChanged, this,
            [=] () { d->info.audio.filter()->setFormat(d->ac->inputFormat()); });
    connect(d->ac, &AudioController::outputFormatChanged, this,
            [=] () { d->info.audio.output()->setFormat(d->ac->outputFormat()); });
    connect(d->ac, &AudioController::samplerateChanged, this, [=] (int sr) {
        d->info.audio.decoder()->setBitrate(d->mpv.get<int>("audio-bitrate"));
        d->info.audio.output()->setSampleRate(sr, true);
    });
    connect(d->ac, &AudioController::gainChanged,
            &d->info.audio, &AudioObject::setNormalizer);
    connect(d->ac, &AudioController::spectrumObtained,
            &d->info.audio, &AudioObject::setSpectrum, Qt::QueuedConnection);
    connect(this, &PlayEngine::audioOnlyChanged, d->ac, &AudioController::setAnalyzeSpectrum);
    connect(d->sr, &SubtitleRenderer::selectionChanged,
            this, &PlayEngine::subtitleSelectionChanged);
    connect(d->sr, &SubtitleRenderer::updated, this, &PlayEngine::subtitleUpdated);

    d->updateMediaName();
    d->frames.measure.setTimer([=]()
        { d->info.video.output()->setFps(d->frames.measure.get()); }, 100000);
    connect(&d->info.frameTimer, &QTimer::timeout, this, [=] () {
        d->info.video.decoder()->setBitrate(d->mpv.get<int>("video-bitrate"));
        d->info.video.setDelayedFrames(d->info.delayed);
        d->info.video.setDroppedFrames(d->mpv.get<int64_t>("frame-drop-count"));
    });
    connect(d->info.video.output(), &VideoFormatObject::sizeChanged,
            d->preview, &VideoPreview::setSizeHint);
    d->info.frameTimer.setInterval(100);

    _Debug("Make registrations and connections");

    d->mpv.create();
    d->observe();
    d->request();

    d->mpv.setOption("hwdec", "no"); // set from Preferences via setHwAcc_locked()
    d->mpv.setOption("input-cursor", "yes");
    d->mpv.setOption("volume-max", "1000.0");
    d->mpv.setOption("sub-auto", "no");
    d->mpv.setOption("osd-level", "0");
    d->mpv.setOption("ad-lavc-downmix", "no");
    d->mpv.setOption("title", "\"\"");
    d->mpv.setOption("audio-pitch-correction", "no");
    d->mpv.setOption("af", d->af(&d->params));
    d->mpv.setOption("vf", d->vf(&d->params));
    d->mpv.setOption("hr-seek", d->preciseSeeking ? "yes" : "absolute");
    d->mpv.setOption("audio-file-auto", "no");
    d->mpv.setOption("sub-auto", "no");
    d->mpv.setOption("sub-margin-y", "0");
    d->mpv.setOption("audio-client-name", cApp.name());

    auto overrides = qgetenv("BOMI_MPV_OPTIONS").trimmed();
    if (!overrides.isEmpty()) {
        const auto opts = QString::fromLocal8Bit(overrides);
        const auto args = opts.split(QRegEx(uR"([\s\t]+)"_q),
                                     QString::SkipEmptyParts);
        for (int i=0; i<args.size(); ++i) {
            if (!args[i].startsWith("--"_a)) {
                _Error("Cannot parse option %%.", args[i]);
                continue;
            }
            const auto arg = args[i].midRef(2);
            const int index = arg.indexOf('='_q);
            if (index < 0) {
                if (arg.startsWith("no-"_a))
                    d->mpv.setOption(arg.mid(3).toLatin1(), "no");
                else
                    d->mpv.setOption(arg.toLatin1(), "yes");
            } else {
                const auto key = arg.left(index).toLatin1();
                const auto value = arg.mid(index+1).toLatin1();
                d->mpv.setOption(key, value);
            }
        }
    }
    d->mpv.setOption("prefetch-playlist", "yes");
    d->mpv.setOption("gapless-audio", "weak");
    d->mpv.initialize(Log::maximumLevel());
    _Debug("Initialized");
    d->hook();
    // the video's own display size (video-dec-params: no aspect override, no filters) so the box never
    // inherits the aspect bomi forced on mpv for the previous file
    d->mpv.setUpdateCallback([=] () {
        const QSize dec(d->decDw.loadAcquire(), d->decDh.loadAcquire());
        d->vr->updateForNewFrame(dec.isEmpty() ? d->info.video.output()->size() : dec);
    });
    d->updateVideoScaler();
    d->updateVideoSubOptions(); // vo options are now normal mpv properties
    connect(Addons::instance(), &Addons::installed, this, [=] () { // start using it right away
        if (d->frameGen > 0) {
            d->trtFailed.clear();
            d->mpv.clearFilterError();
            d->updateFrameGen();
        }
    });
}

PlayEngine::~PlayEngine()
{
    qDeleteAll(d->info.chapters);
    qDeleteAll(d->info.editions);
    d->params.m_mutex = nullptr;
    d->mpv.destroy();
    d->cleanTemp(true); // generated shaders/scripts of this run
    d->vr->setOverlay(nullptr);
    delete d->ac;
    delete d->sr;
    delete d->vr;
    delete d->vp;
    delete d->preview;
    delete d;
    _Debug("Finalized");
}

auto PlayEngine::initializeGL(const QQuickWindow *w, QOpenGLContext *ctx) -> void
{
    if (auto f = ctx->functions()) {
        auto str = [&] (GLenum e) { return QString::fromLatin1((const char*)f->glGetString(e)); };
        Gpu::setGlRenderer(str(GL_VENDOR), str(GL_RENDERER));
    }
    d->applyHwdec(); // 'auto' and NVDEC depend on which GPU renders
    d->mpv.initializeGL(ctx);
    connect(w, &QQuickWindow::frameSwapped,
            &d->mpv, &Mpv::frameSwapped, Qt::DirectConnection);
}

auto PlayEngine::finalizeGL(QOpenGLContext */*ctx*/) -> void
{
    d->mpv.finalizeGL();
}

auto PlayEngine::metaData() const -> const MetaData&
{
    return d->metaData;
}

auto PlayEngine::setSubtitleDelay(int ms) -> void
{
    if (d->params.set_sub_sync(ms))
        d->mpv.setAsync("sub-delay", ms * 1e-3);
}

auto PlayEngine::cache() const -> CacheInfoObject*
{
    return &d->info.cache;
}

auto PlayEngine::begin() const -> int
{
    return d->begin;
}

auto PlayEngine::end() const -> int
{
    return d->begin + d->duration;
}

auto PlayEngine::duration() const -> int
{
    return d->duration;
}

auto PlayEngine::edition() const -> EditionChapterObject*
{
    return &d->info.edition;
}

auto PlayEngine::editions() const -> const QVector<EditionObject*>&
{
    return d->info.editions;
}

auto PlayEngine::chapters() const -> const QVector<ChapterObject*>&
{
    return d->info.chapters;
}

auto PlayEngine::setPriority_locked(const QStringList &audio, const QStringList &sub) -> void
{
    d->streams[StreamAudio].priority = audio;
    d->streams[StreamSubtitle].priority = sub;
}

auto PlayEngine::setAutoloader_locked(const Autoloader &audio, const Autoloader &sub) -> void
{
    d->streams[StreamAudio].autoloader = audio;
    d->streams[StreamSubtitle].autoloader = sub;
}

auto PlayEngine::clearAllSubtitleSelection() -> void
{
    const int id = d->params.sub_tracks().selectionId();
    if (id >= 0)
        setSubtitleTrackSelected(id, false);
    d->sr->deselect(-1);
    d->syncInclusiveSubtitles();
}

auto PlayEngine::setSubtitleInclusiveTrackSelected(int id, bool s) -> void
{
    if (s)
        d->sr->select(id);
    else
        d->sr->deselect(id);
    d->syncInclusiveSubtitles();
    emit d->params.currentTrackChanged(StreamInclusiveSubtitle);
}

auto PlayEngine::setSubtitleTrackSelected(int id, bool s) -> void
{
    if (s)
        d->mpv.setAsync("sid", id);
    else if (d->params.sub_tracks().selectionId() == id)
        d->mpv.setAsync("sid", "no"_b);
}

auto PlayEngine::setTrackSelected(StreamType type, int id, bool s) -> void
{
    switch (type) {
    case StreamVideo:
        setVideoTrackSelected(id, s);
        break;
    case StreamAudio:
        setAudioTrackSelected(id, s);
        break;
    case StreamSubtitle:
        setSubtitleTrackSelected(id, s);
        break;
    case StreamInclusiveSubtitle:
        setSubtitleInclusiveTrackSelected(id, s);
        break;
    default:
        return;
    }
//    emit currentTrackChanged(type, id);
}

auto PlayEngine::autoloadSubtitleFiles() -> void
{
    clearSubtitleFiles();
    MpvFileList files; QVector<SubComp> loads;
    d->mutex.lock();
    _R(files, loads) = d->autoloadSubtitle(&d->params);
    d->mutex.unlock();
    for (auto &file : files.names) {
        d->mpv.setAsync("options/sub-codepage", d->assEncodings[file].name().toLatin1());
        d->mpv.tellAsync("sub-add", MpvFile(file), "auto"_b);
    }
    d->setInclusiveSubtitles(loads);
}

auto PlayEngine::autoloadAudioFiles() -> void
{
    setAudioFiles(d->autoloadFiles(StreamAudio).names);
}

auto PlayEngine::reloadSubtitleFiles(const EncodingInfo &enc, bool detect) -> void
{
    d->mutex.lock();
    auto old1 = d->params.sub_tracks();
    auto old2 = d->params.sub_tracks_inclusive();
    d->mutex.unlock();
    clearSubtitleFiles();
    QStringList files;
    const int id = old1.selectionId();
    for (auto &track : old1) {
        // One file can have multiple tracks of subtitles.
        if (files.contains(track.file())) continue;
        else files.push_back(track.file());

        if (track.isExternal())
            d->sub_add(track.file(), d->encoding(track, enc, detect), false);
    }
    if (id >= 0)
        setSubtitleTrackSelected(id, true);
    d->setInclusiveSubtitles(d->restoreInclusiveSubtitles(old2, enc, detect));
}

auto PlayEngine::reloadAudioFiles() -> void
{
    d->mutex.lock();
    auto old = d->params.audio_tracks();
    d->mutex.unlock();
    clearAudioFiles();
    for (auto &track : old) {
        if (track.isExternal())
            d->audio_add(track.file(), track.isSelected());
    }
}

auto PlayEngine::setSubtitleHidden(bool hidden) -> void
{
    if (d->params.set_sub_hidden(hidden))
        d->mpv.setAsync("sub-visibility", !hidden);
}

auto PlayEngine::setVideoTrackSelected(int id, bool s) -> void
{
    if (s)
        d->mpv.setAsync("vid", id);
    else if (d->params.video_tracks().selectionId() == id)
        d->mpv.setAsync("vid", -1);
}

auto PlayEngine::setAudioTrackSelected(int id, bool s) -> void
{
    if (s)
        d->mpv.setAsync("aid", id);
    else if (d->params.audio_tracks().selectionId() == id)
        d->mpv.setAsync("aid", -1);
}

auto PlayEngine::run() -> void
{
    d->mpv.start();
}

auto PlayEngine::waitUntilTerminated() -> void
{
    if (d->mpv.isRunning())
        d->mpv.wait();
}

auto PlayEngine::speed() const -> double
{
    return d->params.play_speed();
}

auto PlayEngine::setSpeed(double s) -> void
{
    if (d->params.set_play_speed(s))
        d->mpv.setAsync("speed", speed());
}

auto PlayEngine::setSubtitleScale(double by) -> void
{
    d->params.set_sub_scale(by);
}

auto PlayEngine::setSubtitleStyle_locked(const OsdStyle &style) -> void
{
    d->subStyle = style;
    d->updateSubtitleStyle();
}

auto PlayEngine::seek(int pos) -> void
{
    if (pos >= 0 && !d->hasImage)
        d->mpv.tell("seek", (std::max(d->begin, pos) + d->t.offset)/1000.0, "absolute"_b);
    d->vp->stopSkipping();
}

auto PlayEngine::relativeSeek(int pos) -> void
{
    if (!d->hasImage) {
        if (pos < d->begin - d->time)
            pos = d->begin - d->time;
        d->mpv.tell("seek", pos/1000.0, "relative"_b);
        emit sought();
    }
    d->vp->stopSkipping();
}

auto PlayEngine::setVolumeControl_locked(int scale, bool soft) -> void
{
    d->volumeScale = scale;
    d->ac->setSoftClip(soft);
}

auto PlayEngine::setChannelLayoutMap_locked(const ChannelLayoutMap &map) -> void
{
    d->ac->setChannelLayoutMap(map);
}

auto PlayEngine::reload() -> void
{
    if (isStopped())
        return;
    d->mutex.lock();
    d->reload = d->time + d->t.offset;
    d->mutex.unlock();
    load(d->mrl);
}

auto PlayEngine::preview() const -> VideoPreview*
{
    return d->preview;
}

auto PlayEngine::setHistory(HistoryModel *history) -> void
{
    d->history = history;
}

auto PlayEngine::lock() -> void
{
    d->mutex.lock();
}

auto PlayEngine::unlock() -> void
{
    d->mutex.unlock();
}

auto PlayEngine::setChannelLayout(ChannelLayout layout) -> void
{
    if (d->params.set_audio_channel_layout(layout)) {
        d->mpv.setAsync("options/audio-channels", _ChmapNameFromLayout(layout));
        if (d->time > 0)
            d->mpv.tellAsync("ao-reload");
    }
}

auto PlayEngine::setAudioDevice_locked(const QString &device) -> void
{
    d->params.d->audioDevice = device;
    d->mpv.setAsync("options/audio-device", d->params.d->audioDevice.toLatin1());
}

auto PlayEngine::screen() const -> QQuickItem*
{
    return d->vr;
}

auto PlayEngine::setCache_locked(const CacheInfo &info) -> void
{
    d->params.d->cache = info;
}

auto PlayEngine::setSmbAuth_locked(const SmbAuth &smb) -> void
{
    d->params.d->smb = smb;
}

auto PlayEngine::Data::hwdecOption() const -> QByteArray
{
    if (upscaler == 13 && frameGen > 0) // RIFE needs RAM frames: decode on the RTX, copy once
        return "nvdec-copy,d3d11va-copy"_b;
    if (upscaler == 13) // RTX Video: decode on the NVIDIA GPU into D3D11 frames for d3d11vpp
        return "d3d11va,d3d11va-copy"_b;
    if (!hwdec)
        return "no"_b;
    // nvdec zero-copy needs CUDA-OpenGL interop: only when OpenGL runs on the NVIDIA GPU
    const bool nv = Gpu::renderIsNvidia();
    switch (decoder) {
    case 1: return "dxva2"_b;         // zero-copy, decodes on the GPU that renders
    case 2: return "d3d11va-copy"_b;  // first DXGI adapter of this process
    case 3: return nv ? "nvdec"_b : "nvdec-copy"_b;
    default: // auto: GPU that renders first, then the other ways, then mpv falls back to CPU
        return nv ? "nvdec,d3d11va-copy,dxva2-copy"_b : "dxva2,d3d11va-copy,nvdec-copy"_b;
    }
}

auto PlayEngine::Data::applyHwdec() -> void
{
    QByteArray hwcdc;
    for (auto c : hwCodecs)
        hwcdc += _EnumData(c).toLatin1() + ',';
    hwcdc.chop(1);
    if (!mpv.isInitialized()) {
        mpv.setOption("hwdec-codecs", hwdec ? hwcdc.constData() : "");
        mpv.setOption("hwdec", hwdecOption().constData());
    } else {
        mpv.setAsync("options/hwdec-codecs", hwdec ? hwcdc : ""_b);
        mpv.setAsync("options/hwdec", hwdecOption());
    }
}

auto PlayEngine::Data::updateRtx() -> void
{
    double scale = 0;
    if (upscaler == 13) {
        const int src = mpv.isInitialized() ? mpv.get<int>("video-dec-params/h") : 0;
        const int dst = vr->videoFboSize().height();
        scale = (src > 0 && dst > 0) ? qBound(1.0, qRound(2.0 * dst / src) / 2.0, 4.0) : 2.0;
    }
    vp->setRtxScale(scale);
}

auto PlayEngine::setHwAcc_locked(bool use, int decoder, const QList<CodecId> &codecs) -> void
{
    d->hwdec = use;
    d->decoder = qBound(0, decoder, 3);
    d->hwCodecs = codecs;
    d->applyHwdec();
}

auto PlayEngine::setDecoder(int decoder) -> void
{
    if (_Change(d->decoder, qBound(0, decoder, 3)))
        d->applyHwdec();
}

auto PlayEngine::decoder() const -> int { return d->decoder; }
auto PlayEngine::isHwAccEnabled() const -> bool { return d->hwdec; }

auto PlayEngine::setHwAccEnabled(bool on) -> void
{
    if (_Change(d->hwdec, on))
        d->applyHwdec();
}

auto PlayEngine::hwdecCurrent() const -> QString
{
    return d->vp->hwdec();
}

auto PlayEngine::avSync() const -> int
{
    return d->avSync;
}

auto PlayEngine::stepFrame(int direction) -> void
{
    if ((d->state & (Playing | Paused)) && d->seekable)
        d->mpv.tellAsync(direction > 0 ? "frame-step"_b : "frame-back-step"_b);
}

auto PlayEngine::isWaiting() const -> bool
{
    return d->waitings;
}

auto PlayEngine::waiting() const -> Waiting
{
    if (d->waitings & Searching)
        return Searching;
    if (d->waitings & Buffering)
        return Buffering;
    if (d->waitings & Loading)
        return Loading;
    return NoWaiting;
}

auto PlayEngine::state() const -> State
{
    return d->state;
}

auto PlayEngine::customEvent(QEvent *event) -> void
{
    d->process(event);
}

auto PlayEngine::media() const -> MediaObject*
{
    return &d->info.media;
}

auto PlayEngine::audio() const -> AudioObject*
{
    return &d->info.audio;
}

auto PlayEngine::video() const -> VideoObject*
{
    return &d->info.video;
}

auto PlayEngine::subtitle() const -> SubtitleObject*
{
    return &d->info.subtitle;
}

auto PlayEngine::seekChapter(int number) -> void
{
    d->mpv.setAsync("chapter", number);
}

auto PlayEngine::seekEdition(int number, int from) -> void
{
    const auto mrl = d->mrl;
    if (number == DVDMenu && mrl.isDisc())
        _Warn("DVD menus are not supported by current mpv.");
    else if (0 <= number && number < d->info.editions.size()) {
        d->mpv.setAsync(mrl.isDisc() ? "disc-title"_b : "edition"_b, number);
        seek(from);
    }
}

auto PlayEngine::setAudioVolume(double volume) -> void
{
    if (d->params.set_audio_volume(volume))
        d->mpv.setAsync("volume", d->volume(&d->params));
}

auto PlayEngine::isMuted() const -> bool
{
    return d->params.audio_muted();
}

auto PlayEngine::volume() const -> double
{
    return d->params.audio_volume();
}

auto PlayEngine::setAudioAmp(double amp) -> void
{
    if (d->params.set_audio_amplifier(amp))
        d->mpv.setAsync("volume", d->volume(&d->params));
}

auto PlayEngine::setAudioMuted(bool muted) -> void
{
    if (d->params.set_audio_muted(muted))
        d->mpv.setAsync("mute", muted);
}

auto PlayEngine::shutdown() -> void
{
    d->preview->shutdown();
    d->mpv.tell("quit");
}

auto PlayEngine::setResume_locked(bool resume) -> void
{
    d->resume = resume;
}

auto PlayEngine::setPreciseSeeking_locked(bool on) -> void
{
    if (_Change(d->preciseSeeking, on))
        d->mpv.setAsync("options/hr-seek", on ? "yes"_b : "absolute"_b);
}

auto PlayEngine::setMrl(const Mrl &mrl) -> void
{
    if (d->mrl != mrl) {
        stop();
        d->mrl = mrl;
        d->updateMediaName();
        emit mrlChanged(d->mrl);
    }
}

auto PlayEngine::load(const Mrl &mrl, bool tryResume, const QString &sub) -> void
{
    if (_Change(d->mrl, mrl)) {
        d->hasImage = mrl.isImage();
        d->updateMediaName();
        emit mrlChanged(d->mrl);
    }
    if (!d->mrl.isEmpty())
        d->loadfile(d->mrl, tryResume, sub);
}

auto PlayEngine::time() const -> int
{
    return d->time;
}

auto PlayEngine::isSeekable() const -> bool
{
    return d->seekable;
}

auto PlayEngine::hasVideoFrame() const -> bool
{
    return d->vr->hasFrame();
}

auto PlayEngine::hasVideo() const -> bool
{
    return d->hasVideo;
}

auto PlayEngine::chapter() const -> EditionChapterObject*
{
    return &d->info.chapter;
}

auto PlayEngine::pause() -> void
{
    if (d->hasImage)
        d->post(Paused);
    else
        d->mpv.set("pause", true);
    d->pauseAfterSkip = true;
    d->vp->stopSkipping();
}

auto PlayEngine::unpause() -> void
{
    if (d->hasImage)
        d->post(Playing);
    else
        d->mpv.set("pause", false);
}

auto PlayEngine::mrl() const -> Mrl
{
    return d->mrl;
}

auto PlayEngine::setAudioSync(int sync) -> void
{
    if (d->params.set_audio_sync(sync))
        d->mpv.setAsync("audio-delay", sync * 1e-3);
}

auto PlayEngine::setResyncAvWhenFilterToggled_locked(bool on) -> void
{
    d->filterResync = on;
}

auto PlayEngine::setAudioVolumeNormalizer(bool on) -> void
{
    if (d->params.set_audio_volume_normalizer(on)) {
        d->mpv.tellAsync("af", "set"_b, d->af(&d->params));
        d->resync(true);
    }
}

auto PlayEngine::setAudioTempoScaler(bool on) -> void
{
    if (d->params.set_audio_tempo_scaler(on)) {
        d->mpv.tellAsync("af", "set"_b, d->af(&d->params));
        d->resync();
    }
}

auto PlayEngine::stop() -> void
{
    d->mpv.tell("stop");
}

auto PlayEngine::setMotionIntrplOption_locked(const MotionIntrplOption &option)
-> void
{
    d->vp->setMotionIntrplOption(option);
}

auto PlayEngine::setVolumeNormalizerOption_locked(const AudioNormalizerOption &option)
-> void
{
    d->ac->setNormalizerOption(option);
}

auto PlayEngine::setDeintOptions_locked(const DeintOptionSet &set) -> void
{
    d->params.d->deint = set;
    emit deintOptionsChanged();
}

static auto scaleVideoSize(const QSize &src, const QSize &target) -> QSize
{
    const int sw = src.width(), sh = src.height();
    const float aspect = sw / (float)sh;
    QSize scaled(target.width(), target.width() / aspect);
    if (!_InRange(sh, scaled.height(), target.height())) {
        const int w = target.height() * aspect;
        if (w <= target.width()) {
            scaled.rheight() = target.height();
            scaled.rwidth() = w;
        }
    }
    return QSize(std::min(target.width(), scaled.width()),
                 std::min(target.height(), scaled.height()));
}

auto PlayEngine::renderSizeHint(const QSize &size) const -> QSize
{
    if (!d->vr->hasFrame())
        return size;
    if (!d->vr->isPortrait())
        return scaleVideoSize(d->vr->sizeHint(), size);
    auto src = d->vr->sizeHint(), target = size;
    std::swap(src.rwidth(), src.rheight());
    std::swap(target.rwidth(), target.rheight());
    auto ret = scaleVideoSize(src, target);
    std::swap(ret.rwidth(), ret.rheight());
    return ret;
}

auto PlayEngine::frameSize() const -> QSize
{
    return d->audioOnly ? QSize() : d->displaySize();
}

auto PlayEngine::videoSizeHint() const -> QSize
{
    return d->vr->sizeHint();
}

auto PlayEngine::setVideoOffset(const QPointF &offset) -> void
{
    d->params.set_video_offset(offset);
}

auto PlayEngine::videoOutputAspectRatio() const -> double
{
    return d->vr->outputAspectRatio();
}

auto PlayEngine::setVideoAspectRatio(double ratio) -> void
{
    d->params.set_video_aspect_ratio(ratio);
}

auto PlayEngine::setVideoCropRatio(double ratio) -> void
{
    d->params.set_video_crop_ratio(ratio);
}

auto PlayEngine::setVideoVerticalAlignment(VerticalAlignment a) -> void
{
    d->params.set_video_vertical_alignment(a);
}

auto PlayEngine::setVideoHorizontalAlignment(HorizontalAlignment a) -> void
{
    d->params.set_video_horizontal_alignment(a);
}

auto PlayEngine::setVideoZoom(double zoom) -> void
{
    d->params.set_video_zoom(zoom);
}

auto PlayEngine::videoZoom() const -> double
{
    return d->params.video_zoom();
}

auto PlayEngine::setDeintMode(DeintMode mode) -> void
{
    if (d->params.set_video_deinterlacing(mode)) {
        if (isPaused()) {
            d->mpv.setAsync("deinterlace", (int)mode ? "auto"_b : "no"_b); // mpv: auto = only interlaced frames
            d->refresh();
        } else
            d->mpv.setAsync("deinterlace", (int)mode ? "auto"_b : "no"_b); // mpv: auto = only interlaced frames
    }
}

auto PlayEngine::deintMode() const -> DeintMode
{
    return d->params.video_deinterlacing();
}

auto PlayEngine::sendMouseClick(const QPointF &pos) -> void
{
    d->setMousePos(pos);
    Q_UNUSED(pos); // DVD menu navigation was removed from mpv
}

auto PlayEngine::sendMouseMove(const QPointF &pos) -> void
{
    Q_UNUSED(pos); // DVD menu navigation was removed from mpv
}

auto PlayEngine::audioDeviceList() const -> QList<AudioDevice>
{
    const QVariantList list = d->mpv.get<QVariant>("audio-device-list").toList();
    QList<AudioDevice> devs;
    devs.reserve(list.size());
    for (auto &one : list) {
        const auto map = one.toMap();
        AudioDevice dev;
        dev.name = map[u"name"_q].toString();
        if (dev.name == "auto"_a) {
            dev.description = PlayEngine::tr("Autoselect audio output device");
        } else
            dev.description = map[u"description"_q].toString();
        devs.push_back(dev);
    }
    return devs;
}

auto PlayEngine::setYle(YleDL *yle) -> void
{
    d->yle = yle;
}

auto PlayEngine::setYouTube(YouTubeDL *yt) -> void
{
    d->youtube = yt;
}

auto PlayEngine::framebufferObjectFormat() const -> FramebufferObjectFormat
{
    return d->fboFormat;
}

auto PlayEngine::setFramebufferObjectFormat(FramebufferObjectFormat format) -> void
{
    d->mutex.lock();
    const auto changed = _Change(d->fboFormat, format);
    d->mutex.unlock();
    if (changed) {
        d->updateVideoRendererFboFormat();
        d->updateVideoSubOptions();
        emit framebufferObjectFormatChanged(format);
    }
}

auto PlayEngine::setColorRange(ColorRange range) -> void
{
    if (d->params.set_video_range(range))
        d->mpv.tellAsync("vf", "set"_b, d->vf(&d->params));
}

auto PlayEngine::setColorSpace(ColorSpace space) -> void
{
    if (d->params.set_video_space(space))
        d->mpv.tellAsync("vf", "set"_b, d->vf(&d->params));
}

auto PlayEngine::setUpscaler(int mode) -> void
{
    d->wanted.upscaler = mode = qBound(0, mode, 13);
    if (d->plain)
        mode = 0;
    if (_Change(d->upscaler, mode)) {
        d->updateVideoScaler();
        d->updateVideoSubOptions();
        d->updateRtx();
        if (d->frameGen > 0) // script depends on RTX (4:2:0 for the D3D11 upload vs 4:4:4)
            d->updateFrameGen();
        d->applyHwdec();
    }
}

auto PlayEngine::setRenderScale(double scale) -> void
{
    d->wanted.renderScale = scale;
    d->vr->setRenderScale(d->plain ? 1.0 : scale);
}

auto PlayEngine::renderStats() const -> RenderStats
{
    RenderStats st;
    const auto vp = d->mpv.get<QVariant>("video-params").toMap();
    st.srcW = vp[u"w"_q].toInt();
    st.srcH = vp[u"h"_q].toInt();
    const auto dst = d->vr->videoFboSize();
    st.dstW = dst.width();
    st.dstH = dst.height();
    st.gpuMs = d->mpv.gpuTimeMs(); // GL timer query around mpv's render call
    return st;
}

auto PlayEngine::setAdvancedColor(const QByteArray &mainShader, const QByteArray &scaledShader,
                                  int deband, bool bypass) -> void
{
    d->colorMain = mainShader;
    d->colorScaled = scaledShader;
    d->deband = deband;
    d->wanted.colorBypass = bypass;
    d->colorBypass = bypass || d->plain;
    if (d->mpv.isInitialized())
        d->updateVideoSubOptions();
}

auto PlayEngine::setEnhancementsDisabled(bool disabled) -> void
{
    if (!_Change(d->plain, disabled))
        return;
    const auto wanted = d->wanted;
    setFrameGeneration(wanted.frameGen);
    setUpscaler(wanted.upscaler);
    setRenderScale(wanted.renderScale);
    setAudioEqualizerEnabled(wanted.equalizer);
    d->colorBypass = wanted.colorBypass || disabled;
    if (!d->mpv.isInitialized())
        return;
    d->updateVideoSubOptions(); // colors and motion smoothing
    if (d->params.audio_volume_normalizer())
        d->mpv.tellAsync("af", "set"_b, d->af(&d->params));
}

auto PlayEngine::setFrameGeneration(int mode) -> void
{
    d->wanted.frameGen = qBound(0, mode, 4);
    if (_Change(d->frameGen, d->plain ? 0 : d->wanted.frameGen)) {
        d->mpv.clearFilterError();
        d->updateFrameGen();
        d->applyHwdec();
    }
}

auto PlayEngine::frameGeneration() const -> int { return d->frameGen; }

auto PlayEngine::setFrameGenBackend(int backend, int trtModel) -> void
{
    d->trtFailed.clear(); // choosing it again retries a failed engine build
    const bool a = _Change(d->frameGenBackend, qBound(0, backend, 1));
    const bool b = _Change(d->frameGenTrtModel, qBound(0, trtModel, 4));
    if ((a || b) && d->frameGen > 0) {
        d->mpv.clearFilterError();
        d->updateFrameGen();
    }
}

// Gapless playlist: the next local file is appended to mpv's own playlist, so mpv opens it ahead of time
// (prefetch-playlist) and switches without bomi stopping and reloading. Anything else is left to bomi.
auto PlayEngine::setNextMrl(const Mrl &next, bool tryResume) -> void
{
    d->queueNextFile(next, tryResume);
}

auto PlayEngine::beginVideoTransition() -> void { d->vr->beginTransition(); }

auto PlayEngine::setLoopFile(bool on) -> void
{
    if (_Change(d->loopFile, on) && d->mpv.isInitialized()) {
        d->mpv.setAsync("loop-file", on ? "inf"_b : "no"_b); // the current file too
        if (on)
            setNextMrl(Mrl(), false); // looping one file: nothing queued after it
    }
}

auto PlayEngine::setFrameGenMotion(int mode) -> void
{
    if (_Change(d->frameGenMotion, qBound(0, mode, 2)) && d->frameGen > 0) {
        d->mpv.clearFilterError();
        d->updateFrameGen();
    }
}

auto PlayEngine::setRtxOutputFast(bool fast) -> void
{
    d->vp->setRtxFast(fast);
}

auto PlayEngine::setFrameGenCustomFps(int fps) -> void
{
    if (_Change(d->frameGenFps, qBound(2, fps, 480)) && d->frameGen == 4) {
        d->mpv.clearFilterError();
        d->updateFrameGen();
    }
}

auto PlayEngine::setFrameGenGpu(int gpu) -> void
{
    if (_Change(d->frameGenGpu, qBound(0, gpu, 2)) && d->frameGen > 0) {
        d->mpv.clearFilterError();
        d->updateFrameGen();
    }
}

auto PlayEngine::frameGenStats() const -> QString
{
    if (d->frameGen <= 0)
        return QString();
    auto addons = Addons::instance();
    if (!addons->isInstalled(Addons::Rife))
        return tr("Frame generation is not running") % u"\n"_q % addons->statusText(Addons::Rife);
    const double in = d->mpv.get<double>("container-fps");
    const double out = d->mpv.get<double>("estimated-vf-fps");
    QString gpu = d->frameGenGpuName;
    if (gpu.isEmpty() && d->frameGenBackend == 1 && d->trtStatus.startsWith(u"TensorRT ready"_q))
        gpu = tr("NVIDIA (TensorRT)");
    if (gpu.isEmpty()) { // auto: ncnn picks the first discrete GPU; name it only when stats are shown
        for (auto &dev : Gpu::vulkanDevices())
            if (dev.first == 0x10DE) { gpu = dev.second % u" (auto)"_q; break; }
    }
    QString text = tr("Frame generation (RIFE on %1)").arg(gpu.isEmpty() ? tr("default GPU") : gpu);
    text += u"\n"_q % tr("%1 -> %2 fps, display %3 Hz (%4), dropped %5, delayed %6")
            .arg(in, 0, 'f', 3).arg(out, 0, 'f', 3).arg(OS::refreshRate(), 0, 'f', 0)
            .arg(d->mpv.get<bool>("display-sync-active")
                 ? tr("vsync locked") : tr("not locked"))
            .arg(d->mpv.get<qint64>("frame-drop-count")).arg(d->mpv.get<qint64>("vo-delayed-frame-count"));
    if (d->frameGenBackend == 1) {
        const auto missing = addons->missingFor(1, d->frameGenTrtModel);
        if (!missing.isEmpty())
            text += u"\n"_q % addons->statusText(missing.first()) % tr(", using Vulkan meanwhile");
        else if (!d->trtStatus.isEmpty())
            text += u"\n"_q % d->trtStatus;
    }
    const auto error = d->mpv.lastFilterError();
    if (!error.isEmpty())
        text += u"\n"_q % tr("Filter problem: %1").arg(error.left(160));
    return text;
}

auto PlayEngine::setGpuTiming(bool on) -> void
{
    d->mpv.setGpuTiming(on);
}

auto PlayEngine::upscaler() const -> int
{
    return d->upscaler;
}

auto PlayEngine::setMotionInterpolation(bool on) -> void
{
    if (d->params.set_video_motion_interpolation(on)) {
        d->mpv.tellAsync("vf", "set"_b, d->vf(&d->params));
        d->updateVideoSubOptions();
    }
}

auto PlayEngine::setInterpolatorDown(const IntrplParamSet &params) -> void
{
    d->mutex.lock();
    auto changed = d->params.d->intrplDown.set(params);
    d->mutex.unlock();
    if (changed | d->params.set_video_interpolator_down(params.type()))
        d->updateVideoSubOptions();
}

auto PlayEngine::setInterpolator(const IntrplParamSet &params) -> void
{
    d->mutex.lock();
    auto changed = d->params.d->intrpl.set(params);
    d->mutex.unlock();
    if (changed | d->params.set_video_interpolator(params.type()))
        d->updateVideoSubOptions();
}

auto PlayEngine::setChromaUpscaler(const IntrplParamSet &params) -> void
{
    d->mutex.lock();
    auto changed = d->params.d->chroma.set(params);
    d->mutex.unlock();
    if (changed | d->params.set_video_chroma_upscaler(params.type()))
        d->updateVideoSubOptions();
}

auto PlayEngine::interpolatorDown() const -> IntrplParamSet
{
    return d->params.d->intrplDown[d->params.video_interpolator_down()];
}

auto PlayEngine::interpolatorDownMap() const -> IntrplParamSetMap
{
    return d->params.d->intrplDown;
}

auto PlayEngine::interpolator() const -> IntrplParamSet
{
    return d->params.d->intrpl[d->params.video_interpolator()];
}

auto PlayEngine::chromaUpscaler() const -> IntrplParamSet
{
    return d->params.d->chroma[d->params.video_chroma_upscaler()];
}

auto PlayEngine::interpolatorMap() const -> IntrplParamSetMap
{
    return d->params.d->intrpl;
}

auto PlayEngine::chromaUpscalerMap() const -> IntrplParamSetMap
{
    return d->params.d->chroma;
}

auto PlayEngine::setInterpolatorDownMap(const IntrplParamSetMap &map) -> void
{
    d->params.d->intrplDown = map;
}

auto PlayEngine::setInterpolatorMap(const IntrplParamSetMap &map) -> void
{
    d->params.d->intrpl = map;
}

auto PlayEngine::setChromaUpscalerMap(const IntrplParamSetMap &map) -> void
{
    d->params.d->chroma = map;
}

auto PlayEngine::setInterpolatorDown(Interpolator type) -> void
{
    if (d->params.set_video_interpolator_down(type))
        d->updateVideoSubOptions();
}

auto PlayEngine::setUseInterpolatorDown(bool use) -> void
{
    d->mutex.lock();
    const auto changed = _Change(d->useIntrplDown, use);
    d->mutex.unlock();
    if (changed) {
        d->updateVideoSubOptions();
        d->updateVideoScaler();
    }
}

auto PlayEngine::useInterpolatorDown() const -> bool
{
    return d->useIntrplDown;
}

auto PlayEngine::setInterpolator(Interpolator type) -> void
{
    if (d->params.set_video_interpolator(type))
        d->updateVideoSubOptions();
}

auto PlayEngine::setChromaUpscaler(Interpolator type) -> void
{
    if (d->params.set_video_chroma_upscaler(type))
        d->updateVideoSubOptions();
}

auto PlayEngine::setVideoDithering(Dithering dithering) -> void
{
    if (d->params.set_video_dithering(dithering))
        d->updateVideoSubOptions();
}

auto PlayEngine::setVideoEqualizer(const VideoColor &eq) -> void
{
    if (d->params.set_video_color(eq))
        d->updateVideoSubOptions();
}

auto PlayEngine::setVideoEffects(VideoEffects e) -> void
{
    if (d->params.set_video_effects(e))
        d->updateVideoSubOptions();
}

auto PlayEngine::setVideoRotation(Rotation r) -> void
{
    if (d->params.set_video_rotation(r))
        d->mpv.setAsync<int>("video-rotate", _EnumData(r));
}

auto PlayEngine::takeSnapshot() -> void
{
    d->ss.take = true;
    d->vr->updateForNewFrame(d->displaySize());
}

auto PlayEngine::snapshot(QImage *frame, QImage *osd) -> int
{
    *frame = d->ss.frame;
    *osd = d->ss.osd;
    return d->ss.time;
}

auto PlayEngine::clearSnapshots() -> void
{
    d->ss.frame = d->ss.osd = QImage();
}

auto PlayEngine::setVideoHighQualityDownscaling(bool on) -> void
{
    if (d->params.set_video_hq_downscaling(on))
        d->updateVideoSubOptions();
}

auto PlayEngine::setVideoHighQualityUpscaling(bool on) -> void
{
//    on &= OGL::is16bitFramebufferFormatSupported();
    if (d->params.set_video_hq_upscaling(on))
        d->updateVideoSubOptions();
}

auto PlayEngine::seekToNextBlackFrame() -> void
{
    if (!isStopped())
        d->vp->skipToNextBlackFrame();
}

auto PlayEngine::waitingText() const -> QString
{
    switch (waiting()) {
    case Loading:
        return tr("Loading");
    case Searching:
        return tr("Searching");
    case Buffering:
        return tr("Buffering");
    case Seeking:
        return tr("Seeking");
    default:
        return QString();
    }
}

auto PlayEngine::stateText() const -> QString
{
    switch (d->state) {
    case Stopped:
        return tr("Stopped");
    case Playing:
        return tr("Playing");
    case Paused:
        return tr("Paused");
    case Error:
        return tr("Error");
    default:
        return QString();
    }
}

auto PlayEngine::setAudioEqualizerAutoGain(bool on) -> void
{
    d->ac->setEqualizerAutoGain(on);
}

auto PlayEngine::setAudioEqualizerEnabled(bool on) -> void
{
    d->wanted.equalizer = on;
    d->ac->setEqualizerEnabled(on && !d->plain);
}

auto PlayEngine::setAudioEqualizer(const AudioEqualizer &eq) -> void
{
    d->params.set_audio_equalizer(eq);
}

template<class T = EditionChapterObject, class L = QVector<T*>>
SIA makePtrList(const QObject *o, const L *list) -> QQmlListProperty<T>
{
    auto at = [] (QQmlListProperty<T> *p, int index) -> T*
        { return static_cast<const L*>(p->data)->value(index); };
    auto count = [] (QQmlListProperty<T> *p) -> int
        { return static_cast<const L*>(p->data)->size(); };
    return QQmlListProperty<T>(const_cast<QObject*>(o), const_cast<L*>(list), count, at);
}

auto PlayEngine::editionList() const -> QQmlListProperty<EditionChapterObject>
{
    return makePtrList(this, &d->info.editions);
}

auto PlayEngine::chapterList() const -> QQmlListProperty<EditionChapterObject>
{
    return makePtrList(this, &d->info.chapters);
}

auto PlayEngine::streamingFormatList() const -> QQmlListProperty<StreamingFormatObject>
{
    return makePtrList<StreamingFormatObject>(this, &d->info.streamings);
}

auto PlayEngine::streamingFormat() const -> StreamingFormatObject*
{
    return &d->info.streaming;
}

auto PlayEngine::streamingFormats() const -> const QVector<StreamingFormatObject*>&
{
    return d->info.streamings;
}

auto PlayEngine::setStreamingFormat(const QString &id) -> void
{
    d->mutex.lock();
    d->ytResult.selection = id;
    d->mutex.unlock();
    reload();
}

auto PlayEngine::time_s() const -> int
{
    return d->time_s;
}

auto PlayEngine::duration_s() const -> int
{
    return d->duration_s;
}

auto PlayEngine::begin_s() const -> int
{
    return d->begin_s;
}

auto PlayEngine::end_s() const -> int
{
    return d->end_s;
}

auto PlayEngine::setAudioFiles(const QStringList &files) -> void
{
    clearAudioFiles();
    addAudioFiles(files);
}

auto PlayEngine::addAudioFiles(const QStringList &files) -> void
{
    for (auto file : files)
        d->mpv.tellAsync("audio-add", MpvFile(file), "auto"_b);
}

auto PlayEngine::clearAudioFiles() -> void
{
    for (auto &track : d->params.audio_tracks()) {
        if (track.isExternal())
            d->mpv.tellAsync("audio-remove", track.id());
    }
}

auto PlayEngine::params() const -> const MrlState*
{
    return &d->params;
}

auto PlayEngine::setAutoselectMode_locked(bool enable, AutoselectMode mode,
                                          const QString &ext, bool preferExternal) -> void
{
    d->params.d->autoselect = enable;
    d->params.d->autoselectMode = mode;
    d->params.d->autoselectExt = ext;
    d->params.d->preferExternal = preferExternal;
}

auto PlayEngine::setSubtitleAlignment(VerticalAlignment a) -> void
{
    d->params.set_sub_alignment(a);
    d->params.set_sub_position(d->sr->pos() * 100);
}

auto PlayEngine::setSubtitlePosition(double pos) -> void
{
    d->params.set_sub_position(pos);
}

auto PlayEngine::captionBeginTime() -> int
{
    return d->sr->start(d->time);
}

auto PlayEngine::captionEndTime() -> int
{
    return d->sr->finish(d->time);
}

auto PlayEngine::captionBeginTime(int direction) -> int
{
    if (direction < 0)
        return d->sr->previous();
    if (direction > 0)
        return d->sr->next();
    return d->sr->current();
}

auto PlayEngine::subtitleImage(const QRect &rect, QRectF *subRect) const -> QImage
{
    return d->sr->draw(rect, subRect);
}

auto PlayEngine::setSubtitleDisplay(SubtitleDisplay sd) -> void
{
    d->params.set_sub_display(sd);
}

auto PlayEngine::setOverrideAssTextStyle(bool overriden) -> void
{
    d->params.set_sub_style_overriden(overriden);
}

auto PlayEngine::setOverrideAssPosition(bool override) -> void
{
    d->params.set_sub_override_ass_position(override);
}

auto PlayEngine::setOverrideAssScale(bool override) -> void
{
    d->params.set_sub_override_ass_scale(override);
}

auto PlayEngine::setSubtitleFiles(const QStringList &files,
                                  const EncodingInfo &encoding) -> void
{
    clearSubtitleFiles();
    addSubtitleFiles(files, encoding);
}

auto PlayEngine::addSubtitleFiles(const QStringList &files,
                                  const EncodingInfo &encoding) -> void
{
    QVector<SubtitleWithEncoding> subs(files.size());
    for (int i = 0; i < files.size(); ++i) {
        subs[i].file = files[i];
        subs[i].encoding = encoding;
    }
    d->addSubtitleFiles(subs);
}

auto PlayEngine::clearSubtitleFiles() -> void
{
    for (auto &track : d->params.sub_tracks()) {
        if (track.isExternal())
            d->mpv.tellAsync("sub-remove", track.id());
    }
    d->setInclusiveSubtitles(QVector<SubComp>());
}

auto PlayEngine::restore(const MrlState *params) -> void
{
    QMutexLocker l(&d->mutex);
    d->params.m_mutex = nullptr;
    d->params.blockSignals(true);
    d->params.copyFrom(params);
    d->params.blockSignals(false);
    d->params.notifyAll();
    d->params.m_mutex = &d->mutex;
}

auto PlayEngine::subtitleSelection() const -> QVector<SubComp>
{
    return d->sr->selection();
}

auto PlayEngine::default_() const -> const MrlState*
{
    return &d->default_;
}

auto PlayEngine::isMouseInButton() const -> bool
{
    return d->mouseOnButton && d->params.d->disc;
}

auto PlayEngine::isAudioOnly() const -> bool
{
    return d->audioOnly;
}

auto PlayEngine::visualizer() const -> AudioVisualizer*
{
    return d->ac->visualizer();
}

auto PlayEngine::currentVideoStreamName() const -> QByteArray
{
    QMutexLocker locker(&d->mutex);
    return d->playingVideo;
}

auto PlayEngine::currentAudioStreamTrack() const -> StreamTrack
{
    const auto track = d->params.audio_tracks().selection();
    return track ? *track : StreamTrack();
}

auto PlayEngine::currentSubtitleStreamTrack() const -> StreamTrack
{
    auto track = d->params.sub_tracks().selection();
    if (!track)
        track = d->params.sub_tracks_inclusive().selection();
    return track ? *track : StreamTrack();
}

auto PlayEngine::snapshot(bool osd) const -> QImage
{
    mpv_node values[2];
    values[0].format = MPV_FORMAT_STRING;
    values[0].u.string = const_cast<char*>("screenshot-raw");
    values[1].format = MPV_FORMAT_STRING;
    values[1].u.string = const_cast<char*>(osd ? "subtitles" : "video");

    mpv_node_list list;
    list.num = 2;
    list.keys = nullptr;
    list.values = values;

    mpv_node args;
    args.format = MPV_FORMAT_NODE_ARRAY;
    args.u.list = &list;

    mpv_node *res = new mpv_node;
    int error = mpv_command_node(d->mpv.handle(), &args, res);
    if (error != MPV_ERROR_SUCCESS) {
        delete res;
        return QImage();
    }

    Q_ASSERT(res->format == MPV_FORMAT_NODE_MAP);
    QSize s; int stride = 0;
    mpv_byte_array bytes { nullptr, 0 };
    for (int i = 0; i < res->u.list->num; ++i) {
        const char *key = res->u.list->keys[i];
        const auto &node = res->u.list->values[i];
        if (!qstrcmp(key, "w"))
            s.rwidth() = node.u.int64;
        else if (!qstrcmp(key, "h"))
            s.rheight() = node.u.int64;
        else if (!qstrcmp(key, "stride"))
            stride = node.u.int64;
        else if (!qstrcmp(key, "format"))
            {}
        else if (!qstrcmp(key, "data"))
            bytes = *node.u.ba;
    }
    return QImage((uchar*)bytes.data, s.width(), s.height(), stride, QImage::Format_RGB32,
                  [] (void *p) { auto res = (mpv_node*)p; mpv_free_node_contents(res); delete res;}, res);
}

auto PlayEngine::setVideoSettings(const VideoSettings &s) -> void
{
    d->mutex.lock();
    d->params.m_mutex = nullptr;
    const auto fbo = _Change(d->fboFormat, s.fboFormat);
    _Change(d->useIntrplDown, s.useIntrplDown);
    s.fill(&d->params);
    d->params.m_mutex = &d->mutex;
    d->mutex.unlock();

    if (fbo) {
        d->updateVideoRendererFboFormat();
        emit framebufferObjectFormatChanged(d->fboFormat);
    }
    d->updateVideoSubOptions();
}

auto PlayEngine::videoSettings() const -> VideoSettings
{
    VideoSettings s;
    s.fboFormat = d->fboFormat;
    s.hqDownscale = d->params.video_hq_downscaling();
    s.hqUpscale = d->params.video_hq_upscaling();
    s.dithering = d->params.video_dithering();
    s.chromaUpscaler = d->params.d->chroma[d->params.video_chroma_upscaler()];
    s.interpolator = d->params.d->intrpl[d->params.video_interpolator()];
    s.interpolatorDown = d->params.d->intrplDown[d->params.video_interpolator_down()];
    s.useIntrplDown = d->useIntrplDown;
    return s;
}

auto PlayEngine::lastSubtitleUpdatedTime() const -> int
{
    return d->sr->lastUpdatedTime();
}

auto PlayEngine::updateVideoGeometry() -> void
{
    d->vr->updateAll();
}

auto PlayEngine::videoScreenRect() const -> QRectF
{
    return d->vr->screenRect();
}
