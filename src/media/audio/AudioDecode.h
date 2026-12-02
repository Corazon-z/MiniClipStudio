// 用途：将首音轨解码为48kHz双声道float PCM，分块交给播放器。
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>

namespace miniclip {
inline constexpr int PlaybackRate = 48000;
inline constexpr int PlaybackChannels = 2;
inline constexpr int PcmBlockFrames = 1024;
struct PcmBlock {
    std::array<float, PcmBlockFrames * PlaybackChannels> samples{};
    int frames = 0; // 音频帧=同一时刻左右声道各一个样本，不是视频画面。
};
struct AudioDecodeResult {
    int streamIndex = -1;
    int64_t frames = 0;
};
struct PlaybackCancelled : std::runtime_error {

    /**
     * 功能：创建音频播放取消的专用异常。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    PlaybackCancelled() : std::runtime_error("Audio playback stopped / 已停止播放") {}
};

/**
 * 功能：把文件首音轨转换为48kHz双声道float PCM，分块交付。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 参数：stop — 共享停止标志；true表示应结束当前工作。
 * 参数：consume — 同步接收自有PCM块或画面的回调；抛异常可终止处理。
 * 返回：实际输出的PCM音频帧总数等解码结果。
 * 注意：同步在调用线程执行耗时工作；GUI应交给后台会话调用。
 */
AudioDecodeResult DecodeAudioFile(const std::wstring& file, const std::atomic<bool>& stop,
    const std::function<void(PcmBlock)>& consume);
}
