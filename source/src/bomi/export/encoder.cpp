#include "encoder.hpp"
#include <QElapsedTimer>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
}

namespace {

const AVRational Clock{1, 90000};

auto avError(int e) -> QString
{
    char text[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(e, text, sizeof(text));
    return QString::fromUtf8(text);
}

struct FrameFree { void operator() (AVFrame *f) const { av_frame_free(&f); } };
using Frame = std::unique_ptr<AVFrame, FrameFree>;
struct PacketFree { void operator() (AVPacket *p) const { av_packet_free(&p); } };
using Packet = std::unique_ptr<AVPacket, PacketFree>;

} // namespace

struct Encoder::Data {
    AVFormatContext *out = nullptr, *in = nullptr; // in: only for the sound
    AVCodecContext *codec = nullptr;
    AVStream *video = nullptr, *audio = nullptr;
    AVPacket *packet = nullptr, *audioPacket = nullptr;
    int audioIndex = -1;
    // only when the sound is processed
    AVCodecContext *audioDecoder = nullptr, *audioEncoder = nullptr;
    AVFilterGraph *graph = nullptr;
    AVFilterContext *source = nullptr, *sink = nullptr;
    int64_t audioSamples = 0;
    bool audioDone = true, audioPending = false, header = false;
    double start = 0, end = 0;
    int64_t lastPts = -1;
    QSize size;

    std::thread thread;
    mutable std::mutex mutex;
    std::condition_variable cond;
    std::deque<Frame> queue, pool;
    static constexpr int Capacity = 6;
    bool finishing = false, canceled = false, failed = false;
    QString error;

