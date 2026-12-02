// 用途：将解码音频统一为48kHz、S16、双声道，保存为WAV。
#pragma once
#include "../ffmpeg/FfmpegSupport.h"
namespace miniclip {
class WavWriter {
public:

    /**
     * 功能：独占创建WAV草稿，记录目标路径。
     * 参数：destination — 新输出文件的路径；不得覆盖已有文件。
     * 返回：无（构造函数）。
     */
    explicit WavWriter(const std::wstring& destination);

    /**
     * 功能：释放音频和文件资源，删除尚未完成的草稿。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~WavWriter();

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    WavWriter(const WavWriter&) = delete;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    WavWriter& operator=(const WavWriter&) = delete;

    /**
     * 功能：创建WAV容器、PCM编码器和输出流，写入文件头。
     * 参数：无。
     * 返回：无返回值。
     */
    void Open();

    /**
     * 功能：接收解码音频帧，转换为目标PCM后写入WAV。
     * 参数：input — 借用的原始音视频帧，本函数不接管所有权。
     * 返回：无返回值。
     */
    void Push(const AVFrame* input);

    /**
     * 功能：排空音频转换和编码，完成WAV并发布文件。
     * 参数：无。
     * 返回：无返回值。
     */
    void Finish();

    /**
     * 功能：读取已写入的音频帧数（同一时刻包含所有声道）。
     * 参数：无。
     * 返回：已写音频帧数；乘以声道数才是所有声道的样本总数。
     */
    int64_t Samples() const;
private:

    /**
     * 功能：将输入音频转换为48kHz、S16、双声道PCM。
     * 参数：input — 借用的原始音视频帧，本函数不接管所有权。
     * 返回：本次重采样实际产出的音频帧数。
     */
    int Convert(const AVFrame* input);

    /**
     * 功能：取尽PCM编码包，写入WAV并更新已写音频帧数。
     * 参数：无。
     * 返回：无返回值。
     */
    void Receive();

    /**
     * 功能：向PCM编码器送帧，并取出可用包。
     * 参数：frame — 借用的音视频帧；Send/SendEncoded传空帧表示输入结束。
     * 返回：无返回值。
     */
    void Send(const AVFrame* frame);
    // 路径、输出上下文、编码器和转换器都由本对象持有；stream_只借用，随output_释放。
    std::wstring destination_, temporary_;
    bool openAttempted_ = false, opened_ = false, finishing_ = false;
    AVFormatContext* output_ = nullptr;
    AVCodecContext* encoder_ = nullptr;
    AVStream* stream_ = nullptr; // 借用，随 output_ 释放
    SwrContext* resampler_ = nullptr;
    AVChannelLayout inputLayout_{};
    int inputRate_ = 0, inputFormat_ = -1;
    int64_t samples_ = 0;
    bool published_ = false;
};
}
