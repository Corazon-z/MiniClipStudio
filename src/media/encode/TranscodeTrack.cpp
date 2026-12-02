// 用途：处理单条轨道的解码、过滤、编码及尾部排空。
#define NOMINMAX
#include "TranscodeTrack.h"
#include "../../export/TranscodeTiming.h"
#include <iomanip>
#include <locale>
#include <sstream>

namespace miniclip {
namespace {

/**
 * 功能：将有限小数按固定规则转成过滤器参数文字。
 * 参数：value — 待转换或检查的值。
 * 返回：适用于过滤器参数的数值字符串。
 */
std::string Decimal(double value) {
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << std::fixed << std::setprecision(9) << value;
    return text.str();
}

/**
 * 功能：把声道布局转换为FFmpeg可识别的文字。
 * 参数：value — 待描述的声道布局，如单声道或双声道。
 * 返回：声道排列文字；无法描述时抛异常。
 */
std::string Layout(const AVChannelLayout& value) {
    char text[256]{};
    Check(av_channel_layout_describe(&value, text, sizeof(text)), "Describe source layout");
    return text;
}
}

/**
 * 功能：准备单轨解码及编码资源，过滤器等首帧到来后创建。
 * 参数：source — 借用的源轨道，必须活到处理对象销毁之后。
 * 参数：output — 借用的MP4输出会话，必须比本轨道活得更久。
 * 参数：options — 转码配置，包括路径、裁剪区间、尺寸和编码参数。
 * 参数：clipStartUs — 片段起点，微秒。
 * 参数：metrics — 输出参数：本次处理累计的帧数、样本数及耗时。
 * 参数：cancel — 借用的取消标志；为true时取消；空指针表示不监听。
 * 参数：decodedVideo — 可选的同步预览回调；只在回调期间借用AVFrame。
 * 返回：无（构造函数）。
 * 注意：source、output、options、metrics和非空cancel均为借用，必须活到本轨道销毁后。
 */
TranscodeTrack::TranscodeTrack(const AVStream* source, Mp4Output& output, const TranscodeOptions& options,
    int64_t clipStartUs, TranscodeMetrics& metrics, const std::atomic<bool>* cancel,
    std::function<void(const AVFrame*)> decodedVideo)
    : TranscodeTrack(source, options, clipStartUs, metrics, cancel) {
    decodedVideo_ = std::move(decodedVideo);
    const int width = options.width ? options.width : decoder_->width;
    const int height = options.height ? options.height : decoder_->height;
    ownedEncoder_ = std::make_unique<Mp4TrackEncoder>(output, options, video_, width, height, metrics, cancel);
    target_ = &ownedEncoder_->Context();
}

TranscodeTrack::TranscodeTrack(const AVStream* source, const AVCodecContext& target,
    const TranscodeOptions& options, SourceFrameRange range, TranscodeMetrics& metrics,
    const std::atomic<bool>* cancel, std::function<void(AVFrame*)> consume)
    : TranscodeTrack(source, options, range.originUs, metrics, cancel) {
    target_ = &target;
    range_ = range;
    consume_ = std::move(consume);
    if (!consume_) throw std::invalid_argument("Timeline track requires a frame callback");
}

TranscodeTrack::TranscodeTrack(const AVStream* source, const TranscodeOptions& options,
    int64_t clipStartUs, TranscodeMetrics& metrics, const std::atomic<bool>* cancel)
    : source_(source), options_(options), metrics_(metrics), cancel_(cancel),
      video_(source->codecpar->codec_type == AVMEDIA_TYPE_VIDEO), clipStartUs_(clipStartUs),
      decoded_(NewFrame()), filtered_(NewFrame()) {
    try {
        if (source->time_base.num <= 0 || source->time_base.den <= 0)
            throw std::runtime_error("Invalid source stream time base");
        const AVCodec* decoder = avcodec_find_decoder(source->codecpar->codec_id);
        if (!decoder) throw std::runtime_error("Source decoder unavailable");
        decoder_ = avcodec_alloc_context3(decoder);
        if (!decoder_) throw std::bad_alloc();
        Check(avcodec_parameters_to_context(decoder_, source->codecpar), "Set transcode decoder parameters");
        decoder_->pkt_timebase = source->time_base;
        decoder_->max_pixels = 64000000;
        decoder_->err_recognition = AV_EF_EXPLODE;
        decoder_->thread_count = options.processingThreads;
        Check(avcodec_open2(decoder_, decoder, nullptr), "Open transcode decoder");
    } catch (...) { Cleanup(); throw; }
}

/**
 * 功能：释放本轨编解码器及过滤器，不代替Finish排空。
 * 参数：无。
 * 返回：无（析构函数）。
 */
TranscodeTrack::~TranscodeTrack() { Cleanup(); }

/**
 * 功能：释放已取得的资源；允许部分初始化状态，不向外抛异常。
 * 参数：无。
 * 返回：无返回值。
 */
void TranscodeTrack::Cleanup() noexcept {
    avfilter_graph_free(&graph_);
    avcodec_free_context(&decoder_);
}

/**
 * 功能：检查取消请求，收到请求时抛出取消异常。
 * 参数：无。
 * 返回：无返回值。
 */
void TranscodeTrack::CheckCancel() const {
    if (cancel_ && cancel_->load()) throw TranscodeCancelled();
}

/**
 * 功能：按第一帧的实际格式创建裁剪、转换及重采样过滤器。
 * 参数：first — 借用的原始音视频帧，本函数不接管所有权。
 * 返回：无返回值。
 */
void TranscodeTrack::OpenFilters(const AVFrame* first) {
    graph_ = avfilter_graph_alloc();
    if (!graph_) throw std::bad_alloc();
    graph_->nb_threads = options_.processingThreads;
    std::ostringstream args;
    args.imbue(std::locale::classic());
    args << "time_base=" << source_->time_base.num << '/' << source_->time_base.den;
    if (video_) {
        args << ":video_size=" << first->width << 'x' << first->height << ":pix_fmt=" << first->format
             << ":pixel_aspect=1/1";
        firstWidth_ = first->width;
        firstHeight_ = first->height;
    } else {
        const char* format = av_get_sample_fmt_name(static_cast<AVSampleFormat>(first->format));
        if (!format) throw std::runtime_error("Unknown decoded audio sample format");
        firstRate_ = first->sample_rate;
        firstLayout_ = Layout(first->ch_layout);
        args << ":sample_rate=" << first->sample_rate << ":sample_fmt=" << format << ":channel_layout=" << firstLayout_;
    }
    firstFormat_ = first->format;
    const AVFilter* sourceFilter = avfilter_get_by_name(video_ ? "buffer" : "abuffer");
    const AVFilter* sinkFilter = avfilter_get_by_name(video_ ? "buffersink" : "abuffersink");
    if (!sourceFilter || !sinkFilter) throw std::runtime_error("Required buffer filters are unavailable");
    Check(avfilter_graph_create_filter(&filterSource_, sourceFilter,
        "source", args.str().c_str(), nullptr, graph_), "Create export filter source");
    Check(avfilter_graph_create_filter(&filterSink_, sinkFilter,
        "sink", nullptr, nullptr, graph_), "Create export filter sink");
    const std::string reset = video_ ? "setpts=PTS-(" : "asetpts=PTS-(";
    const double start = clipStartUs_ / 1000000.0;
    std::string chain;
    if (!range_) {
        // 单文件和采集沿用先选源区间、再归零的处理顺序。
        chain = std::string(video_ ? "trim" : "atrim") + "=start=" + Decimal(start);
        if (options_.durationSeconds > 0) chain += ":end=" + Decimal(start + options_.durationSeconds);
        chain += ',' + reset + Decimal(start) + ")/TB,";
    } else {
        chain = reset + Decimal(start) + ")/TB,";
    }
    if (video_) {
        chain += "fps=fps=" + std::to_string(options_.framesPerSecond) + ":start_time=0:round=near:eof_action=pass";
        // 时间轴先对齐源的全局帧格，再裁剪。同一源的两个相邻区间共享 fps 取帧规则。
        if (range_) chain += ",trim=start_pts=" + std::to_string(range_->first) + ":end_pts=" +
            std::to_string(range_->end) + ",setpts=PTS-" + std::to_string(range_->first);
        else if (options_.durationSeconds > 0) chain += ",trim=duration=" + Decimal(options_.durationSeconds);
        const auto canvas = std::to_string(target_->width) + ':' + std::to_string(target_->height);
        chain += ",scale=" + canvas + ":out_color_matrix=bt709:out_range=tv";
        if (range_) chain += ":force_original_aspect_ratio=decrease:force_divisible_by=2,pad=" + canvas + ":(ow-iw)/2:(oh-ih)/2";
        chain += ",setsar=1,format=pix_fmts=yuv420p";
    } else {
        chain += "aresample=" + std::to_string(options_.sampleRate) + ":async=1:first_pts=0,aformat=sample_fmts=fltp:sample_rates="
            + std::to_string(options_.sampleRate) + ":channel_layouts=" + (options_.channels == 2 ? "stereo" : "mono");
        if (range_) {
            const auto samplesPerFrame = options_.sampleRate / options_.framesPerSecond;
            chain += ",atrim=start_sample=" + std::to_string(range_->first * samplesPerFrame) + ":end_sample=" +
                std::to_string(range_->end * samplesPerFrame) + ",asetpts=N";
        } else if (options_.durationSeconds > 0) chain += ",atrim=duration=" + Decimal(options_.durationSeconds);
        // p=0保留最后不足一整AAC帧的真实样本数，不能用sink固定帧长偷偷补零冒充内容。
        chain += ",asetnsamples=n=" + std::to_string(target_->frame_size) + ":p=0";
    }
    // 临时InOut只描述配方接到哪个入口和出口，parse完成就释放；真正的过滤器节点仍归graph统一管理。
    AVFilterInOut* inputs = avfilter_inout_alloc();
    AVFilterInOut* outputs = avfilter_inout_alloc();
    if (!inputs || !outputs) { avfilter_inout_free(&inputs); avfilter_inout_free(&outputs); throw std::bad_alloc(); }
    inputs->name = av_strdup("out"); inputs->filter_ctx = filterSink_; inputs->pad_idx = 0;
    outputs->name = av_strdup("in"); outputs->filter_ctx = filterSource_; outputs->pad_idx = 0;
    int status = (!inputs->name || !outputs->name) ? AVERROR(ENOMEM)
        : avfilter_graph_parse_ptr(graph_, chain.c_str(), &inputs, &outputs, nullptr);
    avfilter_inout_free(&inputs);
    avfilter_inout_free(&outputs);
    Check(status, "Connect export filters");
    Check(avfilter_graph_config(graph_, nullptr), "Configure export filters");
}

/**
 * 功能：检查解码帧的格式和时间戳，送入过滤器继续处理。
 * 参数：frame — 借用的原始音视频帧，本函数不接管所有权。
 * 返回：无返回值。
 */
void TranscodeTrack::ProcessDecoded(AVFrame* frame) {
    CheckCancel();
    if (frame->decode_error_flags) throw std::runtime_error("Decoder reported damaged source frame");
    if (frame->best_effort_timestamp != AV_NOPTS_VALUE) frame->pts = frame->best_effort_timestamp;
    if (frame->pts == AV_NOPTS_VALUE) throw std::runtime_error("Missing decoded source timestamp; cannot safely reconstruct timing");
    if (lastInputPts_ != AV_NOPTS_VALUE && frame->pts <= lastInputPts_)
        throw std::runtime_error("Non-increasing decoded source timestamp: " + std::to_string(frame->pts)
            + " after " + std::to_string(lastInputPts_));
    lastInputPts_ = frame->pts;
    // 画面目前只支持列出的软件8位SDR格式；音频只接受单双声道，未写明布局时补为对应默认布局。
    if (video_) {
        ++metrics_.decodedVideoFrames;
        switch (static_cast<AVPixelFormat>(frame->format)) {
        case AV_PIX_FMT_YUV420P: case AV_PIX_FMT_YUVJ420P: case AV_PIX_FMT_RGB24:
        case AV_PIX_FMT_BGR24: case AV_PIX_FMT_GRAY8:
        case AV_PIX_FMT_NV12: case AV_PIX_FMT_YUYV422: case AV_PIX_FMT_UYVY422:
        case AV_PIX_FMT_YUV422P: case AV_PIX_FMT_YUVJ422P: case AV_PIX_FMT_BGRA: case AV_PIX_FMT_BGR0: break;
        default: throw std::runtime_error("Only software 8-bit SDR pictures are supported");
        }
        if (frame->color_trc == AVCOL_TRC_SMPTE2084 || frame->color_trc == AVCOL_TRC_ARIB_STD_B67
            || frame->color_primaries == AVCOL_PRI_BT2020)
            throw std::runtime_error("HDR/wide-gamut conversion is not implemented");
        if (frame->width <= 0 || frame->height <= 0 || int64_t{frame->width} * frame->height > 64000000)
            throw std::runtime_error("Decoded picture exceeds source limits");
    } else {
        if (frame->sample_rate <= 0 || frame->sample_rate > 192000 || frame->nb_samples <= 0
            || frame->ch_layout.nb_channels < 1 || frame->ch_layout.nb_channels > 2)
            throw std::runtime_error("Only mono/stereo source audio is supported");
        if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
            av_channel_layout_default(&frame->ch_layout, frame->ch_layout.nb_channels);
    }
    // S06先将实际画面交给同步观察者复制BGRA；回调借用只在本次调用有效，不另建线程。
    if (video_ && decodedVideo_) decodedVideo_(frame);
    // 首帧建立过滤器输入，后续校验格式不变；KEEP_REF让图保留数据引用，调用方之后可unref源帧。
    if (!graph_) OpenFilters(frame);
    else if (firstFormat_ != frame->format || (video_ && (firstWidth_ != frame->width || firstHeight_ != frame->height))
        || (!video_ && (firstRate_ != frame->sample_rate || firstLayout_ != Layout(frame->ch_layout))))
        throw std::runtime_error("Dynamic source format changes are not supported");
    if (filterEnded_) return;
    int status;
    { ScopedSeconds time(metrics_.filterSeconds);
      status = av_buffersrc_add_frame_flags(filterSource_, frame, AV_BUFFERSRC_FLAG_KEEP_REF); }
    if (status == AVERROR_EOF) { filterEnded_ = true; return; }
    Check(status, "Feed export filters");
    ReceiveFiltered();
}

/**
 * 功能：取尽当前可用的解码帧，并交给后续处理。
 * 参数：无。
 * 返回：停止接收时的AVERROR(EAGAIN)或AVERROR_EOF；其他错误抛异常。
 */
int TranscodeTrack::ReceiveDecoded() {
    for (;;) {
        CheckCancel();
        int status;
        { ScopedSeconds time(metrics_.decodeSeconds); status = avcodec_receive_frame(decoder_, decoded_.get()); }
        if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) return status;
        Check(status, "Receive decoded export frame");
        ProcessDecoded(decoded_.get());
        av_frame_unref(decoded_.get());
    }
}

