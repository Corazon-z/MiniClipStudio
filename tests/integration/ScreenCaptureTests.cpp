// 用途：验证区域坐标和测试色块窗口的真实采集。
#define NOMINMAX
#include "ScreenCaptureTests.h"
#include "../../src/capture/camera/CameraCapture.h"
#include <exception>
#include <thread>
#include <cstdio>
namespace miniclip {
namespace {
/**
 * 功能：验证测试条件，不成立时抛出带说明的异常。
 * 参数：condition — 待验证的条件。
 * 参数：reason — 条件不成立时抛出的错误说明。
 * 返回：无返回值。
 */
void RequireScreen(bool condition, const char* reason) { if (!condition) throw std::runtime_error(reason); }

/**
 * 功能：绘制区域采集测试专用的四色窗口。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：message — Windows消息或待显示的说明。
 * 参数：wParam — Windows消息附带的整数或句柄参数。
 * 参数：lParam — Windows消息附带的位置、指针等参数，按消息类型解释。
 * 返回：Windows消息处理结果，未接管的消息交默认窗口过程。
 */
LRESULT CALLBACK Pattern(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{}; HDC dc = BeginPaint(window, &paint);
        const COLORREF colors[] = {RGB(230,30,20), RGB(20,220,40), RGB(30,40,230), RGB(220,220,220)};
        for (int i = 0; i < 4; ++i) {
            RECT rectangle{(i % 2) * 96, (i / 2) * 64, (i % 2 + 1) * 96, (i / 2 + 1) * 64};
            HBRUSH brush = CreateSolidBrush(colors[i]);
            if (brush) { FillRect(dc, &rectangle, brush); DeleteObject(brush); }
        }
        EndPaint(window, &paint); return 0;
    }
    if (message == WM_ERASEBKGND) return 1;
    return DefWindowProcW(window, message, wParam, lParam);
}
struct PatternWindow {
    DPI_AWARENESS_CONTEXT dpi = nullptr;
    HWND window = nullptr;
    /**
     * 功能：销毁测试自有色块窗口。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~PatternWindow() { if (window) DestroyWindow(window); if (dpi) SetThreadDpiAwarenessContext(dpi); }
};

/**
 * 功能：比较测试画面某像素与预期RGB颜色，允许少量转换误差。
 * 参数：picture — 待显示或检查的自有BGRA画面；指针形式为空时仅清背景。
 * 参数：x — 横坐标，像素。
 * 参数：y — 纵坐标，像素。
 * 参数：red — 预期红色分量，0—255。
 * 参数：green — 预期绿色分量，0—255。
 * 参数：blue — 预期蓝色分量，0—255。
 * 返回：像素颜色在允许误差内时为true。
 */
bool ColorAt(const PreviewPicture& picture, int x, int y, int red, int green, int blue) {
    const size_t index = (size_t(y) * picture.width + x) * 4;
    return std::abs(int(picture.bgra[index]) - blue) <= 15
        && std::abs(int(picture.bgra[index+1]) - green) <= 15
        && std::abs(int(picture.bgra[index+2]) - red) <= 15;
}
}
/**
 * 功能：检查反向拖动、负坐标、裁边及尺寸限制。
 * 参数：无。
 * 返回：无返回值。
 */
void TestScreenRegion() {
    const RECT desktop{-1920,-200,1920,1080};
    auto a = NormalizeScreenRegion(POINT{201,199}, POINT{-101,-103}, desktop);
    RequireScreen(a && a->left == -101 && a->top == -103 && a->width == 302 && a->height == 302, "Reverse drag/negative coordinates failed");
    auto b = NormalizeScreenRegion(POINT{-2000,-300}, POINT{-1819,-99}, desktop);
    RequireScreen(b && b->left == -1920 && b->top == -200 && b->width == 100 && b->height == 100, "Desktop clipping/even rounding failed");
    RequireScreen(!NormalizeScreenRegion(POINT{0,0},POINT{8,8},desktop), "Tiny region accepted");
    RequireScreen(!NormalizeScreenRegion(POINT{2000,0},POINT{2200,200},desktop), "Outside region accepted");
    RequireScreen(!NormalizeScreenRegion(POINT{0,0},POINT{5000,5000},RECT{0,0,6000,6000}), "Oversized region accepted");
    std::puts("PASS: screen reverse drag, negative coordinates, clipping, even dimensions and limits");
}

namespace {
/** 采集测试色块。参数：MP4 路径、是否发布本机直播。返回：无，失败抛异常。 */
void RunScreenFixture(const std::wstring& output, bool stream) {
    PatternWindow fixture;
    fixture.dpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RequireScreen(fixture.dpi != nullptr, "Set fixture physical DPI failed");
    const RECT desktop = PhysicalDesktopBounds();
    RequireScreen(desktop.right - desktop.left >= 256 && desktop.bottom - desktop.top >= 192, "Desktop too small for fixture");
    WNDCLASSW type{}; type.lpfnWndProc = Pattern; type.hInstance = GetModuleHandleW(nullptr); type.lpszClassName = L"MiniClipScreenFixture";
    RequireScreen(RegisterClassW(&type) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "Register fixture failed");
    const int x = desktop.left + 32, y = desktop.top + 32;
    fixture.window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, type.lpszClassName, L"MiniClipStudio screen test pattern", WS_POPUP,
        x, y, 192, 128, nullptr, nullptr, type.hInstance, nullptr);
    RequireScreen(fixture.window != nullptr, "Create screen fixture failed");
    ShowWindow(fixture.window, SW_SHOWNOACTIVATE); UpdateWindow(fixture.window); GdiFlush();
    CameraCaptureOptions options;
    options.screenRegion = ScreenRegion{x+16,y+16,128,96}; options.outputFile = output;
    options.outputFps = 10;
    options.streamToLocal = stream;
    options.durationSeconds = stream ? 15 : 2;
    std::atomic<bool> stop{false}, finished{false}, publishing{false};
    std::exception_ptr error;
    CameraCaptureResult result;
    int64_t checked = 0;
    std::thread worker(
    /**
     * 功能：运行采集任务，保存结果并接收预览/状态回调。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：无返回值。
     */
    [&] {
        try {
            result = RunCameraCapture(options, stop,
            /**
             * 功能：检查回调收到的数据，并记录测试观测。
             * 参数：picture — 本次交付的自有BGRA画面。
             * 返回：无返回值。
             */
            [&](PreviewPicture picture) {
                RequireScreen(picture.width == 128 && picture.height == 96, "Captured wrong region dimensions");
                int correct = 0;
                correct += ColorAt(picture,8,8,230,30,20);
                correct += ColorAt(picture,120,8,20,220,40);
                correct += ColorAt(picture,8,88,30,40,230);
                correct += ColorAt(picture,120,88,220,220,220);
                RequireScreen(correct >= 3, "Actual screen pixels/region offset did not match known pattern");
                ++checked;
            }, [&](const std::string& message) {
                if (stream && message.starts_with("正在本机直播")) publishing.store(true);
            });
        } catch (...) { error = std::current_exception(); }
        finished.store(true);
    });
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::seconds(25);
    auto stopAt = Clock::time_point::max();
    bool timedOut = false;
    while (!finished.load()) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        if (publishing.load() && stopAt == Clock::time_point::max()) stopAt = Clock::now() + std::chrono::seconds(9);
        if (Clock::now() >= stopAt) stop.store(true);
        if (Clock::now() >= deadline) { timedOut = true; stop.store(true); }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    worker.join(); // 即使超时也确认线程实际退出，资源仍活到这里。
    if (error) std::rethrow_exception(error);
    if (stream) {
        RequireScreen(!timedOut && result.stopped && result.stream.has_value() && !result.saved,
            "Screen live session did not stop cleanly");
        const auto& stats = *result.stream;
        RequireScreen(stats.width == 128 && stats.height == 96 && stats.frames >= 30
            && stats.frames == stats.packets && stats.bytes > 0, "Invalid WHIP screen stream metrics");
        std::printf("SCREEN_LIVE frames=%lld packets=%lld bytes=%lld connect_ms=%.3f convert_ms=%.3f encode_ms=%.3f send_ms=%.3f\n",
            static_cast<long long>(stats.frames), static_cast<long long>(stats.packets), static_cast<long long>(stats.bytes),
            stats.connectMs, stats.convertMs, stats.encodeMs, stats.sendMs);
        return;
    }
    RequireScreen(!timedOut && result.saved && checked >= 10 && result.media.videoFrames >= 10 && result.media.audioSamples == 0,
        "Screen recording did not finish valid silent MP4");
    std::printf("PASS: actual gdigrab region pixels, %lld preview frames, %lld encoded frames\n",
        static_cast<long long>(checked),static_cast<long long>(result.media.videoFrames));
}
}

void TestScreenCapture(const std::wstring& output) { RunScreenFixture(output, false); }
void TestScreenStream() { RunScreenFixture({}, true); }
}
