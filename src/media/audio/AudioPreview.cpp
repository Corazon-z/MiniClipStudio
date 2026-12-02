// 用途：按媒体时间解码、重采样音轨，支持预览跳转和取消。
#define NOMINMAX
#include "AudioPreview.h"
#include "../ffmpeg/PreviewInput.h"
#include <algorithm>
#include <cstdlib>
#include <limits>

namespace miniclip {
namespace {
// 一次代次独占转换器与复制的源布局。跳转中断直接析构，不把旧滤波器尾部排进新位置。
struct PreviewResampler {
    SwrContext* context = nullptr;
    AVChannelLayout layout{};
    int rate = 0;
    int format = AV_SAMPLE_FMT_NONE;

    /**
     * 功能：建立为空的预览重采样资源集合。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    PreviewResampler() = default;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    PreviewResampler(const PreviewResampler&) = delete;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    PreviewResampler& operator=(const PreviewResampler&) = delete;

    /**
     * 功能：释放重采样器及保存的声道布局。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~PreviewResampler() { swr_free(&context); av_channel_layout_uninit(&layout); }
};

/**
 * 功能：在两种时间单位之间换算位置，并检查溢出。
 * 参数：value — 以输入时间单位表示的整数位置。
 * 参数：from — 换算前的时间单位。
 * 参数：to — 换算后的时间单位。
 * 返回：以to为单位的整数位置；溢出时抛异常。
 */
int64_t RescalePosition(int64_t value, AVRational from, AVRational to) {
    const int64_t result = av_rescale_q(value, from, to);
    if (result == std::numeric_limits<int64_t>::min()) throw std::runtime_error("Audio preview timestamp overflow");
    return result;
}

/**
 * 功能：把源时间戳转换为相对共同原点的音频帧位置。
 * 参数：timestamp — 源轨道时间戳，需结合timeBase解释。
 * 参数：timeBase — 时间基，表示时间戳每一格对应多少秒。
 * 参数：originUs — 音视频共同时间原点，微秒。
 * 返回：相对共同起点的48kHz音频帧位置。
 */
int64_t RelativeSample(int64_t timestamp, AVRational timeBase, int64_t originUs) {
    const int64_t absoluteUs = RescalePosition(timestamp, timeBase, AV_TIME_BASE_Q);
    if ((originUs > 0 && absoluteUs < std::numeric_limits<int64_t>::min() + originUs) ||
        (originUs < 0 && absoluteUs > std::numeric_limits<int64_t>::max() + originUs))
        throw std::runtime_error("Audio preview relative timestamp overflow");
    return RescalePosition(absoluteUs - originUs, AV_TIME_BASE_Q, AVRational{1, PreviewRate});
}
}

/**
 * 功能：从目标位置解码音轨，交付带时间位置的预览PCM块。
 * 参数：source — 自有预览源信息，包含所选轨道和共同时间原点。
 * 参数：targetUs — 相对媒体起点的目标位置，微秒。
 * 参数：control — 借用停止标志和代次号的读取控制信息，不能比会话活得更久。
 * 参数：consume — 同步接收自有PCM块或画面的回调；抛异常可终止处理。
 * 返回：解码末尾位置等结果；停止或旧代取消时抛PreviewInterrupted。
 * 注意：同步在调用线程执行耗时工作；GUI应交给后台会话调用。
 */
PreviewDecodeResult DecodePreviewAudio(const PreviewSource& source, int64_t targetUs,
    PreviewReadControl control, const std::function<void(PreviewAudioBlock)>& consume) {
    control.Check();
    if (source.audioStream < 0 || targetUs < 0 || !consume) throw std::invalid_argument("Invalid audio preview request");
    if (source.originUs > std::numeric_limits<int64_t>::max() - targetUs)
        throw std::runtime_error("Audio preview seek target overflow");
    PreviewInput input(source.path, control, source.audioStream);
    input.Seek(source.originUs + targetUs);
    const AVStream* stream = input.Stream();
    if (stream->time_base.num <= 0 || stream->time_base.den <= 0) throw std::runtime_error("Invalid audio preview time base");
    const int64_t targetSample = av_rescale_q_rnd(targetUs, AV_TIME_BASE_Q,
        AVRational{1, PreviewRate}, AV_ROUND_UP);
    if (targetSample < 0) throw std::runtime_error("Audio preview target sample overflow");
    PreviewDecodeResult result;
    result.endUs = targetUs; // 目标已在音轨末尾之后时没有样本，消费端仍可输出静音直到视频结束。
    PreviewResampler resampler;
    Frame frame = NewFrame();
    Packet packet = NewPacket();
    std::vector<float> converted;
    PreviewAudioBlock block;
    block.generation = control.generation;
    bool haveTime = false;
    int64_t nextSourceSample = 0;
    int64_t nextOutputSample = 0;

    // receive或swr排空每产生一段样本就调用deliver，保持绝对采样位置，跳过目标之前的数据。
    // 块只交出有效frames部分；每次consume前检查代次，回调自身也须在等待/入队时检查相同请求。
    auto deliver =
    /**
     * 功能：接收PCM块，写入队列或测试输出。
     * 参数：produced — 本次重采样产出的有效音频帧数。
     * 返回：无返回值。
     */
    [&](int produced) {
        if (nextOutputSample > std::numeric_limits<int64_t>::max() - produced)
            throw std::runtime_error("Audio preview output position overflow");
        const int64_t endSample = nextOutputSample + produced;
        int offset = 0;
        if (endSample <= targetSample) offset = produced;
        else if (nextOutputSample < targetSample)
            offset = static_cast<int>(targetSample - nextOutputSample);
        while (offset < produced) {
            control.Check();
            if (block.frames == 0) block.startSample = nextOutputSample + offset;
            const int count = std::min(PreviewBlockFrames - block.frames, produced - offset);
            std::copy_n(converted.data() + offset * PreviewChannels, count * PreviewChannels,
                block.samples.data() + block.frames * PreviewChannels);
            offset += count;
            block.frames += count;
            result.frames += count;
            if (block.frames == PreviewBlockFrames) {
                control.Check();
                consume(std::move(block));
                block = PreviewAudioBlock{};
                block.generation = control.generation;
            }
        }
        nextOutputSample = endSample;
        result.endUs = RescalePosition(endSample, AVRational{1, PreviewRate}, AV_TIME_BASE_Q);
    };
    // 每次交包后取完解码帧，先核对时间/格式，再调用swr_convert；不能以编码包大小推导样本数。
    auto receive =
    /**
     * 功能：取尽当前可用的解码帧，交给后续处理。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：无返回值。
     */
    [&]() {
        for (;;) {
            control.Check();
            const int code = avcodec_receive_frame(input.Decoder(), frame.get());
            if (code == AVERROR(EAGAIN) || code == AVERROR_EOF) return;
            input.CheckResult(code, "Decode preview audio");
            if (frame->sample_rate < 8000 || frame->sample_rate > 192000 ||
                frame->ch_layout.nb_channels < 1 || frame->ch_layout.nb_channels > 2 ||
                !av_channel_layout_check(&frame->ch_layout) || frame->nb_samples <= 0 || frame->nb_samples > 65536)
                throw std::runtime_error("Preview audio requires fixed mono/stereo, 8–192kHz and bounded frames");
            if (frame->best_effort_timestamp == AV_NOPTS_VALUE)
                throw std::runtime_error("Preview audio frame has no usable timestamp");
            if (resampler.context && (resampler.rate != frame->sample_rate || resampler.format != frame->format ||
                av_channel_layout_compare(&resampler.layout, &frame->ch_layout) != 0))
                throw std::runtime_error("Preview audio format changed inside the selected stream");
            const int64_t sourceSample = RescalePosition(frame->best_effort_timestamp,
                stream->time_base, AVRational{1, frame->sample_rate});
            if (!haveTime) {
                nextSourceSample = sourceSample;
                nextOutputSample = RelativeSample(frame->best_effort_timestamp, stream->time_base, source.originUs);
                haveTime = true;
            }
            // 容器可能把PTS按毫秒保存，允许一个timestamp刻度加2样本的舍入误差，但不自动补中间时间洞。
            const int64_t tickSamples = av_rescale_q_rnd(1, stream->time_base,
                AVRational{1, frame->sample_rate}, AV_ROUND_UP);
            if (tickSamples > frame->sample_rate / 100)
                throw std::runtime_error("Preview audio time base is too coarse to verify continuous samples");
            const int64_t tolerance = std::max<int64_t>(2, tickSamples + 2);
            const int64_t minimumAllowed = nextSourceSample < std::numeric_limits<int64_t>::min() + tolerance
                ? std::numeric_limits<int64_t>::min() : nextSourceSample - tolerance;
            const int64_t maximumAllowed = nextSourceSample > std::numeric_limits<int64_t>::max() - tolerance
                ? std::numeric_limits<int64_t>::max() : nextSourceSample + tolerance;
            if (sourceSample < minimumAllowed || sourceSample > maximumAllowed)
                throw std::runtime_error("Preview audio timestamps contain an unsupported gap or overlap");
            if (nextSourceSample > std::numeric_limits<int64_t>::max() - frame->nb_samples)
                throw std::runtime_error("Audio preview source position overflow");
            nextSourceSample += frame->nb_samples;

            if (!resampler.context) {
                resampler.rate = frame->sample_rate;
                resampler.format = frame->format;
                input.CheckResult(av_channel_layout_copy(&resampler.layout, &frame->ch_layout), "Copy preview audio layout");
                AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
                input.CheckResult(swr_alloc_set_opts2(&resampler.context, &stereo, AV_SAMPLE_FMT_FLT, PreviewRate,
                    &resampler.layout, static_cast<AVSampleFormat>(frame->format), frame->sample_rate, 0, nullptr),
                    "Allocate preview resampler");
                input.CheckResult(swr_init(resampler.context), "Initialize preview resampler");
            }
            const int64_t capacity = av_rescale_rnd(swr_get_delay(resampler.context, resampler.rate) + frame->nb_samples,
                PreviewRate, resampler.rate, AV_ROUND_UP);
            if (capacity <= 0 || capacity > 500000) throw std::runtime_error("Preview audio conversion buffer limit exceeded");
            converted.resize(static_cast<size_t>(capacity) * PreviewChannels);
            uint8_t* output[] = {reinterpret_cast<uint8_t*>(converted.data())};
            const int produced = swr_convert(resampler.context, output, static_cast<int>(capacity),
                const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
            input.CheckResult(produced, "Convert preview audio");
            deliver(produced);
            av_frame_unref(frame.get());
        }
    };
    // send_packet遇EAGAIN先取帧再重送同一包，空包则通知解码器结束，取出正常EOF的尾部。
    auto send =
    /**
     * 功能：送入编码包；先接收已有结果，再处理需要重送的情况。
     * 参数：value — 借用的编码包，只在本次处理期间有效。
     * 返回：无返回值。
     */
    [&](const AVPacket* value) {
        int code = avcodec_send_packet(input.Decoder(), value);
        if (code == AVERROR(EAGAIN)) { receive(); code = avcodec_send_packet(input.Decoder(), value); }
        input.CheckResult(code, "Send preview audio packet");
        receive();
    };
    for (;;) {
        control.Check();
        const int code = input.Read(packet.get());
        if (code == AVERROR_EOF) break;
        input.CheckResult(code, "Read preview audio packet");
        if (packet->stream_index == source.audioStream) send(packet.get());
        av_packet_unref(packet.get());
    }
    control.Check();
    send(nullptr);
    if (resampler.context) {
        converted.resize(PreviewBlockFrames * PreviewChannels);
        for (;;) {
            control.Check();
            uint8_t* output[] = {reinterpret_cast<uint8_t*>(converted.data())};
            const int produced = swr_convert(resampler.context, output, PreviewBlockFrames, nullptr, 0);
            input.CheckResult(produced, "Drain preview resampler");
            if (!produced) break;
            deliver(produced);
        }
    }
    if (block.frames) { control.Check(); consume(std::move(block)); }
    control.Check();
    if (result.frames == 0) result.endUs = targetUs;
    return result;
}
}
