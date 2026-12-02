// 用途：探测媒体容器与轨道参数，并将结果排成文字。
#pragma once
#include <atomic>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
namespace miniclip {
struct MediaRational {
    int numerator = 0;   // 分子
    int denominator = 0; // 分母；0表示未知，不可直接相除
};
struct MediaStreamInfo {
    int index = 0;
    std::string type, codecName, codecDescription;
    MediaRational timeBase, averageFrameRate, referenceFrameRate;
    std::optional<double> durationSeconds;
    std::optional<int64_t> bitRate;
    std::optional<int> sampleRate, channels, width, height;
    std::string channelLayout, sampleFormat, pixelFormat, language;
    bool attachedPicture = false; // 封面图片也可能表现为视频流，不假装是动态视频
};
struct MediaInfo {
    std::string path, containerName, containerDescription;
    std::optional<double> durationSeconds;
    std::optional<int64_t> bitRate;
    std::vector<MediaStreamInfo> streams;
};
class MediaProbeCancelled : public std::runtime_error {
public:

    /**
     * 功能：创建媒体探测取消的专用异常。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    MediaProbeCancelled() : std::runtime_error("Media probe cancelled / 已取消媒体探测") {}
};

/**
 * 功能：打开媒体文件，探测并复制容器及各轨道信息。
 * 参数：path — 本地输入文件路径（Windows宽字符串）。
 * 参数：cancel — 借用的取消标志；为true时取消；空指针表示不监听。
 * 返回：自有媒体信息；关闭输入后仍可使用。
 */
MediaInfo ProbeMediaFile(const std::wstring& path, const std::atomic<bool>* cancel = nullptr);

/**
 * 功能：把探测结果排成可在窗口或控制台显示的文字。
 * 参数：info — 自有媒体信息，包括容器和轨道参数。
 * 返回：含中文字段说明的UTF-8文字。
 */
std::string FormatMediaInfo(const MediaInfo& info);
}
