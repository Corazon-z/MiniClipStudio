// 用途：组织文件转码：读包、处理轨道、更新进度并发布MP4。
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>

namespace miniclip {
struct TranscodeOptions {
    std::wstring inputFile, outputFile;
    int width = 0, height = 0; // 同时为0：沿用输入尺寸；同时非0：指定偶数尺寸
    int framesPerSecond = 30; // 本阶段输出恒定整数帧率
    bool includeAudio = true; // 有音轨时取第一条；false只导出画面
    int sampleRate = 48000, channels = 2;
    double startSeconds = 0; // 相对输入共同起点，非系统时间
    double durationSeconds = 0; // 0：一直到输入结束
    int processingThreads = 1; // 解码/过滤/编码的共享配置，不是整个进程的线程总数
};
struct TranscodeProgress {
    int64_t videoFrames = 0, audioSamples = 0;
    double mediaSeconds = 0;
};
struct TranscodeMetrics {
    double totalSeconds = 0, cpuSeconds = 0;
    double decodeSeconds = 0, filterSeconds = 0, encodeSeconds = 0, muxSeconds = 0;
    uint64_t peakWorkingSetBytes = 0, outputBytes = 0;
    int64_t videoFrames = 0, audioSamples = 0, decodedVideoFrames = 0;
    int width = 0, height = 0, audioTracks = 0;
};
class TranscodeCancelled : public std::runtime_error {
public:

    /**
     * 功能：创建转码取消的专用异常。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    TranscodeCancelled() : std::runtime_error("Export cancelled / 已取消导出，未发布输出") {}
};

/**
 * 功能：解码所选音视频轨道，处理后重新编码并发布MP4。
 * 参数：options — 转码配置，包括路径、裁剪区间、尺寸和编码参数。
 * 参数：cancel — 借用的取消标志；为true时取消；空指针表示不监听。
 * 参数：onProgress — 可选的同步进度回调，在导出线程执行。
 * 返回：导出统计，包括帧数、音频帧数、字节数及耗时。
 * 注意：同步在调用线程执行耗时工作；GUI应交给后台会话调用。
 */
TranscodeMetrics ExportMp4(const TranscodeOptions& options, const std::atomic<bool>* cancel = nullptr,
    const std::function<void(const TranscodeProgress&)>& onProgress = {});
}
