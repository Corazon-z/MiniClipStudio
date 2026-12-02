// 这个模块拥有一条 MP4 输出轨的编码器，供单文件、录制和时间轴复用。
#pragma once
#include "../../export/Transcode.h"
#include "../mux/Mp4Output.h"
#include <map>

namespace miniclip {
class Mp4TrackEncoder {
public:
    /// 功能：建立 H.264 或 AAC 编码器与输出轨；参数：output、options、video、width、height、metrics、cancel — 输出、配置、轨道类型、宽高、计时和取消；返回：无。
    Mp4TrackEncoder(Mp4Output& output, const TranscodeOptions& options, bool video, int width, int height,
                    TranscodeMetrics& metrics, const std::atomic<bool>* cancel);
    /// 功能：释放编码器；参数：无；返回：无。
    ~Mp4TrackEncoder();
    Mp4TrackEncoder(const Mp4TrackEncoder&) = delete;
    Mp4TrackEncoder& operator=(const Mp4TrackEncoder&) = delete;

    /// 功能：提供规范化目标；参数：无；返回：仅在本对象存活时有效的只读编码配置。
    const AVCodecContext& Context() const { return *codec_; }
    /// 功能：提交一帧并写出可用的包；参数：frame — 带输出时间和时长的借用帧；返回：无。
    void WriteFrame(AVFrame* frame);
    /// 功能：在末尾取尽编码器的延迟包；参数：无；返回：无。
    void Finish();

private:
    /// 功能：读取可用的已编码包并封装；参数：无；返回：EAGAIN 或 EOF，其他失败抛异常。
    int Receive();
    /// 功能：送一帧后取包；参数：frame — 借用帧或排空标记；返回：无。
    void Send(AVFrame* frame);
    Mp4Output& output_;
    TranscodeMetrics& metrics_;
    const std::atomic<bool>* cancel_;
    AVCodecContext* codec_ = nullptr;
    AVStream* stream_ = nullptr;
    Packet packet_;
    int64_t lastDts_ = AV_NOPTS_VALUE;
    std::map<int64_t, int64_t> durations_;
};
}
