// 用途：解析MP4导出命令，显示进度并处理取消。
#include "TranscodeCommands.h"
#include "../../src/export/Transcode.h"
#include <Windows.h>
#include <cstdio>
#include <cwchar>
#include <limits>

namespace miniclip {
namespace {
std::atomic<bool> consoleCancel{false};

/**
 * 功能：接收控制台中断，通知导出任务取消。
 * 参数：event — Windows控制台事件类型。
 * 返回：TRUE表示已接管该事件，否则FALSE。
 */
BOOL WINAPI CancelHandler(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    consoleCancel.store(true);
    return TRUE; // 只发请求，不在系统回调中等待或释放媒体资源
}
class ConsoleCancellation {
public:

    /**
     * 功能：登记命令行转码的取消处理器。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    ConsoleCancellation() {
        consoleCancel.store(false);
        if (!SetConsoleCtrlHandler(CancelHandler, TRUE)) throw std::runtime_error("Register Ctrl+C handler failed");
    }

    /**
     * 功能：撤销转码取消处理器。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~ConsoleCancellation() {
        if (!SetConsoleCtrlHandler(CancelHandler, FALSE)) std::fprintf(stderr, "Remove console handler failed\n");
    }
};

/**
 * 功能：将参数完整解析为合法整数。
 * 参数：value — 待完整解析的命令行文字。
 * 返回：解析出的整数；不完整、超范围或非整数参数会抛异常。
 */
int Integer(const wchar_t* value) {
    size_t used = 0;
    long number = std::stol(value, &used);
    if (used != wcslen(value) || number < (std::numeric_limits<int>::min)() || number > (std::numeric_limits<int>::max)())
        throw std::runtime_error("Invalid integer export argument");
    return static_cast<int>(number);
}

/**
 * 功能：将参数解析为有限、非负的秒数。
 * 参数：value — 待完整解析的命令行文字。
 * 返回：解析出的秒数；非法数值抛异常。
 */
double Seconds(const wchar_t* value) {
    size_t used = 0;
    double number = std::stod(value, &used);
    if (used != wcslen(value)) throw std::runtime_error("Invalid seconds export argument");
    return number; // finite/范围由媒体接口统一验证
}
}

/**
 * 功能：解析转码选项，执行MP4导出并打印指标。
 * 参数：argc — 启动参数个数，包含程序名。
 * 参数：argv — 启动参数数组，Windows宽字符串。
 * 返回：0表示导出完成，3表示取消，2表示用法不正确；失败向外抛异常。
 */
int RunTranscodeCommand(int argc, wchar_t** argv) {
    if (argc < 4) {
        std::puts("Usage: --export INPUT OUTPUT.mp4 [--size W H] [--fps N] [--start S] [--duration S]\n"
            "       [--no-audio] [--sample-rate 44100|48000] [--channels 1|2] [--threads 1..32]");
        return 2;
    }
    TranscodeOptions options;
    options.inputFile = argv[2]; options.outputFile = argv[3];
    for (int i = 4; i < argc; ++i) {
        const std::wstring flag = argv[i];
        if (flag == L"--no-audio") options.includeAudio = false;
        else if (flag == L"--size" && i + 2 < argc) {
            options.width = Integer(argv[++i]); options.height = Integer(argv[++i]);
        } else if (i + 1 < argc) {
            const wchar_t* value = argv[++i];
            if (flag == L"--fps") options.framesPerSecond = Integer(value);
            else if (flag == L"--start") options.startSeconds = Seconds(value);
            else if (flag == L"--duration") options.durationSeconds = Seconds(value);
            else if (flag == L"--sample-rate") options.sampleRate = Integer(value);
            else if (flag == L"--channels") options.channels = Integer(value);
            else if (flag == L"--threads") options.processingThreads = Integer(value);
            else throw std::runtime_error("Unknown export option");
        } else throw std::runtime_error("Missing export option value");
    }
    ConsoleCancellation cancellation;
    try {
        // ExportMp4在导出过程中同步调用这个lambda，报告累计视频帧、音频样本和媒体时间。
        // 回调只写控制台，不创建额外线程，也不接管媒体资源。
        const auto metrics = ExportMp4(options, &consoleCancel,
        /**
         * 功能：打印当前任务的进度或状态。
         * 参数：progress — 本次转码进度快照。
         * 返回：无返回值。
         */
        [](const TranscodeProgress& progress) {
            std::fprintf(stderr, "Export progress / 导出进度: frames=%lld, audio_samples=%lld, video_seconds=%.3f\n",
                static_cast<long long>(progress.videoFrames), static_cast<long long>(progress.audioSamples), progress.mediaSeconds);
        });
        // ExportMp4只有在输出发布成功后才返回这些指标；接着按固定格式打印，方便测试脚本读取。
        // 阶段API墙钟不等同于CPU采样热点，也不能仅凭这份报告认定已经使用硬件加速。
        std::puts("MP4 saved / 导出成功（H.264 + 可选AAC）；未做旋转/HDR处理，输出为固定帧率。\nMETRICS_BEGIN");
        std::printf("{\"total_seconds\":%.6f,\"cpu_seconds\":%.6f,\"decode_seconds\":%.6f,\"filter_seconds\":%.6f,"
            "\"encode_seconds\":%.6f,\"mux_seconds\":%.6f,\"peak_working_set_bytes\":%llu,\"output_bytes\":%llu,"
            "\"video_frames\":%lld,\"decoded_video_frames\":%lld,\"audio_samples\":%lld,\"audio_tracks\":%d,"
            "\"width\":%d,\"height\":%d,\"fps\":%d,\"threads\":%d}\nMETRICS_END\n",
            metrics.totalSeconds, metrics.cpuSeconds, metrics.decodeSeconds, metrics.filterSeconds, metrics.encodeSeconds,
            metrics.muxSeconds, static_cast<unsigned long long>(metrics.peakWorkingSetBytes),
            static_cast<unsigned long long>(metrics.outputBytes), static_cast<long long>(metrics.videoFrames),
            static_cast<long long>(metrics.decodedVideoFrames), static_cast<long long>(metrics.audioSamples),
            metrics.audioTracks, metrics.width, metrics.height, options.framesPerSecond, options.processingThreads);
        return 0;
    } catch (const TranscodeCancelled& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 3; // 明确区分取消和成功/失败
    }
}
}
