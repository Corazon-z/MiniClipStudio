// 用途：定义预览画面、音频块、共同时间信息和取消控制。
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace miniclip {
inline constexpr int PreviewRate = 48000;
inline constexpr int PreviewChannels = 2;
inline constexpr int PreviewBlockFrames = 1024;
struct PreviewSource {
    std::wstring path;
    int videoStream = -1, audioStream = -1;
    int64_t originUs = 0;
    std::optional<int64_t> durationUs;
};
struct PreviewReadControl {
    const std::atomic<bool>& stop;
    const std::atomic<uint64_t>& requestedGeneration;
    uint64_t generation;

    /**
     * 功能：检查是否停止，或当前跳转代次是否已过期。
     * 参数：无。
     * 返回：非0表示应中断输入，0表示继续。
     */
    bool Interrupted() const { return stop.load() || requestedGeneration.load() != generation; }

    /**
     * 功能：检查停止或跳转代次，失效时抛PreviewInterrupted。
     * 参数：无。
     * 返回：无返回值。
     */
    void Check() const;
};
struct PreviewInterrupted : std::runtime_error {

    /**
     * 功能：创建预览停止或旧代失效的专用异常。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    PreviewInterrupted() : std::runtime_error("Preview request superseded or stopped") {}
};
struct PreviewPicture {
    uint64_t generation = 0;
    int64_t ptsUs = 0, durationUs = 0;
    bool finalFrame = false; // 末图可保持到声音结束；seek到纯音频尾段也重新解出本代末图。
    int width = 0, height = 0;
    std::vector<uint8_t> bgra; // 自上向下，每行width*4字节，像素由本对象拥有。
};
struct PreviewAudioBlock {
    uint64_t generation = 0;
    int64_t startSample = 0; // 文件共同原点后的48kHz音频帧编号，不是字节位置。
    int frames = 0;
    std::array<float, PreviewBlockFrames * PreviewChannels> samples{};
};
struct PreviewDecodeResult {
    int64_t frames = 0;
    int64_t endUs = 0;
};
}
