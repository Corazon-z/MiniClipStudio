// 用途：验证WASAPI设备时钟、暂停和缓冲重置。
#include "PreviewClockTests.h"
#include "../../src/platform/windows/output/WasapiOutput.h"
#include "../../src/media/audio/AudioDecode.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

/**
 * 功能：验证测试条件，不成立时抛出带说明的异常。
 * 参数：value — 待验证的测试条件。
 * 参数：message — 检查失败时使用的错误说明。
 * 返回：无返回值。
 */
void RequireClock(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

/**
 * 功能：向设备写入当前能够接收的静音帧。
 * 参数：output — 已打开的音频设备输出对象。
 * 参数：silence — 自有的双声道float静音样本。
 * 返回：无返回值。
 */
void SupplySilence(miniclip::WasapiOutput& output, const std::vector<float>& silence) {
    const UINT32 available = output.Capacity() - output.Padding();
    if (available) output.Write(silence.data(), available, 0);
}
}

/**
 * 功能：检查真实音频设备时钟及暂停、重置行为。
 * 参数：无。
 * 返回：无返回值。
 */
void TestPreviewClock() {
    using namespace miniclip;
    WasapiOutput output;
    output.Open();
    output.EnableClock();
    output.EnableClock(); // 按需启用可重复调用，不重复获取接口或更改已有时钟。
    RequireClock(output.ClockSeconds() == 0, "New WASAPI clock is not at zero");
    std::vector<float> silence(static_cast<size_t>(output.Capacity()) * PlaybackChannels, 0.0f);
    SupplySilence(output, silence);
    output.Start();
    const auto started = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - started < std::chrono::milliseconds(300)) {
        SupplySilence(output, silence);
        output.Wait();
    }
    const double advanced = output.ClockSeconds();
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    RequireClock(advanced >= 0.12 && advanced <= wall + 0.08, "WASAPI position/frequency does not advance in seconds");
    output.Pause();
    const double paused = output.ClockSeconds();
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    RequireClock(std::abs(output.ClockSeconds() - paused) < 0.002, "Paused WASAPI clock did not freeze");
    output.Start();
    const auto resumed = std::chrono::steady_clock::now();
    while (output.ClockSeconds() < paused + 0.06) {
        if (std::chrono::steady_clock::now() - resumed > std::chrono::seconds(3))
            throw std::runtime_error("Resumed WASAPI clock did not advance");
        SupplySilence(output, silence);
        output.Wait();
    }
    output.Pause();
    SupplySilence(output, silence);
    RequireClock(output.Padding() > 0, "Clock reset test has no pending audio to clear");
    output.ResetStopped();
    RequireClock(output.Padding() == 0, "WASAPI Reset did not clear pending audio");
    RequireClock(output.ClockSeconds() == 0, "WASAPI Reset did not clear stream position");
    SupplySilence(output, silence);
    output.Start();
    const auto restarted = std::chrono::steady_clock::now();
    while (output.ClockSeconds() < 0.06) {
        if (std::chrono::steady_clock::now() - restarted > std::chrono::seconds(3))
            throw std::runtime_error("Reset WASAPI stream did not restart");
        SupplySilence(output, silence);
        output.Wait();
    }
    output.ResetStopped();
    RequireClock(output.Padding() == 0 && output.ClockSeconds() == 0, "Second WASAPI reset retained old content");
    std::printf("PASS preview WASAPI clock: advanced=%.6f wall=%.6f paused=%.6f; reset cleared padding/clock; restart passed\n",
        advanced, wall, paused);
}
