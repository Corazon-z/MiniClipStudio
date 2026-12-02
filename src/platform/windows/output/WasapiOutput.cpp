// 用途：通过WASAPI共享模式输出PCM，并读取设备时钟。
#include "WasapiOutput.h"
#include "../../../media/audio/AudioDecode.h"
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <utility>
#pragma comment(lib, "ole32.lib")

namespace miniclip {
namespace {

/**
 * 功能：检查Windows音频接口返回码，失败时抛异常。
 * 参数：result — Windows API返回的HRESULT。
 * 参数：stage — 失败时附带的操作名称。
 * 返回：无返回值。
 */
void CheckWindows(HRESULT result, const char* stage) {
    if (SUCCEEDED(result)) return;
    char text[240]{};
    sprintf_s(text, "%s: HRESULT=0x%08lX (check default output device / 检查默认扬声器或耳机)", stage, static_cast<unsigned long>(result));
    throw std::runtime_error(text);
}
}

/**
 * 功能：初始化当前线程的COM音频环境。
 * 参数：无。
 * 返回：无（构造函数）。
 */
WasapiOutput::WasapiOutput() {
    CheckWindows(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "Initialize playback COM");
    comInitialized_ = true;
}

/**
 * 功能：停止设备并释放WASAPI接口、事件和COM环境。
 * 参数：无。
 * 返回：无（析构函数）。
 */
WasapiOutput::~WasapiOutput() {
    if (client_ && started_) client_->Stop(); // 析构不抛异常；正常路径Pause会检查返回值。
    clock_.Reset(); render_.Reset(); client_.Reset(); device_.Reset(); enumerator_.Reset();
    if (ready_) CloseHandle(ready_);
    if (comInitialized_) CoUninitialize();
}

/**
 * 功能：打开默认播放设备，建立共享模式音频缓冲及事件。
 * 参数：无。
 * 返回：无返回值。
 */
void WasapiOutput::Open() {
    if (client_) throw std::logic_error("WASAPI output already open");
    CheckWindows(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        IID_PPV_ARGS(enumerator_.GetAddressOf())), "Create audio device enumerator");
    CheckWindows(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, device_.GetAddressOf()), "Find default playback device");
    CheckWindows(device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(client_.GetAddressOf())), "Activate WASAPI output");
    // 统一应用格式并允许系统转换，Initialize请求约100ms缓冲；失败明确报告，不换成假输出。
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = PlaybackChannels;
    format.nSamplesPerSec = PlaybackRate;
    format.wBitsPerSample = 32;
    format.nBlockAlign = format.nChannels * format.wBitsPerSample / 8;
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    CheckWindows(client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, &format, nullptr), "Initialize shared playback (100ms request)");
    // 注册音频引擎通知事件后，读取实际帧容量；RenderClient随后负责成对提供/提交写入缓冲。
    ready_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ready_) throw std::runtime_error("Create WASAPI event failed");
    CheckWindows(client_->SetEventHandle(ready_), "Set playback event");
    CheckWindows(client_->GetBufferSize(&capacity_), "Read playback buffer capacity");
    if (!capacity_ || capacity_ > PlaybackRate * 2) throw std::runtime_error("Unexpected playback device buffer capacity");
    CheckWindows(client_->GetService(IID_PPV_ARGS(render_.GetAddressOf())), "Get audio render client");
}

/**
 * 功能：读取设备中仍等待播放的音频帧数。
 * 参数：无。
 * 返回：设备尚未消费的音频帧数。
 */
UINT32 WasapiOutput::Padding() const {
    UINT32 padding = 0;
    CheckWindows(client_->GetCurrentPadding(&padding), "Read queued device frames");
    if (padding > capacity_) throw std::runtime_error("Invalid device padding");
    return padding;
}

/**
 * 功能：将双声道float样本按指定音量写入设备缓冲。
 * 参数：samples — 借用的48kHz双声道float样本缓冲。
 * 参数：frames — 本次提交的音频帧数，每帧包含两个声道。
 * 参数：volume — 音量增益，0为静音、1为原音量。
 * 返回：无返回值。
 */
void WasapiOutput::Write(const float* samples, UINT32 frames, float volume) {
    BYTE* bytes = nullptr;
    CheckWindows(render_->GetBuffer(frames, &bytes), "Acquire device buffer");
    auto target = reinterpret_cast<float*>(bytes);
    for (UINT32 i = 0; i < frames * PlaybackChannels; ++i) {
        const float sample = samples[i] * volume;
        // 非有限值不能送进混音引擎；增益最大1，仍钳住异常过载源的浮点样本。
        target[i] = !std::isfinite(sample) ? 0.0f : (sample < -1.0f ? -1.0f : sample > 1.0f ? 1.0f : sample);
    }
    CheckWindows(render_->ReleaseBuffer(frames, 0), "Submit playback samples");
}

/**
 * 功能：启动Windows音频设备消费缓冲数据。
 * 参数：无。
 * 返回：无返回值。
 */
void WasapiOutput::Start() {
    if (!started_) { CheckWindows(client_->Start(), "Start playback device"); started_ = true; }
}

/**
 * 功能：暂停设备消费，保留尚未播放的缓冲数据。
 * 参数：无。
 * 返回：无返回值。
 */
void WasapiOutput::Pause() {
    if (started_) { CheckWindows(client_->Stop(), "Pause playback device"); started_ = false; }
}

/**
 * 功能：短时等待设备缓冲事件，随后让调用者重新检查状态。
 * 参数：无。
 * 返回：无返回值。
 */
void WasapiOutput::Wait() {
    const DWORD result = WaitForSingleObject(ready_, 10);
    if (result != WAIT_OBJECT_0 && result != WAIT_TIMEOUT) throw std::runtime_error("Wait for WASAPI event failed");
}

/**
 * 功能：取得设备音频时钟，并记录本段起点。
 * 参数：无。
 * 返回：无返回值。
 */
void WasapiOutput::EnableClock() {
    if (!client_) throw std::logic_error("Open WASAPI output before enabling its clock");
    if (clock_) return;
    Microsoft::WRL::ComPtr<IAudioClock> clock;
    CheckWindows(client_->GetService(IID_PPV_ARGS(clock.GetAddressOf())), "Get playback hardware clock");
    UINT64 frequency = 0;
    CheckWindows(clock->GetFrequency(&frequency), "Read playback clock frequency");
    if (!frequency) throw std::runtime_error("WASAPI playback clock reported zero frequency");
    clock_ = std::move(clock);
    clockFrequency_ = frequency;
}

/**
 * 功能：读取相对本段起点的设备音频时钟秒数。
 * 参数：无。
 * 返回：本段设备时钟秒数。
 */
double WasapiOutput::ClockSeconds() {
    if (!clock_ || !clockFrequency_) throw std::logic_error("Enable WASAPI clock before reading it");
    UINT64 position = 0;
    HRESULT code = clock_->GetPosition(&position, nullptr);
    if (code == S_FALSE) code = clock_->GetPosition(&position, nullptr);
    CheckWindows(code, "Read playback hardware clock position");
    if (code != S_OK) throw std::runtime_error("WASAPI clock position remained imprecise after retry");
    return static_cast<double>(position) / static_cast<double>(clockFrequency_);
}

/**
 * 功能：在设备已停止时清空旧音频缓冲。
 * 参数：无。
 * 返回：无返回值。
 */
void WasapiOutput::ResetStopped() {
    if (!client_) throw std::logic_error("Open WASAPI output before resetting it");
    Pause();
    CheckWindows(client_->Reset(), "Reset stopped playback stream");
}
}
