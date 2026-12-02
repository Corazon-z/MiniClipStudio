// 用途：探测媒体容器与轨道参数，并将结果排成文字。
#include "MediaProbe.h"
#include "../ffmpeg/FfmpegSupport.h"
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <sstream>
extern "C" {
#include <libavutil/pixdesc.h>
}
namespace miniclip {
namespace {
struct ProbeReadState {
    const std::atomic<bool>* cancel;
    std::chrono::steady_clock::time_point deadline;
};

/**
 * 功能：向FFmpeg报告媒体探测是否应取消或超时。
 * 参数：opaque — 登记回调时附带的借用上下文指针；回调不能释放它。
 * 返回：非0表示应中断输入，0表示继续。
 */
int InterruptProbe(void* opaque) {
    const auto* state = static_cast<const ProbeReadState*>(opaque);
    return (state->cancel && state->cancel->load()) ||
        std::chrono::steady_clock::now() >= state->deadline;
}

/**
 * 功能：检查媒体探测的取消标志和截止时间。
 * 参数：state — 待检查的播放状态或探测控制信息。
 * 返回：无返回值。
 */
void CheckProbeState(const ProbeReadState& state) {
    if (state.cancel && state.cancel->load()) throw MediaProbeCancelled();
    if (std::chrono::steady_clock::now() >= state.deadline)
        throw std::runtime_error("Media probe timed out / 媒体探测超时");
}

/**
 * 功能：将有效的时间值转换为可选秒数。
 * 参数：duration — 以unit为单位的时长。
 * 参数：unit — 时间单位，每一格对应多少秒。
 * 返回：有效秒数；未知或非法时间为nullopt。
 */
std::optional<double> ReadDuration(int64_t duration, AVRational unit) {
    if (duration == AV_NOPTS_VALUE || duration < 0 || unit.num <= 0 || unit.den <= 0) return std::nullopt;
    return duration * av_q2d(unit);
}

/**
 * 功能：保留正码率，缺失或非法值转为未知。
 * 参数：value — 源码率，bit/s；非正数表示未知。
 * 返回：正码率（bit/s）；未知或非法值为nullopt。
 */
std::optional<int64_t> ReadBitRate(int64_t value) {
    return value > 0 ? std::optional<int64_t>(value) : std::nullopt;
}

/**
 * 功能：将FFmpeg分数复制为自有的可选数值。
 * 参数：value — 待转换或检查的值。
 * 返回：有效分数的自有副本，无效分数保持未知。
 */
MediaRational CopyRational(AVRational value) { return {value.num, value.den}; }

/**
 * 功能：复制单条轨道的编码、时间及音视频参数。
 * 参数：stream — 借用的轨道，用于读取参数或时间基。
 * 返回：不借用AVStream内存的轨道信息副本。
 */
MediaStreamInfo ReadStreamInformation(const AVStream* stream) {
    MediaStreamInfo info;
    const AVCodecParameters* parameters = stream->codecpar; // 借用，不单独释放
    info.index = stream->index;
    const char* type = av_get_media_type_string(parameters->codec_type);
    info.type = type ? type : "unknown";
    info.codecName = parameters->codec_id == AV_CODEC_ID_NONE ? "unknown" : avcodec_get_name(parameters->codec_id);
    const AVCodecDescriptor* description = avcodec_descriptor_get(parameters->codec_id);
    if (description && description->long_name) info.codecDescription = description->long_name;
    info.timeBase = CopyRational(stream->time_base);
    info.durationSeconds = ReadDuration(stream->duration, stream->time_base);
    info.bitRate = ReadBitRate(parameters->bit_rate);
    const AVDictionaryEntry* language = av_dict_get(stream->metadata, "language", nullptr, 0);
    if (language) info.language = language->value;
    // 音轨读取采样率/声道布局/样本格式；画面轨读取尺寸/像素格式/帧率/封面标记。
    if (parameters->codec_type == AVMEDIA_TYPE_AUDIO) {
        if (parameters->sample_rate > 0) info.sampleRate = parameters->sample_rate;
        if (parameters->ch_layout.nb_channels > 0) {
            info.channels = parameters->ch_layout.nb_channels;
            char layout[256]{};
            Check(av_channel_layout_describe(&parameters->ch_layout, layout, sizeof(layout)), "Describe audio layout");
            info.channelLayout = layout;
        }
        const char* format = av_get_sample_fmt_name(static_cast<AVSampleFormat>(parameters->format));
        if (format) info.sampleFormat = format;
    } else if (parameters->codec_type == AVMEDIA_TYPE_VIDEO) {
        if (parameters->width > 0) info.width = parameters->width;
        if (parameters->height > 0) info.height = parameters->height;
        const char* format = av_get_pix_fmt_name(static_cast<AVPixelFormat>(parameters->format));
        if (format) info.pixelFormat = format;
        info.averageFrameRate = CopyRational(stream->avg_frame_rate);
        info.referenceFrameRate = CopyRational(stream->r_frame_rate);
        info.attachedPicture = (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
    }
    return info;
}

/**
 * 功能：保留已知文字，空字符串显示为未知。
 * 参数：value — 待转换或排版的UTF-8文字。
 * 返回：排版后的自有字符串；缺失数据标记为未知。
 */
std::string KnownText(const std::string& value) { return value.empty() ? "未知" : value; }

/**
 * 功能：把可选数值排成文字，缺失时显示未知。
 * 参数：value — 待转换或检查的值。
 * 返回：排版后的自有字符串；缺失数据标记为未知。
 */
std::string Number(const std::optional<int>& value) { return value ? std::to_string(*value) : "未知"; }

/**
 * 功能：将可选码率排成文字。
 * 参数：value — 待转换或检查的值。
 * 返回：排版后的自有字符串；缺失数据标记为未知。
 */
std::string Rate(const std::optional<int64_t>& value) { return value ? std::to_string(*value) + " bit/s" : "未知"; }

/**
 * 功能：将可选时长排成秒数文字。
 * 参数：value — 待转换或检查的值。
 * 返回：排版后的自有字符串；缺失数据标记为未知。
 */
std::string Duration(const std::optional<double>& value) {
    if (!value) return "未知";
    std::ostringstream text;
    text << std::fixed << std::setprecision(6) << *value << " s";
    return text.str();
}

/**
 * 功能：把时间基或帧率分数排成易读文字。
 * 参数：value — 待转换或检查的值。
 * 参数：frameRate — 是否额外显示分数所表示的每秒帧数。
 * 返回：排版后的自有字符串；缺失数据标记为未知。
 */
std::string Rational(MediaRational value, bool frameRate) {
    if (value.numerator <= 0 || value.denominator <= 0) return "未知";
    std::ostringstream text;
    text << value.numerator << '/' << value.denominator;
    if (frameRate) text << " (" << std::fixed << std::setprecision(3)
        << static_cast<double>(value.numerator) / value.denominator << " frame/s)";
    return text.str();
}
}

/**
 * 功能：打开媒体文件，探测并复制容器及各轨道信息。
 * 参数：path — 本地输入文件路径（Windows宽字符串）。
 * 参数：cancel — 借用的取消标志；为true时取消；空指针表示不监听。
 * 返回：自有媒体信息；关闭输入后仍可使用。
 */
MediaInfo ProbeMediaFile(const std::wstring& path, const std::atomic<bool>* cancel) {
    ProbeReadState state{cancel, std::chrono::steady_clock::now() + std::chrono::seconds(15)};
    CheckProbeState(state);
    std::error_code fileError;
    if (!std::filesystem::is_regular_file(path, fileError))
        throw std::runtime_error("Input is not a readable local regular file / 找不到本地普通文件");
    // 绝对文件路径不会被误当成网络URL；本阶段不探测网络流。
    const std::string inputPath = Utf8(std::filesystem::absolute(path).wstring());
    // 先准备输入上下文并安装中断回调，再限制file协议；接下来的open_input和find_stream_info才真正读取媒体。
    InputResources input;
    input.format = avformat_alloc_context();
    if (!input.format) throw std::bad_alloc();
    input.format->interrupt_callback = {InterruptProbe, &state}; // state比input先创建、后销毁
    Check(av_dict_set(&input.options, "protocol_whitelist", "file", 0), "Set local-file protocol");
    int result = avformat_open_input(&input.format, inputPath.c_str(), nullptr, &input.options);
    CheckProbeState(state);
    Check(result, "Open media file / 打开媒体文件");
    result = avformat_find_stream_info(input.format, nullptr);
    CheckProbeState(state);
    Check(result, "Read stream information / 识别媒体轨道");
    if (!input.format->nb_streams) throw std::runtime_error("No media streams / 没有可识别的媒体轨道");
    // 先复制容器总信息，再逐轨读取。字符串都抄到自己的对象里，不返回AVStream或字典条目的借用指针。
    MediaInfo info;
    info.path = inputPath;
    if (input.format->iformat->name) info.containerName = input.format->iformat->name;
    if (input.format->iformat->long_name) info.containerDescription = input.format->iformat->long_name;
    info.durationSeconds = ReadDuration(input.format->duration, AVRational{1, AV_TIME_BASE});
    info.bitRate = ReadBitRate(input.format->bit_rate);
    for (unsigned i = 0; i < input.format->nb_streams; ++i) {
        CheckProbeState(state);
        info.streams.push_back(ReadStreamInformation(input.format->streams[i]));
    }
    return info; // 字符串/数字已经复制；input析构关闭文件，报告仍然有效
}

/**
 * 功能：把探测结果排成可在窗口或控制台显示的文字。
 * 参数：info — 自有媒体信息，包括容器和轨道参数。
 * 返回：含中文字段说明的UTF-8文字。
 */
std::string FormatMediaInfo(const MediaInfo& info) {
    std::ostringstream text;
    text << "File (文件): " << info.path << '\n'
         << "Container (容器): " << KnownText(info.containerName) << " / " << KnownText(info.containerDescription) << '\n'
         << "Duration (总时长): " << Duration(info.durationSeconds) << '\n'
         << "Bit rate (总码率): " << Rate(info.bitRate) << '\n'
         << "Streams (轨道数量): " << info.streams.size() << '\n';
    for (const auto& stream : info.streams) {
        text << "\nStream #" << stream.index << " (轨道): " << stream.type << '\n'
             << "  Codec (编码): " << KnownText(stream.codecName) << " / " << KnownText(stream.codecDescription) << '\n'
             << "  Time base (时间刻度): " << Rational(stream.timeBase, false) << '\n'
             << "  Duration (轨道时长): " << Duration(stream.durationSeconds) << '\n'
             << "  Bit rate (轨道码率): " << Rate(stream.bitRate) << '\n'
             << "  Language (语言标记): " << KnownText(stream.language) << '\n';
        if (stream.type == "audio") {
            text << "  Sample rate (每秒采样数): " << Number(stream.sampleRate) << " Hz\n"
                 << "  Channels (声道数量): " << Number(stream.channels) << '\n'
                 << "  Channel layout (声道排列): " << KnownText(stream.channelLayout) << '\n'
                 << "  Sample format (样本存法): " << KnownText(stream.sampleFormat) << '\n';
        } else if (stream.type == "video") {
            text << "  Size (宽x高): " << Number(stream.width) << 'x' << Number(stream.height) << '\n'
                 << "  Pixel format (像素存法): " << KnownText(stream.pixelFormat) << '\n'
                 << "  Average frame rate (平均帧率): " << Rational(stream.averageFrameRate, true) << '\n'
                 << "  Reference frame rate (参考帧率): " << Rational(stream.referenceFrameRate, true) << '\n'
                 << "  Attached picture (是否封面): " << (stream.attachedPicture ? "是" : "否") << '\n';
        }
    }
    text << "\n说明：信息来自文件和FFmpeg探测；未知不是0。帧率字段不能单独证明视频恒定帧率。\n";
    return text.str();
}
}
