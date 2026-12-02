// 用途：集中管理FFmpeg错误、字符串转换及资源配套释放。
#include "FfmpegSupport.h"
namespace miniclip {
int64_t TranscodeSourceOrigin(const AVFormatContext* format, const AVStream* video, const AVStream* audio) {
    if (format->start_time != AV_NOPTS_VALUE) return format->start_time;
    int64_t origin = 0;
    bool found = false;
    for (const AVStream* stream : {video, audio}) {
        if (stream && stream->start_time != AV_NOPTS_VALUE) {
            const auto start = av_rescale_q(stream->start_time, stream->time_base, AVRational{1, AV_TIME_BASE});
            if (!found || start < origin) origin = start;
            found = true;
        }
    }
    return origin;
}

/**
 * 功能：把Windows宽字符串转换为UTF-8。
 * 参数：value — 待转成UTF-8的Windows宽字符串。
 * 返回：转换后的自有字符串；转换失败按本函数错误路径处理。
 */
std::string Utf8(const std::wstring& value) {
    if (value.empty()) return {};
    // 第一次调用只查目标字节数；空字符串已在上面处理，因此这里返回0就是转换失败。
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (!count) throw std::runtime_error("Invalid Unicode path");
    std::string result(count, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), result.data(), count, nullptr, nullptr))
        throw std::runtime_error("Path conversion failed");
    return result;
}

/**
 * 功能：检查FFmpeg返回码，失败时附带阶段信息抛异常。
 * 参数：code — 待检查的API返回码。
 * 参数：stage — 失败时附带的操作名称。
 * 返回：无返回值。
 * 注意：只接受FFmpeg错误码，不能代替HRESULT或Win32 BOOL检查。
 */
void Check(int code, const char* stage) {
    if (code >= 0) return;
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    if (av_strerror(code, text, sizeof(text)) < 0) strcpy_s(text, "Unknown FFmpeg error");
    throw std::runtime_error(std::string(stage) + ": " + text);
}

/**
 * 功能：分配AVFrame，并交给自动释放的智能指针管理。
 * 参数：无。
 * 返回：独占AVFrame的智能指针；分配失败抛异常。
 */
Frame NewFrame() {
    Frame p(av_frame_alloc());
    if (!p) throw std::bad_alloc();
    return p;
}

/**
 * 功能：分配AVPacket，并交给自动释放的智能指针管理。
 * 参数：无。
 * 返回：独占AVPacket的智能指针；分配失败抛异常。
 */
Packet NewPacket() {
    Packet p(av_packet_alloc());
    if (!p) throw std::bad_alloc();
    return p;
}
}