    auto fail(const QString &what, int e) -> bool
    {
        std::lock_guard<std::mutex> l(mutex);
        if (error.isEmpty())
            error = what % ": "_a % avError(e);
        failed = true;
        cond.notify_all();
        return false;
    }
    auto openCodec(const QByteArray &name, double fps, int quality) -> int
    {
        const auto c = avcodec_find_encoder_by_name(name.constData());
        if (!c)
            return AVERROR_ENCODER_NOT_FOUND;
        avcodec_free_context(&codec);
        codec = avcodec_alloc_context3(c);
        codec->width = size.width();
        codec->height = size.height();
        codec->pix_fmt = AV_PIX_FMT_NV12;
        codec->time_base = Clock;
        const double rate = fps > 1 ? fps : 25;
        codec->framerate = av_d2q(rate, 100000);
        codec->gop_size = qRound(rate * 4);
        codec->color_range = AVCOL_RANGE_MPEG;
        codec->colorspace = AVCOL_SPC_BT709;
        codec->color_primaries = AVCOL_PRI_BT709;
        codec->color_trc = AVCOL_TRC_BT709;
        codec->chroma_sample_location = AVCHROMA_LOC_LEFT;
        if (out->oformat->flags & AVFMT_GLOBALHEADER)
            codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        AVDictionary *opts = nullptr;
        if (name.endsWith("_nvenc")) {
            av_dict_set(&opts, "preset", "p4", 0);
            av_dict_set(&opts, "tune", "hq", 0);
            av_dict_set(&opts, "rc", "vbr", 0);
            av_dict_set_int(&opts, "cq", quality, 0);
            av_dict_set(&opts, "spatial-aq", "1", 0);
            codec->bit_rate = 0;
        } else if (name.endsWith("_amf")) {
            av_dict_set(&opts, "usage", "transcoding", 0);
            av_dict_set(&opts, "quality", "balanced", 0);
            av_dict_set(&opts, "rc", "cqp", 0);
            for (auto key : { "qp_i", "qp_p" })
                av_dict_set_int(&opts, key, quality, 0);
        } else if (name.endsWith("_mf")) {
            av_dict_set(&opts, "hw_encoding", "1", 0);
            av_dict_set(&opts, "rate_control", "quality", 0);
            av_dict_set_int(&opts, "quality", qBound(1, 110 - quality * 2, 100), 0);
        } else if (name == "libx264") {
            av_dict_set(&opts, "preset", "veryfast", 0);
            av_dict_set_int(&opts, "crf", quality, 0);
            codec->thread_count = 0;
        }
        const int e = avcodec_open2(codec, c, &opts);
        av_dict_free(&opts);
        return e;
    }
    // decoder -> filters -> AAC
    auto openAudio(const QByteArray &filter) -> int
    {
        const auto from = in->streams[audioIndex];
        const auto decoder = avcodec_find_decoder(from->codecpar->codec_id);
        const auto encoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (!decoder || !encoder)
            return AVERROR_DECODER_NOT_FOUND;
        audioDecoder = avcodec_alloc_context3(decoder);
        avcodec_parameters_to_context(audioDecoder, from->codecpar);
        audioDecoder->pkt_timebase = from->time_base;
        int e = avcodec_open2(audioDecoder, decoder, nullptr);
        if (e < 0)
            return e;
        if (audioDecoder->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
            av_channel_layout_default(&audioDecoder->ch_layout, audioDecoder->ch_layout.nb_channels);
        char layout[128] = {0};
        av_channel_layout_describe(&audioDecoder->ch_layout, layout, sizeof(layout));
        const int rate = qBound(8000, audioDecoder->sample_rate, 48000);
        const QByteArray args = "time_base=1/" + QByteArray::number(audioDecoder->sample_rate)
                + ":sample_rate=" + QByteArray::number(audioDecoder->sample_rate)
                + ":sample_fmt=" + av_get_sample_fmt_name(audioDecoder->sample_fmt) + ":channel_layout=" + QByteArray(layout);
        // aresample: fills gaps and cuts overlaps, so the sound can't drift away from the picture
        const QByteArray chain = "[in]" + (filter.isEmpty() ? QByteArray("anull") : filter)
                + ",aresample=" + QByteArray::number(rate) + ":async=1000:first_pts=0,aformat=sample_fmts=fltp,asetnsamples=1024[out]";
        graph = avfilter_graph_alloc();
        AVFilterInOut *inputs = avfilter_inout_alloc(), *outputs = avfilter_inout_alloc();
        e = avfilter_graph_create_filter(&source, avfilter_get_by_name("abuffer"), "src", args.constData(), nullptr, graph);
        if (e >= 0)
            e = avfilter_graph_create_filter(&sink, avfilter_get_by_name("abuffersink"), "sink", nullptr, nullptr, graph);
        if (e >= 0) {
            outputs->name = av_strdup("in");
            outputs->filter_ctx = source;
            inputs->name = av_strdup("out");
            inputs->filter_ctx = sink;
            e = avfilter_graph_parse_ptr(graph, chain.constData(), &inputs, &outputs, nullptr);
        }
        if (e >= 0)
            e = avfilter_graph_config(graph, nullptr);
        avfilter_inout_free(&inputs);
        avfilter_inout_free(&outputs);
        if (e < 0)
            return e;
        audioEncoder = avcodec_alloc_context3(encoder);
        audioEncoder->sample_rate = av_buffersink_get_sample_rate(sink);
        audioEncoder->sample_fmt = AV_SAMPLE_FMT_FLTP;
        av_buffersink_get_ch_layout(sink, &audioEncoder->ch_layout);
        audioEncoder->time_base = { 1, audioEncoder->sample_rate };
        audioEncoder->bit_rate = 96000 * qMax(1, audioEncoder->ch_layout.nb_channels);
        if (out->oformat->flags & AVFMT_GLOBALHEADER)
            audioEncoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        return avcodec_open2(audioEncoder, encoder, nullptr);
    }
    auto encodeAudio(AVFrame *frame) -> bool
    {
        if (frame) {
            frame->pts = audioSamples;
            audioSamples += frame->nb_samples;
        }
        int e = avcodec_send_frame(audioEncoder, frame);
        if (e < 0)
            return fail(u"The sound could not be encoded"_q, e);
        Packet packet(av_packet_alloc());
        while ((e = avcodec_receive_packet(audioEncoder, packet.get())) >= 0) {
            av_packet_rescale_ts(packet.get(), audioEncoder->time_base, audio->time_base);
            packet->stream_index = audio->index;
            e = av_interleaved_write_frame(out, packet.get());
            if (e < 0)
                return fail(u"Could not write the sound"_q, e);
        }
        return true;
    }
    auto filterAudio(AVFrame *decoded) -> bool // nullptr: the end
    {
        int e = av_buffersrc_add_frame(source, decoded);
        if (e < 0)
            return fail(u"The sound could not be processed"_q, e);
        Frame frame(av_frame_alloc());
        while ((e = av_buffersink_get_frame(sink, frame.get())) >= 0) {
            if (!encodeAudio(frame.get()))
                return false;
            av_frame_unref(frame.get());
        }
        return true;
    }
    auto processAudio(const AVPacket *packet) -> bool // nullptr: the end
    {
        if (avcodec_send_packet(audioDecoder, packet) < 0 && packet)
            return true; // damaged data: go on with the next
        Frame frame(av_frame_alloc());
        while (avcodec_receive_frame(audioDecoder, frame.get()) >= 0) {
            const auto from = in->streams[audioIndex];
            const auto ts = frame->best_effort_timestamp;
            if (ts != AV_NOPTS_VALUE) // relative to the start of the export
                frame->pts = av_rescale_q(ts, from->time_base, { 1, audioDecoder->sample_rate })
                        - qRound64((base() + start) * audioDecoder->sample_rate);
            if (!filterAudio(frame.get()))
                return false;
            av_frame_unref(frame.get());
        }
        return packet || (filterAudio(nullptr) && encodeAudio(nullptr));
    }
    auto base() const -> double { return in->start_time != AV_NOPTS_VALUE ? in->start_time / double(AV_TIME_BASE) : 0; }
    // sound up to this time of the exported video
    auto copyAudio(double until) -> bool
    {
        while (!audioDone) {
            const auto from = audioIndex >= 0 ? in->streams[audioIndex] : nullptr;
            if (!audioPending) {
                const int e = av_read_frame(in, audioPacket);
                if (e < 0) {
                    audioDone = true;
                    break;
                }
                if (audioPacket->stream_index != audioIndex) {
                    av_packet_unref(audioPacket);
                    continue;
                }
                audioPending = true;
            }
            const auto ts = audioPacket->pts != AV_NOPTS_VALUE ? audioPacket->pts : audioPacket->dts;
            const double time = ts == AV_NOPTS_VALUE ? -1 : ts * av_q2d(from->time_base) - base();
            if (time < start || (end > 0 && time >= end)) {
                audioDone = end > 0 && time >= end;
                av_packet_unref(audioPacket);
                audioPending = false;
                continue;
            }
            if (time - start > until)
                return true;
            if (audioDecoder) {
                const bool ok = processAudio(audioPacket);
                av_packet_unref(audioPacket);
                audioPending = false;
                if (!ok)
                    return false;
                continue;
            }
            const auto shift = av_rescale_q(qRound64((base() + start) * AV_TIME_BASE), { 1, AV_TIME_BASE }, from->time_base);
            if (audioPacket->pts != AV_NOPTS_VALUE) audioPacket->pts -= shift;
            if (audioPacket->dts != AV_NOPTS_VALUE) audioPacket->dts -= shift;
            av_packet_rescale_ts(audioPacket, from->time_base, audio->time_base);
            audioPacket->stream_index = audio->index;
            audioPacket->pos = -1;
            audioPending = false;
            const int e = av_interleaved_write_frame(out, audioPacket);
            if (e < 0)
                return fail(u"Could not write the sound"_q, e);
        }
        return true;
    }
    auto encode(AVFrame *frame) -> bool // nullptr: the end
    {
        int e = avcodec_send_frame(codec, frame);
        if (e < 0)
            return fail(u"The encoder failed"_q, e);
        while ((e = avcodec_receive_packet(codec, packet)) >= 0) {
            const double time = packet->pts * av_q2d(codec->time_base);
            av_packet_rescale_ts(packet, codec->time_base, video->time_base);
            packet->stream_index = video->index;
            e = av_interleaved_write_frame(out, packet);
            if (e < 0)
                return fail(u"Could not write the file"_q, e);
            if (!copyAudio(time + 0.5))
                return false;
        }
        return e == AVERROR(EAGAIN) || e == AVERROR_EOF || fail(u"The encoder failed"_q, e);
    }
    auto run() -> void
    {
        for (;;) {
            Frame frame;
            {
                std::unique_lock<std::mutex> l(mutex);
                cond.wait(l, [this] () { return !queue.empty() || finishing || canceled; });
                if (canceled)
                    return;
                if (queue.empty())
                    break;
                frame = std::move(queue.front());
                queue.pop_front();
            }
            if (!encode(frame.get()))
                return;
            {
                std::lock_guard<std::mutex> l(mutex);
                pool.push_back(std::move(frame));
            }
            cond.notify_all();
        }
        if (!encode(nullptr) || !copyAudio(1e12) || (audioDecoder && !processAudio(nullptr)))
            return;
        const int e = av_write_trailer(out);
        if (e < 0)
            fail(u"Could not write the file"_q, e);
    }
};

auto Encoder::probe(const QString &path) -> Input
{
    Input input;
    AVFormatContext *in = nullptr;
    int e = avformat_open_input(&in, path.toUtf8().constData(), nullptr, nullptr);
    if (e >= 0)
        e = avformat_find_stream_info(in, nullptr);
    const int i = e >= 0 ? av_find_best_stream(in, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0) : e;
    if (i < 0)
        input.error = "The video could not be opened: "_a % avError(i);
    else if (in->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)
        input.error = u"This file only has sound and a cover picture"_q;
    else {
        const auto s = in->streams[i];
        const auto sar = av_guess_sample_aspect_ratio(in, s, nullptr);
        input.size = input.coded = QSize(s->codecpar->width, s->codecpar->height);
        if (sar.num > 0 && sar.den > 0 && sar.num != sar.den) // exported with square pixels
            input.size.setWidth(qRound(input.size.width() * av_q2d(sar)));
        const auto matrix = av_packet_side_data_get(s->codecpar->coded_side_data, s->codecpar->nb_coded_side_data,
                                                    AV_PKT_DATA_DISPLAYMATRIX);
        if (matrix && matrix->size >= 9 * 4) {
            const double angle = av_display_rotation_get(reinterpret_cast<const int32_t*>(matrix->data));
            if (!qIsNaN(angle))
                input.rotation = ((qRound(-angle / 90) * 90) % 360 + 360) % 360;
        }
        if (input.rotation % 180)
            input.size.transpose();
        input.fps = av_q2d(s->avg_frame_rate.num ? s->avg_frame_rate : s->r_frame_rate);
        if (in->duration != AV_NOPTS_VALUE)
            input.duration = in->duration / double(AV_TIME_BASE);
        for (unsigned k = 0; k < in->nb_streams; ++k) {
            const auto t = in->streams[k];
            const auto type = t->codecpar->codec_type;
            if (type != AVMEDIA_TYPE_AUDIO && type != AVMEDIA_TYPE_SUBTITLE)
                continue;
            auto &list = type == AVMEDIA_TYPE_AUDIO ? input.audio : input.subtitles;
            QStringList name { QString::number(list.size() + 1) };
            for (auto key : { "language", "title" })
                if (const auto entry = av_dict_get(t->metadata, key, nullptr, 0))
                    name.push_back(QString::fromUtf8(entry->value));
            name.push_back(QString::fromLatin1(avcodec_get_name(t->codecpar->codec_id)));
            list.push_back(name.join(u", "_q));
        }
    }
    avformat_close_input(&in);
    return input;
}

Encoder::Encoder(): d(new Data) { }

Encoder::~Encoder()
{
    {
        std::lock_guard<std::mutex> l(d->mutex);
        d->canceled = true;
    }
    d->cond.notify_all();
    if (d->thread.joinable())
        d->thread.join();
    avcodec_free_context(&d->codec);
    avcodec_free_context(&d->audioDecoder);
    avcodec_free_context(&d->audioEncoder);
    avfilter_graph_free(&d->graph);
    av_packet_free(&d->packet);
    av_packet_free(&d->audioPacket);
    avformat_close_input(&d->in);
    if (d->out) {
        avio_closep(&d->out->pb);
        avformat_free_context(d->out);
    }
    delete d;
}

auto Encoder::open(const ExportJob &job, const QSize &size, const QString &gpuVendor) -> QString
{
    d->size = size;
    d->start = job.start;
    d->end = job.end;
    const auto path = job.output.toUtf8();
    int e = avformat_alloc_output_context2(&d->out, nullptr, nullptr, path.constData());
    if (e < 0)
        return "This file type is not supported: "_a % avError(e);

    QList<QByteArray> encoders;
    if (!job.encoder.isEmpty())
        encoders << job.encoder.toLatin1();
    else if (gpuVendor.contains("nvidia"_a, Qt::CaseInsensitive))
        encoders << "h264_nvenc" << "h264_mf" << "libx264";
    else if (gpuVendor.contains("ati "_a, Qt::CaseInsensitive) || gpuVendor.contains("amd"_a, Qt::CaseInsensitive))
        encoders << "h264_amf" << "h264_mf" << "libx264";
    else
        encoders << "h264_mf" << "libx264";
    for (auto &name : encoders) {
        e = d->openCodec(name, job.fps, job.quality);
        if (e >= 0)
            break;
        qWarning("encoder %s: %s", name.constData(), avError(e).toLatin1().constData());
    }
    if (e < 0)
        return "No encoder works: "_a % avError(e);
    d->video = avformat_new_stream(d->out, nullptr);
    avcodec_parameters_from_context(d->video->codecpar, d->codec);
    d->video->time_base = Clock;
    d->video->avg_frame_rate = d->codec->framerate;

    if (job.audioTrack >= 0 && avformat_open_input(&d->in, job.input.toUtf8().constData(), nullptr, nullptr) >= 0
            && avformat_find_stream_info(d->in, nullptr) >= 0) {
        int track = 0;
        for (unsigned i = 0; i < d->in->nb_streams && d->audioIndex < 0; ++i)
            if (d->in->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && track++ == job.audioTrack)
                d->audioIndex = int(i);
        if (d->audioIndex >= 0) {
            const auto from = d->in->streams[d->audioIndex];
            for (unsigned i = 0; i < d->in->nb_streams; ++i)
                if (int(i) != d->audioIndex)
                    d->in->streams[i]->discard = AVDISCARD_ALL;
            d->audio = avformat_new_stream(d->out, nullptr);
            const bool copy = job.audioFilter.isEmpty()
                    && avformat_query_codec(d->out->oformat, from->codecpar->codec_id, FF_COMPLIANCE_NORMAL) == 1;
            if (copy) {
                avcodec_parameters_copy(d->audio->codecpar, from->codecpar);
                d->audio->codecpar->codec_tag = 0;
                d->audio->time_base = from->time_base;
            } else {
                e = d->openAudio(job.audioFilter);
                if (e < 0)
                    return "The sound can't be processed: "_a % avError(e);
                avcodec_parameters_from_context(d->audio->codecpar, d->audioEncoder);
                d->audio->time_base = d->audioEncoder->time_base;
            }
            d->audioDone = false;
            if (job.start > 0) {
                const auto base = d->in->start_time != AV_NOPTS_VALUE ? d->in->start_time : 0;
                av_seek_frame(d->in, -1, base + qRound64(job.start * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
            }
        }
    }
    e = avio_open(&d->out->pb, path.constData(), AVIO_FLAG_WRITE);
    if (e >= 0)
        e = avformat_write_header(d->out, nullptr);
    if (e < 0)
        return "Could not create the file: "_a % avError(e);
    d->packet = av_packet_alloc();
    d->audioPacket = av_packet_alloc();
    d->thread = std::thread([this] () { d->run(); });
    return QString();
}

auto Encoder::push(const uchar *nv12, double pts, double *copy, double *wait) -> bool
{
    QElapsedTimer t; t.start();
    Frame frame;
    {
        std::unique_lock<std::mutex> l(d->mutex);
        d->cond.wait(l, [this] () { return int(d->queue.size()) < Data::Capacity || d->failed; });
        if (d->failed)
            return false;
        if (!d->pool.empty()) {
            frame = std::move(d->pool.front());
            d->pool.pop_front();
        }
    }
    *wait += t.nsecsElapsed() * 1e-6;
    t.restart();
    const int w = d->size.width(), h = d->size.height();
    // the encoder may still use the frame's memory for a while: then this makes a new one
    if (!frame || !av_frame_is_writable(frame.get())) {
        frame.reset(av_frame_alloc());
        frame->format = AV_PIX_FMT_NV12;
        frame->width = w;
        frame->height = h;
        const int e = av_frame_get_buffer(frame.get(), 0);
        if (e < 0)
            return d->fail(u"Not enough memory"_q, e);
    }
    av_image_copy_plane(frame->data[0], frame->linesize[0], nv12, w, w, h);
    av_image_copy_plane(frame->data[1], frame->linesize[1], nv12 + w * h, w, w, h / 2);
    frame->color_range = AVCOL_RANGE_MPEG;
    frame->colorspace = AVCOL_SPC_BT709;
    frame->color_primaries = AVCOL_PRI_BT709;
    frame->color_trc = AVCOL_TRC_BT709;
    frame->pict_type = AV_PICTURE_TYPE_NONE;
    auto ts = qRound64(pts / av_q2d(Clock));
    if (ts <= d->lastPts)
        ts = d->lastPts + 1;
    frame->pts = d->lastPts = ts;
    *copy += t.nsecsElapsed() * 1e-6;
    {
        std::lock_guard<std::mutex> l(d->mutex);
        d->queue.push_back(std::move(frame));
    }
    d->cond.notify_all();
    return true;
}

auto Encoder::finish() -> bool
{
    {
        std::lock_guard<std::mutex> l(d->mutex);
        d->finishing = true;
    }
    d->cond.notify_all();
    if (d->thread.joinable())
        d->thread.join();
    return !d->failed;
}

auto Encoder::error() const -> QString
{
    std::lock_guard<std::mutex> l(d->mutex);
    return d->error;
}

auto Encoder::name() const -> QString { return QString::fromLatin1(d->codec->codec->name); }
