// 用途：管理单线程预览输入、解码器、关键帧定位和输入中断。
#define NOMINMAX
#include "PreviewInput.h"
#include <filesystem>
#include <limits>

namespace miniclip {
namespace {
constexpr auto IoTimeout = std::chrono::seconds(10);
constexpr AVRational Microseconds{1, AV_TIME_BASE};

/**
 * 功能：按轨道时间基将时间戳换算为微秒。
 * 参数：value — 以输入时间单位表示的整数位置。
 * 参数：timeBase — 时间基，表示时间戳每一格对应多少秒。
 * 返回：换算或相加后的时间值；范围非法时抛异常。
 */
int64_t ToMicroseconds(int64_t value, AVRational timeBase) {
    if (timeBase.num <= 0 || timeBase.den <= 0)
        throw std::runtime_error("Invalid preview stream time base");
    const int64_t result = av_rescale_q(value, timeBase, Microseconds);
    if (result == AV_NOPTS_VALUE) throw std::runtime_error("Preview timestamp is out of range");
    return result;
}

/**
 * 功能：对两个时间值做加法，并检查有符号溢出。
 * 参数：left — 左操作数，和right使用相同时间单位。
 * 参数：right — 右操作数，和left使用相同时间单位。
 * 返回：换算或相加后的时间值；范围非法时抛异常。
 */
int64_t AddTime(int64_t left, int64_t right) {
    if ((right > 0 && left > (std::numeric_limits<int64_t>::max)() - right) ||
        (right < 0 && left < (std::numeric_limits<int64_t>::min)() - right))
        throw std::runtime_error("Preview time calculation is out of range");
    return left + right;
}
}

/**
 * 功能：检查停止或跳转代次，失效时抛PreviewInterrupted。
 * 参数：无。
 * 返回：无返回值。
 */
void PreviewReadControl::Check() const {
    if (Interrupted()) throw PreviewInterrupted();
}

/**
 * 功能：打开本地预览输入，并按需创建选中轨道的解码器。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 参数：control — 借用停止标志和代次号的读取控制信息，不能比会话活得更久。
 * 参数：streamIndex — 源轨道编号；-1表示仅探测，不创建该轨解码器。
 * 返回：无（构造函数）。
 */
PreviewInput::PreviewInput(const std::wstring& file, PreviewReadControl control, int streamIndex)
    : control_(control), deadline_(std::chrono::steady_clock::now() + IoTimeout), streamIndex_(streamIndex) {
    control_.Check();
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error))
        throw std::runtime_error("Preview requires an existing local file / 请选择已有本地文件");
    if (streamIndex < -1) throw std::invalid_argument("Invalid preview stream index");
    resources_.format = avformat_alloc_context();
    if (!resources_.format) throw std::bad_alloc();
    resources_.format->interrupt_callback = {Interrupt, this};
    Check(av_dict_set(&resources_.options, "protocol_whitelist", "file", 0), "Restrict preview to local files");
    const std::string path = Utf8(std::filesystem::absolute(file).wstring());
    deadline_ = std::chrono::steady_clock::now() + IoTimeout;
    int result = avformat_open_input(&resources_.format, path.c_str(), nullptr, &resources_.options);
    CheckIoResult(result, "Open preview input");
    deadline_ = std::chrono::steady_clock::now() + IoTimeout;
    result = avformat_find_stream_info(resources_.format, nullptr);
    CheckIoResult(result, "Read preview stream information");
    if (streamIndex_ < 0) return;
    if (static_cast<unsigned>(streamIndex_) >= resources_.format->nb_streams)
        throw std::runtime_error("Selected preview stream no longer exists");

    // 后续只需本轨数据；其他轨道不影响这份独立输入的解码与定位。
    for (unsigned i = 0; i < resources_.format->nb_streams; ++i)
        resources_.format->streams[i]->discard = static_cast<int>(i) == streamIndex_ ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    const AVStream* stream = Stream();
    if (stream->time_base.num <= 0 || stream->time_base.den <= 0)
        throw std::runtime_error("Invalid selected preview stream time base");
    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) throw std::runtime_error("Preview decoder unavailable");
    resources_.decoder = avcodec_alloc_context3(codec);
    if (!resources_.decoder) throw std::bad_alloc();
    CheckResult(avcodec_parameters_to_context(resources_.decoder, stream->codecpar), "Set preview decoder parameters");
    resources_.decoder->pkt_timebase = stream->time_base;
    resources_.decoder->thread_count = 1;
    resources_.decoder->max_pixels = 16000000;
    resources_.decoder->err_recognition = AV_EF_EXPLODE;
    CheckResult(avcodec_open2(resources_.decoder, codec, nullptr), "Open preview decoder");
}

/**
 * 功能：取得输入中选中的轨道，供当前线程借用。
 * 参数：无。
 * 返回：借用的源轨道指针，不能由调用方释放。
 */
const AVStream* PreviewInput::Stream() const {
    if (streamIndex_ < 0) throw std::logic_error("Preview input has no selected stream");
    return resources_.format->streams[streamIndex_];
}

/**
 * 功能：供FFmpeg查询停止、取消或超时请求；不直接释放资源。
 * 参数：opaque — 登记回调时附带的借用上下文指针；回调不能释放它。
 * 返回：非0表示应中断输入，0表示继续。
 */