/**
 * 功能：向轨道解码器送入一个编码包，并推进后续处理。
 * 参数：packet — 本次借用的编码包，不转移包对象所有权。
 * 返回：无返回值。
 */
void TranscodeTrack::PushPacket(const AVPacket* packet) {
    CheckCancel();
    int status;
    { ScopedSeconds time(metrics_.decodeSeconds); status = avcodec_send_packet(decoder_, packet); }
    if (status == AVERROR(EAGAIN)) {
        ReceiveDecoded();
        ScopedSeconds time(metrics_.decodeSeconds); status = avcodec_send_packet(decoder_, packet);
    }
    Check(status, "Send export decoder packet");
    ReceiveDecoded();
}

/**
 * 功能：取尽过滤结果，设置有效时间并送入编码器。
 * 参数：无。
 * 返回：停止接收时的AVERROR(EAGAIN)或AVERROR_EOF；其他错误抛异常。
 */
int TranscodeTrack::ReceiveFiltered() {
    for (;;) {
        CheckCancel();
        int status;
        { ScopedSeconds time(metrics_.filterSeconds); status = av_buffersink_get_frame(filterSink_, filtered_.get()); }
        if (status == AVERROR_EOF) { filterEnded_ = true; return status; }
        if (status == AVERROR(EAGAIN)) return status;
        Check(status, "Receive filtered export frame");
        AVFrame* frame = filtered_.get();
        frame->pts = av_rescale_q(frame->pts, av_buffersink_get_time_base(filterSink_), target_->time_base);
        if (frame->pts == AV_NOPTS_VALUE || frame->pts < 0) throw std::runtime_error("Invalid filtered timestamp");
        // 有效时长按视频帧间隔或音频真实样本数计算，再截到所选片段终点，不能用缓冲容量冒充内容。
        int64_t duration = video_ ? av_rescale_q(1, AVRational{1, options_.framesPerSecond}, target_->time_base) : frame->nb_samples;
        if (options_.durationSeconds > 0) {
            const int64_t end = av_rescale_q(static_cast<int64_t>(std::llround(options_.durationSeconds * 1000000)),
                AVRational{1, 1000000}, target_->time_base);
            duration = (std::min)(duration, end - frame->pts);
        }
        if (duration > 0) {
            if (!video_ && duration < frame->nb_samples) frame->nb_samples = static_cast<int>(duration);
            frame->duration = duration;
            frame->pict_type = AV_PICTURE_TYPE_NONE;
            if (video_) {
                frame->color_range = target_->color_range; frame->colorspace = target_->colorspace;
                frame->color_primaries = target_->color_primaries; frame->color_trc = target_->color_trc;
            }
            if (consume_) consume_(frame);
            else {
                ownedEncoder_->WriteFrame(frame);
                if (video_) ++metrics_.videoFrames;
                else metrics_.audioSamples += frame->nb_samples;
            }
        }
        av_frame_unref(frame);
    }
}

/**
 * 功能：依次排空解码器、过滤器及编码器，保留尾部数据。
 * 参数：无。
 * 返回：无返回值。
 */
void TranscodeTrack::Finish() {
    CheckCancel();
    int status;
    { ScopedSeconds time(metrics_.decodeSeconds); status = avcodec_send_packet(decoder_, nullptr); }
    if (status == AVERROR(EAGAIN)) { ReceiveDecoded(); status = avcodec_send_packet(decoder_, nullptr); }
    Check(status, "Drain export decoder");
    if (ReceiveDecoded() != AVERROR_EOF) throw std::runtime_error("Export decoder did not drain");
    if (graph_ && !filterEnded_) {
        { ScopedSeconds time(metrics_.filterSeconds); status = av_buffersrc_add_frame_flags(filterSource_, nullptr, 0); }
        if (status != AVERROR_EOF) Check(status, "Drain export filters");
        if (ReceiveFiltered() != AVERROR_EOF) throw std::runtime_error("Export filters did not drain");
    }
    if (ownedEncoder_) ownedEncoder_->Finish();
}
}
