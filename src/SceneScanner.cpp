// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#include "SceneScanner.h"

#include <QtCore/QByteArray>
#include <QtCore/QDebug>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>

#include <algorithm>
#include <cmath>
#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
}

namespace {

QString avError(int code)
{
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    av_make_error_string(buffer, sizeof buffer, code);
    return QString::fromUtf8(buffer);
}

struct FormatDeleter {
    void operator()(AVFormatContext *ctx) const { avformat_close_input(&ctx); }
};
struct CodecDeleter {
    void operator()(AVCodecContext *ctx) const { avcodec_free_context(&ctx); }
};
struct GraphDeleter {
    void operator()(AVFilterGraph *graph) const { avfilter_graph_free(&graph); }
};
struct FrameDeleter {
    void operator()(AVFrame *frame) const { av_frame_free(&frame); }
};
struct PacketDeleter {
    void operator()(AVPacket *packet) const { av_packet_free(&packet); }
};
struct BufferDeleter {
    void operator()(AVBufferRef *ref) const { av_buffer_unref(&ref); }
};

using FormatPtr = std::unique_ptr<AVFormatContext, FormatDeleter>;
using CodecPtr = std::unique_ptr<AVCodecContext, CodecDeleter>;
using GraphPtr = std::unique_ptr<AVFilterGraph, GraphDeleter>;
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;
using BufferPtr = std::unique_ptr<AVBufferRef, BufferDeleter>;

// An open container and the video stream worth scanning in it.
struct Input
{
    FormatPtr format;
    int stream = -1;
    // mpv's timeline starts at the container start time (trap 6). Every time
    // the scan reports is on that timeline, so a click seeks where it says.
    double startSeconds = 0.0;
    double durationSeconds = 0.0;
};

bool openInput(const QString &path, Input *input, QString *error)
{
    // UTF-8 on every platform, not the local 8-bit codepage. SubtitleExtractor
    // explains why: a Windows codepage cannot spell every file name.
    const QByteArray utf8Path = path.toUtf8();
    AVFormatContext *raw = nullptr;
    int rc = avformat_open_input(&raw, utf8Path.constData(), nullptr, nullptr);
    if (rc < 0) {
        *error = QStringLiteral("cannot open %1: %2")
                     .arg(QFileInfo(path).fileName(), avError(rc));
        return false;
    }
    input->format.reset(raw);

    rc = avformat_find_stream_info(raw, nullptr);
    if (rc < 0) {
        *error = QStringLiteral("no stream info: %1").arg(avError(rc));
        return false;
    }

    input->stream = -1;
    for (unsigned i = 0; i < raw->nb_streams; ++i) {
        AVStream *st = raw->streams[i];
        // Cover art is a video stream of one frame. It has no scenes.
        const bool picture = st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO
                             && !(st->disposition & AV_DISPOSITION_ATTACHED_PIC);
        if (picture && input->stream < 0)
            input->stream = int(i);
        else
            st->discard = AVDISCARD_ALL;
    }
    if (input->stream < 0) {
        *error = QStringLiteral("no video");
        return false;
    }

    input->startSeconds =
        raw->start_time != AV_NOPTS_VALUE ? double(raw->start_time) / AV_TIME_BASE : 0.0;
    input->durationSeconds =
        raw->duration > 0 ? double(raw->duration) / AV_TIME_BASE : 0.0;
    return true;
}

// The hardware device types worth trying, best first. Each platform reaches
// only its own: av_hwdevice_ctx_create fails at once for the others.
constexpr AVHWDeviceType kDevicePreference[] = {
    AV_HWDEVICE_TYPE_VAAPI,
    AV_HWDEVICE_TYPE_CUDA,
    AV_HWDEVICE_TYPE_D3D11VA,
    AV_HWDEVICE_TYPE_D3D12VA,
    AV_HWDEVICE_TYPE_VIDEOTOOLBOX,
    AV_HWDEVICE_TYPE_DXVA2,
};

// The pixel format the hardware decoder produces, read back by getFormat.
struct HardwareChoice
{
    AVPixelFormat pixelFormat = AV_PIX_FMT_NONE;
};

AVPixelFormat getFormat(AVCodecContext *ctx, const AVPixelFormat *offered)
{
    const auto *choice = static_cast<const HardwareChoice *>(ctx->opaque);
    for (const AVPixelFormat *f = offered; *f != AV_PIX_FMT_NONE; ++f) {
        if (choice && *f == choice->pixelFormat)
            return *f;
    }
    // The card cannot take this stream, a 4:4:4 profile for example. The
    // decoder then decodes in software, and decodePass sees it on the first
    // frame.
    return avcodec_default_get_format(ctx, offered);
}

// Opens a hardware device the decoder can use. Null when there is none.
BufferPtr openHardware(const AVCodec *codec, HardwareChoice *choice, AVHWDeviceType *type)
{
    for (AVHWDeviceType wanted : kDevicePreference) {
        for (int i = 0;; ++i) {
            const AVCodecHWConfig *config = avcodec_get_hw_config(codec, i);
            if (!config)
                break;
            if (config->device_type != wanted
                || !(config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
                continue;
            AVBufferRef *device = nullptr;
            if (av_hwdevice_ctx_create(&device, wanted, nullptr, nullptr, 0) < 0)
                break;
            choice->pixelFormat = config->pix_fmt;
            *type = wanted;
            return BufferPtr(device);
        }
    }
    return {};
}

// Shrinks every decoded frame to 64x36 grey, wherever the frame lives.
class Shrinker
{
public:
    // False when the graph cannot be built for this frame. For a hardware
    // frame that means the scan should fall back to software.
    bool push(AVFrame *frame, const AVRational &timeBase, QString *error)
    {
        if (!m_graph || frame->width != m_width || frame->height != m_height
            || frame->format != m_format) {
            if (!build(frame, timeBase, error))
                return false;
        }
        const int rc = av_buffersrc_add_frame_flags(m_source, frame,
                                                     AV_BUFFERSRC_FLAG_KEEP_REF);
        if (rc < 0) {
            *error = QStringLiteral("filter input: %1").arg(avError(rc));
            return false;
        }
        return true;
    }

    void flush()
    {
        if (m_source)
            (void)av_buffersrc_add_frame_flags(m_source, nullptr, 0);
    }

    // Takes the next grey frame, if one is ready.
    bool pull(AVFrame *out)
    {
        return m_sink && av_buffersink_get_frame(m_sink, out) >= 0;
    }

private:
    bool build(AVFrame *frame, const AVRational &timeBase, QString *error)
    {
        m_graph.reset(avfilter_graph_alloc());
        m_source = nullptr;
        m_sink = nullptr;
        if (!m_graph) {
            *error = QStringLiteral("out of memory");
            return false;
        }
        // The frames are 64x36. More threads cost more than they save.
        m_graph->nb_threads = 1;

        m_source = avfilter_graph_alloc_filter(m_graph.get(),
                                               avfilter_get_by_name("buffer"), "in");
        m_sink = avfilter_graph_alloc_filter(m_graph.get(),
                                             avfilter_get_by_name("buffersink"), "out");
        if (!m_source || !m_sink) {
            *error = QStringLiteral("cannot create filters");
            return false;
        }

        AVBufferSrcParameters *params = av_buffersrc_parameters_alloc();
        params->format = frame->format;
        params->width = frame->width;
        params->height = frame->height;
        params->time_base = timeBase;
        params->sample_aspect_ratio = frame->sample_aspect_ratio;
        params->hw_frames_ctx = frame->hw_frames_ctx;
        // Declared up front, or the source logs a property change on the
        // first frame of every scan.
        params->color_space = frame->colorspace;
        params->color_range = frame->color_range;
        int rc = av_buffersrc_parameters_set(m_source, params);
        av_free(params);
        if (rc >= 0)
            rc = avfilter_init_str(m_source, nullptr);
        if (rc >= 0)
            rc = avfilter_init_str(m_sink, nullptr);
        if (rc < 0) {
            *error = QStringLiteral("filter setup: %1").arg(avError(rc));
            return false;
        }

        const QByteArray chain = chainFor(frame);
        AVFilterInOut *outputs = avfilter_inout_alloc();
        AVFilterInOut *inputs = avfilter_inout_alloc();
        outputs->name = av_strdup("in");
        outputs->filter_ctx = m_source;
        inputs->name = av_strdup("out");
        inputs->filter_ctx = m_sink;
        rc = avfilter_graph_parse_ptr(m_graph.get(), chain.constData(), &inputs, &outputs,
                                      nullptr);
        avfilter_inout_free(&inputs);
        avfilter_inout_free(&outputs);
        if (rc >= 0)
            rc = avfilter_graph_config(m_graph.get(), nullptr);
        if (rc < 0) {
            *error = QStringLiteral("filter graph '%1': %2")
                         .arg(QString::fromLatin1(chain), avError(rc));
            m_graph.reset();
            return false;
        }

        m_width = frame->width;
        m_height = frame->height;
        m_format = frame->format;
        return true;
    }

    // The filter chain for one kind of frame.
    static QByteArray chainFor(const AVFrame *frame)
    {
        const QByteArray size = QByteArray::number(SceneDetector::kWidth) + ':'
                                + QByteArray::number(SceneDetector::kHeight);
        if (!frame->hw_frames_ctx)
            return "scale=" + size + ":flags=area,format=gray";

        const auto *frames =
            reinterpret_cast<const AVHWFramesContext *>(frame->hw_frames_ctx->data);
        // VAAPI shrinks on the card, so only 64x36 crosses the bus. A 1080p
        // frame downloaded whole is 3 MB, and at 70x real time that copy is
        // the bottleneck.
        if (frames->device_ctx->type == AV_HWDEVICE_TYPE_VAAPI)
            return "scale_vaapi=w=" + QByteArray::number(SceneDetector::kWidth)
                   + ":h=" + QByteArray::number(SceneDetector::kHeight)
                   + ":format=nv12,hwdownload,format=nv12,format=gray";
        // Elsewhere the decode is still on the card, and the frame is copied
        // back whole and shrunk here.
        const char *software = av_get_pix_fmt_name(frames->sw_format);
        return QByteArray("hwdownload,format=") + (software ? software : "nv12")
               + ",scale=" + size + ":flags=area,format=gray";
    }

    GraphPtr m_graph;
    AVFilterContext *m_source = nullptr;
    AVFilterContext *m_sink = nullptr;
    int m_width = 0;
    int m_height = 0;
    int m_format = AV_PIX_FMT_NONE;
};

} // namespace

SceneScanner::SceneScanner(QObject *parent) : QObject(parent)
{
}

void SceneScanner::forget(const QString &mediaPath)
{
    m_cache.remove(mediaPath);
}

void SceneScanner::scan(const QString &mediaPath, int requestId,
                        const SceneScanOptions &options)
{
    if (cancelled(requestId))
        return;

    QElapsedTimer elapsed;
    elapsed.start();

    if (m_cacheEnabled) {
        SceneFrames frames;
        QString decoder;
        if (m_cache.load(mediaPath, &frames, &decoder)) {
            emit finished(requestId, frames, decoder, true);
            return;
        }
    }

    QString error;
    QVector<double> keyframes;
    if (!keyframePass(mediaPath, requestId, &keyframes, &error)) {
        if (!cancelled(requestId))
            emit failed(requestId, error);
        return;
    }
    if (cancelled(requestId))
        return;
    emit keyframesFound(requestId, keyframes);

    const bool software = options.decoder == QLatin1String("software");
    const bool hardwareOnly = options.decoder == QLatin1String("hardware");

    SceneFrames frames;
    QString decoder;
    PassResult result = PassResult::NoHardware;
    if (!software) {
        result = decodePass(mediaPath, requestId, true, hardwareOnly, options.threads,
                            &frames, &decoder, &error);
        if (result == PassResult::NoHardware || result == PassResult::HardwareFailed) {
            qInfo().noquote() << "scenes: hardware decode unavailable:"
                              << (error.isEmpty() ? QStringLiteral("no device") : error);
            if (hardwareOnly) {
                emit failed(requestId,
                            QStringLiteral("the graphics card cannot decode this file"));
                return;
            }
        }
    }
    if (software || result == PassResult::NoHardware
        || result == PassResult::HardwareFailed) {
        frames.clear();
        error.clear();
        result = decodePass(mediaPath, requestId, false, false, options.threads, &frames,
                            &decoder, &error);
    }

    if (result == PassResult::Cancelled || cancelled(requestId))
        return;
    if (result != PassResult::Done) {
        emit failed(requestId, error);
        return;
    }

    qInfo().noquote() << "scenes:" << frames.size() << "frames by" << decoder << "in"
                      << elapsed.elapsed() << "ms";
    if (m_cacheEnabled)
        m_cache.store(mediaPath, frames, decoder);
    emit finished(requestId, frames, decoder, false);
}

bool SceneScanner::keyframePass(const QString &path, int requestId,
                                QVector<double> *seconds, QString *error)
{
    Input input;
    if (!openInput(path, &input, error))
        return false;

    const AVRational timeBase = input.format->streams[input.stream]->time_base;
    PacketPtr packet(av_packet_alloc());
    while (av_read_frame(input.format.get(), packet.get()) >= 0) {
        if (cancelled(requestId))
            return true;
        if (packet->stream_index == input.stream && (packet->flags & AV_PKT_FLAG_KEY)) {
            const int64_t ts = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
            if (ts != AV_NOPTS_VALUE)
                seconds->append(ts * av_q2d(timeBase) - input.startSeconds);
        }
        av_packet_unref(packet.get());
    }
    std::sort(seconds->begin(), seconds->end());
    return true;
}

SceneScanner::PassResult SceneScanner::decodePass(const QString &path, int requestId,
                                                  bool hardware, bool hardwareOnly,
                                                  int threads, SceneFrames *frames,
                                                  QString *decoder, QString *error)
{
    Input input;
    if (!openInput(path, &input, error))
        return PassResult::Failed;

    AVStream *stream = input.format->streams[input.stream];
    const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) {
        *error = QStringLiteral("no decoder for this video");
        return PassResult::Failed;
    }

    CodecPtr ctx(avcodec_alloc_context3(codec));
    if (!ctx || avcodec_parameters_to_context(ctx.get(), stream->codecpar) < 0) {
        *error = QStringLiteral("decoder setup failed");
        return PassResult::Failed;
    }
    ctx->pkt_timebase = stream->time_base;
    ctx->thread_count = std::max(0, threads);

    HardwareChoice choice;
    AVHWDeviceType deviceType = AV_HWDEVICE_TYPE_NONE;
    BufferPtr device;
    if (hardware) {
        device = openHardware(codec, &choice, &deviceType);
        if (!device)
            return PassResult::NoHardware;
        ctx->hw_device_ctx = av_buffer_ref(device.get());
        ctx->opaque = &choice;
        ctx->get_format = getFormat;
    }

    int rc = avcodec_open2(ctx.get(), codec, nullptr);
    if (rc < 0) {
        *error = QStringLiteral("cannot open decoder: %1").arg(avError(rc));
        return hardware ? PassResult::HardwareFailed : PassResult::Failed;
    }

    *decoder = hardware ? QString::fromUtf8(av_hwdevice_get_type_name(deviceType))
                        : QStringLiteral("software");

    const AVRational timeBase = stream->time_base;
    Shrinker shrinker;
    PacketPtr packet(av_packet_alloc());
    FramePtr decoded(av_frame_alloc());
    FramePtr grey(av_frame_alloc());
    QByteArray previous;
    bool checkedFirstFrame = false;
    int lastPercent = -1;

    // Takes every grey frame the filter has ready and measures it.
    auto drainGrey = [&] {
        while (shrinker.pull(grey.get())) {
            const int w = std::min(grey->width, SceneDetector::kWidth);
            const int h = std::min(grey->height, SceneDetector::kHeight);
            QByteArray current(SceneDetector::kWidth * SceneDetector::kHeight, '\0');
            for (int y = 0; y < h; ++y)
                std::copy_n(grey->data[0] + std::ptrdiff_t(y) * grey->linesize[0], w,
                            current.data() + y * SceneDetector::kWidth);

            SceneFrame frame;
            const double t = grey->pts != AV_NOPTS_VALUE
                                 ? grey->pts * av_q2d(timeBase) - input.startSeconds
                                 : (frames->isEmpty() ? 0.0 : frames->constLast().ms / 1000.0);
            frame.ms = qint32(std::lround(std::max(0.0, t) * 1000.0));
            frame.keyframe = (grey->flags & AV_FRAME_FLAG_KEY) != 0;
            if (!previous.isEmpty()) {
                frame.mafd = SceneDetector::mafd(
                    reinterpret_cast<const std::uint8_t *>(previous.constData()),
                    SceneDetector::kWidth,
                    reinterpret_cast<const std::uint8_t *>(current.constData()),
                    SceneDetector::kWidth, SceneDetector::kWidth, SceneDetector::kHeight);
            }
            previous = current;
            frames->append(frame);
            av_frame_unref(grey.get());
        }
    };

    // Feeds every frame the decoder has ready through the shrinker.
    auto drainDecoder = [&]() -> PassResult {
        for (;;) {
            rc = avcodec_receive_frame(ctx.get(), decoded.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF)
                return PassResult::Done;
            if (rc < 0) {
                // One bad frame is not worth stopping for. A card that cannot
                // produce the first one is.
                if (hardware && frames->isEmpty()) {
                    *error = QStringLiteral("decode: %1").arg(avError(rc));
                    return PassResult::HardwareFailed;
                }
                return PassResult::Done;
            }
            if (!checkedFirstFrame) {
                checkedFirstFrame = true;
                if (hardware && decoded->format != choice.pixelFormat) {
                    // getFormat fell back: the card declined this stream.
                    if (hardwareOnly) {
                        *error = QStringLiteral("the card declined this stream");
                        return PassResult::NoHardware;
                    }
                    *decoder = QStringLiteral("software");
                }
            }
            decoded->pts = decoded->best_effort_timestamp;
            QString filterError;
            if (!shrinker.push(decoded.get(), timeBase, &filterError)) {
                const bool onCard = decoded->hw_frames_ctx != nullptr;
                av_frame_unref(decoded.get());
                *error = filterError;
                return onCard ? PassResult::HardwareFailed : PassResult::Failed;
            }
            av_frame_unref(decoded.get());
            drainGrey();
        }
    };

    while (av_read_frame(input.format.get(), packet.get()) >= 0) {
        if (cancelled(requestId))
            return PassResult::Cancelled;
        if (packet->stream_index != input.stream) {
            av_packet_unref(packet.get());
            continue;
        }

        if (input.durationSeconds > 0.0 && packet->pts != AV_NOPTS_VALUE) {
            const double at = packet->pts * av_q2d(timeBase) - input.startSeconds;
            const int percent = std::clamp(int(at * 100.0 / input.durationSeconds), 0, 99);
            if (percent != lastPercent) {
                lastPercent = percent;
                emit progress(requestId, percent);
            }
        }

        rc = avcodec_send_packet(ctx.get(), packet.get());
        av_packet_unref(packet.get());
        if (rc < 0 && rc != AVERROR(EAGAIN)) {
            if (hardware && frames->isEmpty()) {
                *error = QStringLiteral("decode: %1").arg(avError(rc));
                return PassResult::HardwareFailed;
            }
            continue;  // a damaged packet; the next keyframe recovers
        }
        const PassResult drained = drainDecoder();
        if (drained != PassResult::Done)
            return drained;
    }

    avcodec_send_packet(ctx.get(), nullptr);
    const PassResult drained = drainDecoder();
    if (drained != PassResult::Done)
        return drained;
    shrinker.flush();
    drainGrey();

    if (frames->isEmpty()) {
        *error = QStringLiteral("no frames decoded");
        return hardware ? PassResult::HardwareFailed : PassResult::Failed;
    }
    // Presentation order should already hold. A stream with broken timestamps
    // is the exception, and the cut picker needs order.
    std::stable_sort(frames->begin(), frames->end(),
                     [](const SceneFrame &a, const SceneFrame &b) { return a.ms < b.ms; });
    return PassResult::Done;
}
