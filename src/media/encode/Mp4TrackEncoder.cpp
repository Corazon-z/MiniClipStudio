// 这个模块将带时间戳的画面或声音样本编码，再按 MP4 轨道时间基写入容器。
#define NOMINMAX
#include "Mp4TrackEncoder.h"
#include "../../export/TranscodeTiming.h"
extern "C" {
#include <libavutil/opt.h>
}

namespace miniclip {
Mp4TrackEncoder::Mp4TrackEncoder(Mp4Output& output, const TranscodeOptions& options, bool video, int width, int height,
                                 TranscodeMetrics& metrics, const std::atomic<bool>* cancel)
    : output_(output), metrics_(metrics), cancel_(cancel), packet_(NewPacket()) {
    try {
        const AVCodec* encoder = avcodec_find_encoder_by_name(video ? "libx264" : "aac");
        if (!encoder) throw std::runtime_error("Required libx264/AAC encoder unavailable");
        codec_ = avcodec_alloc_context3(encoder);
        if (!codec_) throw std::bad_alloc();
        codec_->thread_count = options.processingThreads;
        if (video) {
            if (width <= 0 || height <= 0 || width > 8192 || height > 8192 || width % 2 || height % 2 ||
                int64_t{width} * height > 33554432)
                throw std::runtime_error("Output requires even dimensions <=8192 and <=32M pixels");
            codec_->width = width;
            codec_->height = height;
            codec_->pix_fmt = AV_PIX_FMT_YUV420P;
            codec_->time_base = {1, 90000};
            codec_->framerate = {options.framesPerSecond, 1};
            codec_->sample_aspect_ratio = {1, 1};
            codec_->max_b_frames = 0;
            codec_->gop_size = options.framesPerSecond * 2;
            codec_->color_range = AVCOL_RANGE_MPEG;
            codec_->colorspace = AVCOL_SPC_BT709;
            codec_->color_primaries = AVCOL_PRI_BT709;
            codec_->color_trc = AVCOL_TRC_BT709;
            Check(av_opt_set(codec_->priv_data, "preset", "medium", 0), "Set x264 preset");
            Check(av_opt_set(codec_->priv_data, "crf", "23", 0), "Set x264 quality");
            Check(av_opt_set(codec_->priv_data, "tune", "zerolatency", 0), "Set x264 latency mode");
            metrics.width = width;
            metrics.height = height;
        } else {
            codec_->sample_rate = options.sampleRate;
            codec_->sample_fmt = AV_SAMPLE_FMT_FLTP;
            av_channel_layout_default(&codec_->ch_layout, options.channels);
            codec_->time_base = {1, options.sampleRate};
            codec_->bit_rate = 128000;
            if (!(encoder->capabilities & AV_CODEC_CAP_SMALL_LAST_FRAME))
                throw std::runtime_error("AAC encoder cannot accept short final frame");
        }
        if (output.Context()->oformat->flags & AVFMT_GLOBALHEADER) codec_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        Check(avcodec_open2(codec_, encoder, nullptr), "Open export encoder");
        stream_ = avformat_new_stream(output.Context(), nullptr);
        if (!stream_) throw std::bad_alloc();
        stream_->time_base = codec_->time_base;
        if (video) stream_->avg_frame_rate = codec_->framerate;
        Check(avcodec_parameters_from_context(stream_->codecpar, codec_), "Set MP4 stream parameters");
    } catch (...) { avcodec_free_context(&codec_); throw; }
}

Mp4TrackEncoder::~Mp4TrackEncoder() { avcodec_free_context(&codec_); }

int Mp4TrackEncoder::Receive() {
    for (;;) {
        if (cancel_ && cancel_->load()) throw TranscodeCancelled();
        int status;
        { ScopedSeconds time(metrics_.encodeSeconds); status = avcodec_receive_packet(codec_, packet_.get()); }
        if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) return status;
        Check(status, "Receive export encoded packet");
        const auto duration = durations_.find(packet_->pts);
        if (duration != durations_.end()) { packet_->duration = duration->second; durations_.erase(duration); }
        av_packet_rescale_ts(packet_.get(), codec_->time_base, stream_->time_base);
        if (packet_->dts == AV_NOPTS_VALUE || (lastDts_ != AV_NOPTS_VALUE && packet_->dts <= lastDts_))
            throw std::runtime_error("Invalid encoded DTS ordering");
        lastDts_ = packet_->dts;
        packet_->stream_index = stream_->index;
        { ScopedSeconds time(metrics_.muxSeconds); output_.WritePacket(packet_.get()); }
        av_packet_unref(packet_.get());
    }
}

void Mp4TrackEncoder::Send(AVFrame* frame) {
    int status;
    { ScopedSeconds time(metrics_.encodeSeconds); status = avcodec_send_frame(codec_, frame); }
    if (status == AVERROR(EAGAIN)) {
        Receive();
        ScopedSeconds time(metrics_.encodeSeconds);
        status = avcodec_send_frame(codec_, frame);
    }
    Check(status, "Send export encoder frame");
    Receive();
}

void Mp4TrackEncoder::WriteFrame(AVFrame* frame) {
    durations_[frame->pts] = frame->duration;
    Send(frame);
}

void Mp4TrackEncoder::Finish() {
    Send(nullptr);
    if (Receive() != AVERROR_EOF) throw std::runtime_error("Export encoder did not drain");
}
}
