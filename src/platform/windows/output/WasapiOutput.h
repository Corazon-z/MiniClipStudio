// 用途：通过WASAPI共享模式输出PCM，并读取设备时钟。
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
// Windows SDK的AudioClient/AudioRenderClient管理音频会话与GetBuffer/ReleaseBuffer，不属于FFmpeg。
#include <audioclient.h>
// MMDevice接口查找当前默认输出端点，WRL的ComPtr负责自动释放COM接口引用。
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <cstdint>

namespace miniclip {
class WasapiOutput {
public:

    /**
     * 功能：初始化当前线程的COM音频环境。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    WasapiOutput();

    /**
     * 功能：停止设备并释放WASAPI接口、事件和COM环境。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~WasapiOutput();

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    WasapiOutput(const WasapiOutput&) = delete;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    WasapiOutput& operator=(const WasapiOutput&) = delete;

    /**
     * 功能：打开默认播放设备，建立共享模式音频缓冲及事件。
     * 参数：无。
     * 返回：无返回值。
     */
    void Open();

    /**
     * 功能：读取设备中仍等待播放的音频帧数。
     * 参数：无。
     * 返回：设备尚未消费的音频帧数。
     */
    UINT32 Padding() const;

    /**
     * 功能：读取设备音频缓冲区的总帧数。
     * 参数：无。
     * 返回：设备缓冲容量，单位音频帧。
     */
    UINT32 Capacity() const { return capacity_; }

    /**
     * 功能：将双声道float样本按指定音量写入设备缓冲。
     * 参数：samples — 借用的48kHz双声道float样本缓冲。
     * 参数：frames — 本次提交的音频帧数，每帧包含两个声道。
     * 参数：volume — 音量增益，0为静音、1为原音量。
     * 返回：无返回值。
     */
    void Write(const float* samples, UINT32 frames, float volume);

    /**
     * 功能：启动Windows音频设备消费缓冲数据。
     * 参数：无。
     * 返回：无返回值。
     */
    void Start();

    /**
     * 功能：暂停设备消费，保留尚未播放的缓冲数据。
     * 参数：无。
     * 返回：无返回值。
     */
    void Pause();

    /**
     * 功能：短时等待设备缓冲事件，随后让调用者重新检查状态。
     * 参数：无。
     * 返回：无返回值。
     */
    void Wait();

    /**
     * 功能：取得设备音频时钟，并记录本段起点。
     * 参数：无。
     * 返回：无返回值。
     */
    void EnableClock();

    /**
     * 功能：读取相对本段起点的设备音频时钟秒数。
     * 参数：无。
     * 返回：本段设备时钟秒数。
     */
    double ClockSeconds();

    /**
     * 功能：在设备已停止时清空旧音频缓冲。
     * 参数：无。
     * 返回：无返回值。
     */
    void ResetStopped();
private:
    // COM环境必须晚于全部接口释放；析构中明确reset，再CoUninitialize。
    bool comInitialized_ = false;
    bool started_ = false;
    HANDLE ready_ = nullptr;
    UINT32 capacity_ = 0;
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator_;
    Microsoft::WRL::ComPtr<IMMDevice> device_;
    Microsoft::WRL::ComPtr<IAudioClient> client_;
    Microsoft::WRL::ComPtr<IAudioRenderClient> render_;
    Microsoft::WRL::ComPtr<IAudioClock> clock_;
    uint64_t clockFrequency_ = 0;
};
}
