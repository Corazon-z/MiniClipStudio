// 用途：集中管理FFmpeg错误、字符串转换及资源配套释放。
#pragma once
#include <atomic>
#include <string>
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <thread>
#include <chrono>
// 下面才是真正的第三方FFmpeg头文件。extern "C"使C++按FFmpeg的C接口链接，具体职责分开说明。
extern "C" {
// libavformat负责读写容器：S01读取文件/轨道信息，S02—S04拆出编码包，WAV和S03 MP4输出也靠它封装。
#include <libavformat/avformat.h>
// libavdevice把设备接入FFmpeg；已有录音用它枚举/打开DirectShow麦克风，S04扬声器输出则使用WASAPI。
#include <libavdevice/avdevice.h>
// libavcodec负责包与帧之间的编解码；S02还原视频帧并编码PNG，S03编码H.264/AAC，S04把音轨包还原成声音样本。
// AVPacket装一包编码数据，音频包不保证是PCM；AVFrame描述可处理的声音样本或图像及其规格。
#include <libavcodec/avcodec.h>
// libavutil提供公共数据和辅助运算：声道布局说明左右如何排列，错误工具把错误码翻成文字，数学工具换算时间单位。
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
// libswresample负责音频重采样/声道/样本格式转换；录音统一成48k/S16/stereo，S04统一成48k/float/stereo。
#include <libswresample/swresample.h>
}

namespace miniclip {

/**
 * 功能：把Windows宽字符串转换为UTF-8。
 * 参数：value — 待转成UTF-8的Windows宽字符串。
 * 返回：转换后的自有字符串；转换失败按本函数错误路径处理。
 */
std::string Utf8(const std::wstring& value);

/// 功能：求转码的共同源时间原点；参数：format、video、audio — 借用容器和所选轨道，可缺轨；返回：微秒。
int64_t TranscodeSourceOrigin(const AVFormatContext* format, const AVStream* video, const AVStream* audio);

/**
 * 功能：检查FFmpeg返回码，失败时附带阶段信息抛异常。
 * 参数：code — 待检查的API返回码。
 * 参数：stage — 失败时附带的操作名称。
 * 返回：无返回值。
 * 注意：只接受FFmpeg错误码，不能代替HRESULT或Win32 BOOL检查。
 */
void Check(int code, const char* stage);
// FFmpeg资源必须匹配其free接口；下面两个删除器由unique_ptr自动调用。
struct FrameDelete {

    /**
     * 功能：按资源类型调用对应释放函数，供智能指针自动清理。
     * 参数：p — 需要释放的FFmpeg资源指针，释放责任由该删除器承担。
     * 返回：无返回值。
     */
    void operator()(AVFrame* p) const { av_frame_free(&p); }
};
struct PacketDelete {

    /**
     * 功能：按资源类型调用对应释放函数，供智能指针自动清理。
     * 参数：p — 本次借用的编码包，不转移包对象所有权。
     * 返回：无返回值。
     */
    void operator()(AVPacket* p) const { av_packet_free(&p); }
};
// 空录音用这个异常单独报告，调用者据此判断没有声音数据，不把真正的磁盘/编码故障当成取消。
struct NoSamples : std::runtime_error {

    /**
     * 功能：创建无有效音频样本的专用异常。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    NoSamples() : std::runtime_error("No audio samples recorded; no WAV file was saved") {}
};
// Frame和Packet把释放责任交给智能指针；每轮unref清内容，离开作用域时再由删除器归还整个对象。
using Frame = std::unique_ptr<AVFrame, FrameDelete>;
using Packet = std::unique_ptr<AVPacket, PacketDelete>;

/**
 * 功能：分配AVFrame，并交给自动释放的智能指针管理。
 * 参数：无。
 * 返回：独占AVFrame的智能指针；分配失败抛异常。
 */
Frame NewFrame();

/**
 * 功能：分配AVPacket，并交给自动释放的智能指针管理。
 * 参数：无。
 * 返回：独占AVPacket的智能指针；分配失败抛异常。
 */
Packet NewPacket();
// 这个对象把当前线程的输入会话、解码器和选项放在一起保管，离开作用域时自动释放（RAII）。
// 正常返回或抛异常都会收回资源，因此不能把内部指针复制给另一份所有者。
struct InputResources {
    AVFormatContext* format = nullptr;
    AVCodecContext* decoder = nullptr;
    AVDictionary* options = nullptr;

    /**
     * 功能：建立为空的FFmpeg输入资源集合。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    InputResources() = default;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    InputResources(const InputResources&) = delete;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    InputResources& operator=(const InputResources&) = delete;

    /**
     * 功能：释放本对象拥有的解码器、输入上下文及选项字典。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~InputResources() {
        av_dict_free(&options);
        avcodec_free_context(&decoder);
        avformat_close_input(&format);
    }
};

}
