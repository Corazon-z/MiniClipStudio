// 用途：解析摄像头与区域录屏命令，处理停止和结果输出。
#define NOMINMAX
#include "CameraCommands.h"
#include <Windows.h>
#include <cmath>
#include "../../src/capture/camera/CameraCapture.h"
#include "../../src/capture/DeviceCatalog.h"
#include "../../src/media/ffmpeg/FfmpegSupport.h"
#include <cstdio>
#include <cwchar>
#include <limits>
extern "C" {
#include <libavutil/log.h>
}
namespace miniclip {
namespace {
std::atomic<bool> interrupted{false};

/**
 * 功能：接收Ctrl+C或Ctrl+Break，只设置停止请求。
 * 参数：event — Windows控制台事件类型。
 * 返回：TRUE表示已接管该事件，FALSE表示交给其他处理器。
 */
BOOL WINAPI OnConsole(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    interrupted.store(true); return TRUE;
}
struct ConsoleControl {
    /**
     * 功能：登记命令行录制的控制台停止处理器。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    ConsoleControl() { interrupted.store(false); if (!SetConsoleCtrlHandler(OnConsole, TRUE)) throw std::runtime_error("Install camera stop handler failed"); }
    /**
     * 功能：撤销命令行录制的控制台处理器。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~ConsoleControl() { if (!SetConsoleCtrlHandler(OnConsole, FALSE)) std::fputs("Remove camera stop handler failed\n", stderr); }
};

/**
 * 功能：把参数解析为有限、非负且不超过86400的数值。
 * 参数：value — 待完整解析的命令行文字。
 * 返回：解析出的double数值；非法参数抛异常。
 */
double Number(const wchar_t* value) {
    size_t used = 0; const double result = std::stod(value, &used);
    if (used != wcslen(value) || !std::isfinite(result) || result < 0 || result > 86400) throw std::runtime_error("Invalid camera numeric argument");
    return result;
}
/**
 * 功能：将参数完整解析为合法整数。
 * 参数：value — 待完整解析的命令行文字。
 * 返回：解析出的整数；不完整、超范围或非整数参数会抛异常。
 */
int Integer(const wchar_t* value) {
    const double result = Number(value);
    if (std::floor(result) != result) throw std::runtime_error("Camera argument must be an integer");
    return static_cast<int>(result);
}

/**
 * 功能：将录屏坐标解析为int，允许负坐标。
 * 参数：value — 待完整解析的命令行文字。
 * 返回：有符号int坐标；超出int范围或含多余字符时抛异常。
 */
int Coordinate(const wchar_t* value) {
    size_t used = 0; const auto number = std::stoll(value, &used);
    if (used != wcslen(value) || number < (std::numeric_limits<int>::min)() || number > (std::numeric_limits<int>::max)())
        throw std::runtime_error("Invalid screen coordinate");
    return static_cast<int>(number);
}
template<class T>
/**
 * 功能：按下标取得列表元素，并检查越界。
 * 参数：list — 供读取的列表；返回的引用不能比列表活得更久。
 * 参数：index — 元素下标，从0开始。
 * 返回：列表元素的借用引用；下标越界时抛异常。
 */
const T& At(const std::vector<T>& list, int index) {
    if (static_cast<size_t>(index) >= list.size()) throw std::runtime_error("Camera/device/mode index out of range");
    return list[index];
}
}

/**
 * 功能：解析摄像头或录屏参数，完成采集并打印结果。
 * 参数：argc — 启动参数个数，包含程序名。
 * 参数：argv — 启动参数数组，Windows宽字符串。
 * 返回：0表示成片已保存，3表示未发布或选择取消，2表示用法不正确；运行错误向外抛异常。
 */
int RunCameraCommand(int argc, wchar_t** argv) {
    // 诊断只改变当前互斥CLI任务的日志级别，退出时恢复，避免影响后续工具调用。
    struct RestoreLog { int level = av_log_get_level();
    /**
     * 功能：恢复本次命令前的FFmpeg日志级别。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~RestoreLog() { av_log_set_level(level); } } restore;
    const std::wstring command = argv[1];
    if (command == L"--cameras" && argc == 2) {
        const auto devices = ListCameraDevices();
        for (size_t i = 0; i < devices.size(); ++i) std::printf("%zu: %s\n", i, devices[i].description.c_str());
        std::printf("CAMERA_COUNT=%zu\n", devices.size()); return 0;
    }
    if (command == L"--camera-modes" && argc == 3) {
        const auto devices = ListCameraDevices();
        const auto modes = ListCameraModes(At(devices, Integer(argv[2])).name);
        for (size_t i = 0; i < modes.size(); ++i) std::printf("%zu: %s\n", i, modes[i].description.c_str());
        std::printf("MODE_COUNT=%zu\n", modes.size()); return 0;
    }
    // 将FFmpeg自己的驱动能力日志作为交叉诊断；list_options按约定列完即AVERROR_EXIT，不是录制失败。
    if (command == L"--camera-options" && argc == 3) {
        const auto camera = At(ListCameraDevices(), Integer(argv[2]));
        avdevice_register_all(); // 原生设备枚举不注册FFmpeg后端，这个独立CLI分支须自己准备。
        const AVInputFormat* backend = av_find_input_format("dshow");
        if (!backend) throw std::runtime_error("DirectShow input unavailable");
        InputResources input;
        Check(av_dict_set(&input.options, "list_options", "true", 0), "List FFmpeg camera options");
        const int result = avformat_open_input(&input.format, ("video=" + camera.name).c_str(), backend, &input.options);
        if (result != AVERROR_EXIT) { Check(result, "Query FFmpeg camera options"); throw std::runtime_error("Camera options query did not exit as expected"); }
        return 0;
    }
    CameraCaptureOptions options;
    int firstOption = 0;
    const bool simulated = command == L"--camera-simulate";
    if (command == L"--screen-record" && argc >= 4 && std::wstring(argv[2]) == L"--select") {
        const auto region = SelectScreenRegion(nullptr);
        if (!region) return 3;
        options.screenRegion = region; options.outputFile = argv[3]; options.outputFps = 15; firstOption = 4;
    } else if (command == L"--screen-record" && argc >= 7) {
        options.screenRegion = ScreenRegion{Coordinate(argv[2]), Coordinate(argv[3]), Integer(argv[4]), Integer(argv[5])};
        options.outputFile = argv[6]; options.outputFps = 15; firstOption = 7;
    } else if (simulated && argc >= 4) { options.testInput = argv[2]; options.outputFile = argv[3]; firstOption = 4; }
    else if (command == L"--camera-record" && argc >= 5) {
        const auto cameras = ListCameraDevices();
        options.camera = At(cameras, Integer(argv[2])).name;
        options.mode = At(ListCameraModes(options.camera), Integer(argv[3]));
        options.outputFile = argv[4]; firstOption = 5;
    } else {
        std::puts("Usage: --cameras | --camera-modes CAMERA_INDEX | --camera-options CAMERA_INDEX\n"
            "  --camera-record CAMERA_INDEX MODE_INDEX NEW.mp4 [--mic INDEX] [--seconds S] [--fps N] [--countdown N] [--verbose]\n"
            "  --camera-simulate INPUT NEW.mp4 [--seconds S] [--fps N] [--stop-after-frames N] (test input only)");
        std::puts("  --screen-record --select NEW.mp4 [--seconds S] [--fps N] [--countdown N]\n"
            "  --screen-record X Y WIDTH HEIGHT NEW.mp4 [--seconds S] [--fps N] (video only)");
        return 2;
    }
    int stopAfterFrames = 0;
    for (int i = firstOption; i < argc; ++i) {
        const std::wstring flag = argv[i];
        if (flag == L"--verbose") { av_log_set_level(AV_LOG_DEBUG); continue; }
        if (++i >= argc) throw std::runtime_error("Camera option missing value");
        if (flag == L"--seconds") options.durationSeconds = Number(argv[i]);
        else if (flag == L"--fps") options.outputFps = Integer(argv[i]);
        else if (flag == L"--countdown") options.countdownSeconds = Integer(argv[i]);
        else if (flag == L"--mic" && !simulated) options.microphone = At(ListAudioDevices(), Integer(argv[i])).name;
        else if (flag == L"--stop-after-frames" && simulated) stopAfterFrames = Integer(argv[i]);
        else throw std::runtime_error("Unknown camera option");
    }
    ConsoleControl console;
    int64_t seen = 0;
    const auto result = RunCameraCapture(options, interrupted,
    /**
     * 功能：故意抛出测试异常，验证调用方的资源回收。
     * 参数：picture — 本次交付的自有BGRA画面。
     * 返回：无返回值。
     */
    [&](PreviewPicture picture) {
        ++seen;
        if (picture.bgra.size() != size_t(picture.width) * picture.height * 4) throw std::runtime_error("Bad camera preview buffer");
        if (stopAfterFrames && seen >= stopAfterFrames) interrupted.store(true);
    },
    /**
     * 功能：打印当前任务的进度或状态。
     * 参数：message — 要显示或转发的UTF-8状态文字。
     * 返回：无返回值。
     */
    [](const std::string& message) { std::fprintf(stderr, "%s\n", message.c_str()); });
    std::printf("CAMERA_RESULT {\"source\":\"%s\",\"simulated\":%s,\"saved\":%s,\"stopped\":%s,\"preview_frames\":%lld,\"video_frames\":%lld,\"audio_samples\":%lld,\"origin_us\":%lld}\n",
        options.screenRegion ? "screen-region" : simulated ? "test-file" : "camera", simulated ? "true" : "false", result.saved ? "true" : "false", result.stopped ? "true" : "false",
        static_cast<long long>(result.previewFrames), static_cast<long long>(result.media.videoFrames),
        static_cast<long long>(result.media.audioSamples), static_cast<long long>(result.originUs));
    return result.saved ? 0 : 3;
}
}
