// 用途：导出视频首帧PNG，并顺序解码统计完整帧数。
#pragma once
#include <atomic>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

namespace miniclip {
struct VideoFrameExportResult {
    int streamIndex = -1;
    int width = 0, height = 0;
    int64_t decodedFrames = 0;
    std::optional<double> firstFrameSeconds;
    std::wstring outputFile;
};
class VideoExportCancelled : public std::runtime_error {
public:

    /**
     * 功能：创建视频导出取消的专用异常。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    VideoExportCancelled() : std::runtime_error("Video export cancelled / 已取消视频帧导出") {}
};

/**
 * 功能：保存视频第一帧PNG，并继续顺序解码统计总帧数。
 * 参数：inputFile — 本地输入文件路径（Windows宽字符串）。
 * 参数：outputPng — 输出路径或输出前缀；成品文件不得覆盖已有文件。
 * 参数：cancel — 借用的取消标志；为true时取消；空指针表示不监听。
 * 返回：首帧尺寸、时间、轨道号及完整解码帧数。
 */
VideoFrameExportResult ExportFirstVideoFrame(const std::wstring& inputFile,
    const std::wstring& outputPng, const std::atomic<bool>* cancel = nullptr);
}
