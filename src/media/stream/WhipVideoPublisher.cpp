// WHIP 视频发布在采集线程执行。网络停止接收时，采集随当前调用等待或报错。
#define NOMINMAX
#include "WhipVideoPublisher.h"
extern "C" {
#include <libswscale/swscale.h>
}

namespace miniclip {
namespace {
using Clock = std::chrono::steady_clock;

/** 统计阶段耗时。参数：单调时钟起点。返回：经过的毫秒数。 */
double ElapsedMs(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
}

WhipVideoPublisher::~WhipVideoPublisher() noexcept {
    if (headerWritten_) av_write_trailer(output_);
    av_dict_free(&options_);
    sws_freeContext(converter_);
    avformat_free_context(output_);
    avcodec_free_context(&encoder_);
}

void WhipVideoPublisher::Open(int sourceWidth, int sourceHeight, int fps) {
    if (output_ || sourceWidth < 16 || sourceHeight < 16 || sourceWidth > 4096 || sourceHeight > 4096
        || fps < 1 || fps > LocalStreamMaxFps)
        throw std::invalid_argument("无效的直播尺寸、帧率或重复打开");
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    if (!codec) throw std::runtime_error("当前 FFmpeg SDK 不含 libx264 编码器");
    if (!av_guess_format("whip", nullptr, nullptr))
        throw std::runtime_error("当前 FFmpeg SDK 不含 WHIP 输出");
    Check(avformat_alloc_output_context2(&output_, nullptr, "whip", LocalWhipEndpoint), "建立 WHIP 输出");
    if (!output_) throw std::bad_alloc();
    if (!(output_->oformat->flags & AVFMT_NOFILE))
        throw std::runtime_error("当前 WHIP 输出不符合本机直播的连接方式");

    encoder_ = avcodec_alloc_context3(codec);
    if (!encoder_) throw std::bad_alloc();
    // 大区域限制在 1280×720 内。YUV420P 的两个色度平面需要偶数尺寸。
    const double scale = std::min({1.0, 1280.0 / sourceWidth, 720.0 / sourceHeight});
    stats_.width = std::max(2, static_cast<int>(sourceWidth * scale) & ~1);
    stats_.height = std::max(2, static_cast<int>(sourceHeight * scale) & ~1);
    encoder_->width = stats_.width;
    encoder_->height = stats_.height;
    encoder_->pix_fmt = AV_PIX_FMT_YUV420P;
    encoder_->time_base = {1, 90000};
    encoder_->framerate = {fps, 1};
    encoder_->bit_rate = 1200000;
    encoder_->gop_size = fps;
    encoder_->max_b_frames = 0;
    encoder_->thread_count = 1;
    encoder_->colorspace = AVCOL_SPC_BT709;
    encoder_->color_range = AVCOL_RANGE_MPEG;
    encoder_->color_primaries = AVCOL_PRI_BT709;
    encoder_->color_trc = AVCOL_TRC_BT709;
    encoder_->sample_aspect_ratio = {1, 1};
    if (output_->oformat->flags & AVFMT_GLOBALHEADER) encoder_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    Check(av_dict_set(&options_, "preset", "ultrafast", 0), "设置编码档位");
    Check(av_dict_set(&options_, "tune", "zerolatency", 0), "设置低延迟编码");
    Check(av_dict_set(&options_, "profile", "baseline", 0), "设置 H.264 配置");
    Check(av_dict_set(&options_, "x264-params", "repeat-headers=1:scenecut=0", 0), "设置关键帧");
    Check(avcodec_open2(encoder_, codec, &options_), "打开 H.264 编码器");
    if (options_) throw std::runtime_error("当前 libx264 未识别直播编码选项");

    stream_ = avformat_new_stream(output_, nullptr);
    if (!stream_) throw std::bad_alloc();
    Check(avcodec_parameters_from_context(stream_->codecpar, encoder_), "复制直播编码参数");
    stream_->time_base = encoder_->time_base;
    stream_->avg_frame_rate = encoder_->framerate;
    frame_ = NewFrame();
    packet_ = NewPacket();
    frame_->width = encoder_->width;
    frame_->height = encoder_->height;
    frame_->format = encoder_->pix_fmt;
    frame_->colorspace = encoder_->colorspace;
    frame_->color_range = encoder_->color_range;
    frame_->color_primaries = encoder_->color_primaries;
    frame_->color_trc = encoder_->color_trc;
    frame_->sample_aspect_ratio = encoder_->sample_aspect_ratio;
    Check(av_frame_get_buffer(frame_.get(), 0), "分配直播视频帧");

    output_->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    Check(av_dict_set(&options_, "handshake_timeout", "5000", 0), "设置 WHIP 握手时限");
    Check(av_dict_set(&options_, "timeout", "5s", 0), "设置 WHIP HTTP 时限");
    const auto start = Clock::now();
    Check(avformat_write_header(output_, &options_), "本机直播连接失败，请确认 MediaMTX 正在监听 127.0.0.1:18889");
    headerWritten_ = true;
    stats_.connectMs = ElapsedMs(start);
    if (options_) throw std::runtime_error("当前 FFmpeg 未识别 WHIP 连接选项");
}

void WhipVideoPublisher::Publish(const AVFrame& source, int64_t ptsUs) {
    if (!headerWritten_) throw std::logic_error("直播会话尚未打开");
    const auto convertStart = Clock::now();
    if (source.decode_error_flags || ptsUs < 0)
        throw std::runtime_error("桌面画面解码失败或时间戳无效");
    const auto sourceFormat = static_cast<AVPixelFormat>(source.format);
    switch (sourceFormat) {
    case AV_PIX_FMT_BGR24:
    case AV_PIX_FMT_BGRA:
    case AV_PIX_FMT_BGR0:
        break;
    default:
        throw std::runtime_error("直播暂不支持此桌面像素格式");
    }
    if (!converter_) {
        converter_ = sws_getContext(source.width, source.height, sourceFormat,
            encoder_->width, encoder_->height, encoder_->pix_fmt, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!converter_) throw std::runtime_error("建立直播像素转换器失败");
        const int* matrix = sws_getCoefficients(SWS_CS_ITU709);
        Check(sws_setColorspaceDetails(converter_, matrix, 1, matrix, 0, 0, 1 << 16, 1 << 16),
            "设置直播色彩转换");
        sourceWidth_ = source.width;
        sourceHeight_ = source.height;
        sourceFormat_ = sourceFormat;
    } else if (sourceWidth_ != source.width || sourceHeight_ != source.height || sourceFormat_ != sourceFormat) {
        throw std::runtime_error("直播期间桌面画面规格发生变化，请重新开播");
    }
    Check(av_frame_make_writable(frame_.get()), "取得可写的直播帧");
    const int converted = sws_scale(converter_, source.data, source.linesize, 0, source.height,
        frame_->data, frame_->linesize);
    if (converted != encoder_->height) throw std::runtime_error("直播画面转换失败");
    frame_->pts = av_rescale_q(ptsUs, AV_TIME_BASE_Q, encoder_->time_base);
    // 同一时钟格到来的相邻画面也需要严格递增的 PTS。
    if (lastPts_ != AV_NOPTS_VALUE && frame_->pts <= lastPts_) frame_->pts = lastPts_ + 1;
    lastPts_ = frame_->pts;
    stats_.convertMs += ElapsedMs(convertStart);

    const auto encodeStart = Clock::now();
    Check(avcodec_send_frame(encoder_, frame_.get()), "提交直播帧");
    stats_.encodeMs += ElapsedMs(encodeStart);
    if (SendAvailablePackets() != AVERROR(EAGAIN))
        throw std::runtime_error("直播编码器提前结束");
    ++stats_.frames;
}

int WhipVideoPublisher::SendAvailablePackets() {
    for (;;) {
        const auto encodeStart = Clock::now();
        const int status = avcodec_receive_packet(encoder_, packet_.get());
        stats_.encodeMs += ElapsedMs(encodeStart);
        if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) return status;
        Check(status, "取得直播编码包");
        av_packet_rescale_ts(packet_.get(), encoder_->time_base, stream_->time_base);
        packet_->stream_index = stream_->index;
        const int bytes = packet_->size;
        const auto sendStart = Clock::now();
        Check(av_interleaved_write_frame(output_, packet_.get()), "发送 WHIP 编码包失败");
        stats_.sendMs += ElapsedMs(sendStart);
        stats_.bytes += bytes;
        ++stats_.packets;
    }
}

void WhipVideoPublisher::Finish() {
    if (!headerWritten_) return;
    const auto encodeStart = Clock::now();
    Check(avcodec_send_frame(encoder_, nullptr), "排空直播编码器");
    stats_.encodeMs += ElapsedMs(encodeStart);
    if (SendAvailablePackets() != AVERROR_EOF)
        throw std::runtime_error("直播编码器未能排空");
    headerWritten_ = false;
    Check(av_write_trailer(output_), "关闭 WHIP 输出");
}
}
