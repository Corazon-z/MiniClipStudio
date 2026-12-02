// 用途：解析音频播放命令，处理暂停、音量和停止。
#include "PlaybackCommands.h"
#include "../../src/playback/AudioPlayer.h"
#include <Windows.h>
#include <chrono>
#include <cstdio>
#include <cwchar>
#include <thread>

namespace miniclip {
namespace {
std::atomic<bool> interrupted{false};

/**
 * 功能：接收控制台中断，通知播放任务停止。
 * 参数：event — Windows控制台事件类型。
 * 返回：TRUE表示已接管该事件，否则FALSE。
 */
BOOL WINAPI PlaybackConsoleHandler(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    interrupted.store(true); return TRUE;
}
// 注册资源由本次CLI调用拥有；正常返回或异常展开都会移除回调。
struct ConsoleHandler {

    /**
     * 功能：登记命令行播放的控制台处理器。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    ConsoleHandler() {
        interrupted.store(false);
        if (!SetConsoleCtrlHandler(PlaybackConsoleHandler, TRUE)) throw std::runtime_error("Register playback Ctrl+C handler failed");
    }

    /**
     * 功能：撤销播放控制台处理器。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~ConsoleHandler() { SetConsoleCtrlHandler(PlaybackConsoleHandler, FALSE); }
};
}

/**
 * 功能：按命令行选项播放音频，处理暂停、停止及状态输出。
 * 参数：argc — 启动参数个数，包含程序名。
 * 参数：argv — 启动参数数组，Windows宽字符串。
 * 返回：0表示完成，3表示停止，2表示用法不正确；失败向外抛异常。
 */
int RunPlaybackCommand(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 5) {
        std::puts("Usage: --play INPUT [--volume 0..100]  (P: pause/resume, Q: stop, Ctrl+C: stop)"); return 2;
    }
    float volume = 1.0f;
    if (argc == 5) {
        wchar_t* end = nullptr;
        const long percent = wcstol(argv[4], &end, 10);
        if (std::wstring(argv[3]) != L"--volume" || end == argv[4] || *end || percent < 0 || percent > 100) return 2;
        volume = static_cast<float>(percent) / 100;
    }
    ConsoleHandler handler;
    AudioPlayer player;
    player.SetVolume(volume);
    player.Start(argv[2]);
    std::puts("音频播放：P 暂停/继续；Q 或 Ctrl+C 停止。Windows默认输出设备；不生成新文件。");
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    const bool console = GetConsoleMode(input, &mode) != FALSE;
    bool paused = false;
    auto lastReport = std::chrono::steady_clock::now();
    while (!player.TryJoin()) {
        if (interrupted.load()) player.Stop();
        // 先问控制台已有多少事件，再用ReadConsoleInputW取这些事件，不等待一个尚未按下的键。
        // P交给SetPaused，Q交给Stop；stdin被重定向时跳过键盘处理，播放仍能自然结束。
        if (console) {
            DWORD count = 0;
            if (!GetNumberOfConsoleInputEvents(input, &count)) throw std::runtime_error("Read console event count failed");
            while (count--) {
                INPUT_RECORD event{}; DWORD read = 0;
                if (!ReadConsoleInputW(input, &event, 1, &read)) throw std::runtime_error("Read playback key failed");
                if (event.EventType != KEY_EVENT || !event.Event.KeyEvent.bKeyDown) continue;
                const WORD key = event.Event.KeyEvent.wVirtualKeyCode;
                if (key == 'P') { paused = !paused; player.SetPaused(paused); }
                if (key == 'Q') player.Stop();
            }
        }
        const auto now = std::chrono::steady_clock::now();
        // 每秒从Snapshot复制状态显示一次；设备消费时间是估算，不能把已解码数量当成已播放数量。
        if (now - lastReport > std::chrono::seconds(1)) {
            const auto status = player.Snapshot();
            std::printf("%s; consumed~=%.3fs\n", PlaybackStateText(status.state), status.playedFrames / double(PlaybackRate));
            lastReport = now;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    // TryJoin已确认消费线程退出；此后报告终态，0/3/1分别表示自然完成/停止/失败。
    const auto result = player.Snapshot();
    std::printf("%s; decoded=%lld; submitted=%lld; consumed~=%lld; queue_high_water=%zu/%zu; device_buffer=%u; starvation_intervals=%llu\n%s\n",
        PlaybackStateText(result.state), static_cast<long long>(result.decodedFrames), static_cast<long long>(result.submittedFrames),
        static_cast<long long>(result.playedFrames), result.queueHighWater, AudioPlayer::QueueCapacity,
        result.deviceBufferFrames, static_cast<unsigned long long>(result.starvationCount), result.message.c_str());
    return result.state == PlaybackState::Completed ? 0 : result.state == PlaybackState::Stopped ? 3 : 1;
}
}
