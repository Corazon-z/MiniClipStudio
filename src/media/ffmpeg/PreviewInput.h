// 用途：管理单线程预览输入、解码器、关键帧定位和输入中断。
#pragma once
#include "FfmpegSupport.h"
#include "../../playback/PreviewTypes.h"

namespace miniclip {
class PreviewInput {
public:

    /**
     * 功能：打开本地预览输入，并按需创建选中轨道的解码器。
     * 参数：file — 本地输入文件路径（Windows宽字符串）。
     * 参数：control — 借用停止标志和代次号的读取控制信息，不能比会话活得更久。
     * 参数：streamIndex — 源轨道编号；-1表示仅探测，不创建该轨解码器。
     * 返回：无（构造函数）。
     */
    PreviewInput(const std::wstring& file, PreviewReadControl control, int streamIndex = -1);
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    PreviewInput(const PreviewInput&) = delete;
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    PreviewInput& operator=(const PreviewInput&) = delete;

    /**
     * 功能：取得本输入的容器上下文，供当前线程借用。
     * 参数：无。
     * 返回：借用的AVFormatContext指针，不能由调用方释放。
     */
    AVFormatContext* Format() const { return resources_.format; }
    /**
     * 功能：取得本输入的解码器上下文，供当前线程借用。
     * 参数：无。
     * 返回：借用的AVCodecContext指针，不能由调用方释放。
     */
    AVCodecContext* Decoder() const { return resources_.decoder; }
    /**
     * 功能：取得输入中选中的轨道，供当前线程借用。
     * 参数：无。
     * 返回：借用的源轨道指针，不能由调用方释放。
     */
    const AVStream* Stream() const;

    /**
     * 功能：向前定位到目标附近关键帧，并清空解码缓存。
     * 参数：absoluteUs — 相对源时间坐标的目标位置，微秒。
     * 返回：无返回值。
     */
    void Seek(int64_t absoluteUs);

    /**
     * 功能：从输入读取一个编码包。
     * 参数：packet — 输出参数：由调用方拥有的AVPacket，接收读到的数据包。
     * 返回：0表示读到包；EOF/EAGAIN原样返回；其他错误抛异常。
     */
    int Read(AVPacket* packet);

    /**
     * 功能：先检查停止或跳转，再检查FFmpeg操作结果。
     * 参数：code — 待检查的API返回码。
     * 参数：stage — 失败时附带的操作名称。
     * 返回：无返回值。
     */
    void CheckResult(int code, const char* stage) const;
private:

    /**
     * 功能：供FFmpeg查询停止、取消或超时请求；不直接释放资源。
     * 参数：opaque — 登记回调时附带的借用上下文指针；回调不能释放它。
     * 返回：非0表示应中断输入，0表示继续。
     */
    static int Interrupt(void* opaque);

    /**
     * 功能：检查输入操作的停止请求、超时及FFmpeg错误。
     * 参数：code — 待检查的API返回码。
     * 参数：stage — 失败时附带的操作名称。
     * 返回：无返回值。
     */
    void CheckIoResult(int code, const char* stage) const;
    PreviewReadControl control_;
    std::chrono::steady_clock::time_point deadline_;
    int streamIndex_ = -1;
    InputResources resources_;
};

/**
 * 功能：探测预览文件，复制所选轨道、时长和共同时间原点。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 参数：control — 借用停止标志和代次号的读取控制信息，不能比会话活得更久。
 * 返回：不借用输入上下文的轨道与时间信息副本。
 */
PreviewSource ReadPreviewSource(const std::wstring& file, PreviewReadControl control);
}