int PreviewInput::Interrupt(void* opaque) {
    const auto* self = static_cast<const PreviewInput*>(opaque);
    return self->control_.Interrupted() || std::chrono::steady_clock::now() >= self->deadline_;
}

/**
 * 功能：先检查停止或跳转，再检查FFmpeg操作结果。
 * 参数：code — 待检查的API返回码。
 * 参数：stage — 失败时附带的操作名称。
 * 返回：无返回值。
 */
void PreviewInput::CheckResult(int code, const char* stage) const {
    control_.Check();
    Check(code, stage);
}

/**
 * 功能：检查输入操作的停止请求、超时及FFmpeg错误。
 * 参数：code — 待检查的API返回码。
 * 参数：stage — 失败时附带的操作名称。
 * 返回：无返回值。
 */
void PreviewInput::CheckIoResult(int code, const char* stage) const {
    control_.Check();
    if (std::chrono::steady_clock::now() >= deadline_)
        throw std::runtime_error(std::string(stage) + ": input IO timed out / 读取媒体超过10秒");
    Check(code, stage);
}

/**
 * 功能：向前定位到目标附近关键帧，并清空解码缓存。
 * 参数：absoluteUs — 相对源时间坐标的目标位置，微秒。
 * 返回：无返回值。
 */
void PreviewInput::Seek(int64_t absoluteUs) {
    control_.Check();
    const AVStream* stream = Stream();
    const int64_t timestamp = av_rescale_q_rnd(absoluteUs, Microseconds, stream->time_base, AV_ROUND_DOWN);
    if (timestamp == AV_NOPTS_VALUE) throw std::runtime_error("Preview seek time is out of range");
    deadline_ = std::chrono::steady_clock::now() + IoTimeout;
    const int result = av_seek_frame(resources_.format, streamIndex_, timestamp, AVSEEK_FLAG_BACKWARD);
    CheckIoResult(result, "Seek preview input to preceding keyframe");
    avcodec_flush_buffers(resources_.decoder);
    control_.Check();
}

/**
 * 功能：从输入读取一个编码包。
 * 参数：packet — 输出参数：由调用方拥有的AVPacket，接收读到的数据包。
 * 返回：0表示读到包；EOF/EAGAIN原样返回；其他错误抛异常。
 */
int PreviewInput::Read(AVPacket* packet) {
    control_.Check();
    if (!packet) throw std::invalid_argument("Preview read requires a packet");
    deadline_ = std::chrono::steady_clock::now() + IoTimeout;
    const int result = av_read_frame(resources_.format, packet);
    if (result == AVERROR_EOF || result == AVERROR(EAGAIN)) {
        CheckIoResult(0, "Read preview packet");
        return result;
    }
    CheckIoResult(result, "Read preview packet");
    return result;
}

/**
 * 功能：探测预览文件，复制所选轨道、时长和共同时间原点。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 参数：control — 借用停止标志和代次号的读取控制信息，不能比会话活得更久。
 * 返回：不借用输入上下文的轨道与时间信息副本。
 */
PreviewSource ReadPreviewSource(const std::wstring& file, PreviewReadControl control) {
    PreviewInput input(file, control);
    const AVFormatContext* format = input.Format();
    PreviewSource source;
    source.path = std::filesystem::absolute(file).wstring();
    for (unsigned i = 0; i < format->nb_streams; ++i) {
        const AVStream* stream = format->streams[i];
        if (source.videoStream < 0 && stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO &&
            !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC)) source.videoStream = static_cast<int>(i);
        if (source.audioStream < 0 && stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
            source.audioStream = static_cast<int>(i);
    }
    if (source.videoStream < 0) throw std::runtime_error("Preview requires a non-cover video stream / 文件中没有可预览的视频轨");
    const AVStream* video = format->streams[source.videoStream];
    const AVStream* audio = source.audioStream >= 0 ? format->streams[source.audioStream] : nullptr;
    if (format->start_time != AV_NOPTS_VALUE) source.originUs = format->start_time;
    else {
        bool found = false;
        for (const AVStream* stream : {video, audio}) {
            if (!stream || stream->start_time == AV_NOPTS_VALUE) continue;
            const int64_t start = ToMicroseconds(stream->start_time, stream->time_base);
            if (!found || start < source.originUs) source.originUs = start;
            found = true;
        }
    }
    bool allDurationsKnown = true;
    int64_t lastEnd = 0;
    for (const AVStream* stream : {video, audio}) {
        if (!stream) continue;
        if (stream->duration == AV_NOPTS_VALUE || stream->duration <= 0) { allDurationsKnown = false; continue; }
        const int64_t start = stream->start_time == AV_NOPTS_VALUE ? source.originUs :
            ToMicroseconds(stream->start_time, stream->time_base);
        const int64_t end = AddTime(start, ToMicroseconds(stream->duration, stream->time_base));
        if (source.originUs == (std::numeric_limits<int64_t>::min)())
            throw std::runtime_error("Invalid preview time origin");
        const int64_t relativeEnd = AddTime(end, -source.originUs);
        if (relativeEnd > lastEnd) lastEnd = relativeEnd;
    }
    if (allDurationsKnown && lastEnd > 0) source.durationUs = lastEnd;
    else if (format->duration != AV_NOPTS_VALUE && format->duration > 0) source.durationUs = format->duration;
    control.Check();
    return source;
}
}
