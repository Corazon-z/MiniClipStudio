// 用途：显示拖选覆盖层，返回校验后的屏幕物理像素区域。
#include "ScreenRegionSelector.h"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#pragma comment(lib, "Gdi32.lib")
namespace miniclip {
namespace {
struct PhysicalDpi {
    DPI_AWARENESS_CONTEXT previous = nullptr;
    /**
     * 功能：临时切换为物理像素坐标使用的DPI感知环境。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    PhysicalDpi() {
        previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (!previous) throw std::runtime_error("Set screen selector DPI context failed");
    }
    /**
     * 功能：恢复选择线程原来的DPI感知环境。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~PhysicalDpi() { SetThreadDpiAwarenessContext(previous); }
};
struct Selection {
    RECT desktop{};
    POINT start{}, end{};
    bool dragging = false, finished = false;
    std::optional<ScreenRegion> result;
};

/**
 * 功能：读取鼠标物理坐标，更新选区终点。
 * 参数：selection — 输出参数：当前拖选状态及鼠标终点。
 * 返回：无返回值。
 */
void ReadEnd(Selection& selection) {
    if (!GetCursorPos(&selection.end)) throw std::runtime_error("Read screen selection cursor failed");
}
/**
 * 功能：处理区域选择覆盖层的拖动、绘图和取消消息。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：message — Windows消息或待显示的说明。
 * 参数：wParam — Windows消息附带的整数或句柄参数。
 * 参数：lParam — Windows消息附带的位置、指针等参数，按消息类型解释。
 * 返回：Windows消息处理结果，未接管的消息交默认窗口过程。
 */
LRESULT CALLBACK RegionProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* data = reinterpret_cast<Selection*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        data = static_cast<Selection*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data));
    }
    if (!data) return DefWindowProcW(window, message, wParam, lParam);
    try {
        switch (message) {
        case WM_LBUTTONDOWN:
            ReadEnd(*data); data->start = data->end; data->dragging = true;
            SetCapture(window); InvalidateRect(window, nullptr, FALSE); return 0;
        case WM_MOUSEMOVE:
            if (data->dragging) { ReadEnd(*data); InvalidateRect(window, nullptr, FALSE); }
            return 0;
        case WM_LBUTTONUP:
            if (data->dragging) {
                ReadEnd(*data); data->dragging = false; ReleaseCapture();
                data->result = NormalizeScreenRegion(data->start, data->end, data->desktop);
                if (data->result) data->finished = true;
                else InvalidateRect(window, nullptr, FALSE); // 无效范围允许重新拖选。
            }
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) { data->finished = true; data->result.reset(); }
            return 0;
        case WM_RBUTTONDOWN: case WM_CLOSE:
            data->finished = true; data->result.reset(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT paint{}; HDC dc = BeginPaint(window, &paint);
            RECT client{}; GetClientRect(window, &client);
            FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
            std::wstring text = L"拖动左键选择录屏区域（16—4096像素，宽高自动收为偶数）；Esc或右键取消";
            TextOutW(dc, 24, 24, text.c_str(), static_cast<int>(text.size()));
            if (data->dragging) {
                RECT box{std::min(data->start.x, data->end.x) - data->desktop.left,
                    std::min(data->start.y, data->end.y) - data->desktop.top,
                    std::max(data->start.x, data->end.x) - data->desktop.left,
                    std::max(data->start.y, data->end.y) - data->desktop.top};
                FrameRect(dc, &box, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            }
            EndPaint(window, &paint); return 0;
        }
        }
    } catch (...) { data->finished = true; data->result.reset(); }
    return DefWindowProcW(window, message, wParam, lParam);
}
}
/**
 * 功能：整理拖选方向、裁到桌面范围，再校验并收成偶数尺寸。
 * 参数：start — 拖动起点，屏幕物理像素坐标。
 * 参数：end — 拖动终点，屏幕物理像素坐标。
 * 参数：desktop — 虚拟桌面的物理像素边界。
 * 返回：有效区域；太小、太大或不相交时为nullopt。
 */
std::optional<ScreenRegion> NormalizeScreenRegion(POINT start, POINT end, const RECT& desktop) {
    const int64_t left = std::max(std::min(start.x, end.x), desktop.left);
    const int64_t top = std::max(std::min(start.y, end.y), desktop.top);
    const int64_t right = std::min(std::max(start.x, end.x), desktop.right);
    const int64_t bottom = std::min(std::max(start.y, end.y), desktop.bottom);
    if (right <= left || bottom <= top) return {};
    const int64_t width = (right - left) & ~int64_t{1}, height = (bottom - top) & ~int64_t{1};
    if (width < 16 || height < 16 || width > 4096 || height > 4096 || width * height > 16000000) return {};
    return ScreenRegion{static_cast<int>(left), static_cast<int>(top), static_cast<int>(width), static_cast<int>(height)};
}
/**
 * 功能：在物理像素坐标下读取整个虚拟桌面范围。
 * 参数：无。
 * 返回：虚拟桌面矩形，单位物理像素，左上角可能为负。
 */
RECT PhysicalDesktopBounds() {
    PhysicalDpi dpi;
    const int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    return RECT{x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
}

/**
 * 功能：显示覆盖层，让用户拖选录屏区域。
 * 参数：owner — 所属窗口句柄；空句柄表示独立窗口。
 * 返回：拖选区域；Esc、右键或退出时为空。
 */
std::optional<ScreenRegion> SelectScreenRegion(HWND owner) {
    PhysicalDpi dpi;
    Selection data; data.desktop = PhysicalDesktopBounds();
    WNDCLASSW type{}; type.lpfnWndProc = RegionProcedure; type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"MiniClipStudioRegionSelector"; type.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) throw std::runtime_error("Register screen selector failed");
    HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, type.lpszClassName, L"选择录屏区域",
        WS_POPUP, data.desktop.left, data.desktop.top, data.desktop.right - data.desktop.left,
        data.desktop.bottom - data.desktop.top, owner, nullptr, type.hInstance, &data);
    if (!window) throw std::runtime_error("Create screen selector failed");
    const bool enabled = owner && IsWindowEnabled(owner);
    if (!SetLayeredWindowAttributes(window, 0, 96, LWA_ALPHA)) { DestroyWindow(window); throw std::runtime_error("Set screen selector transparency failed"); }
    if (enabled) EnableWindow(owner, FALSE);
    ShowWindow(window, SW_SHOW); SetForegroundWindow(window); SetFocus(window);
    MSG message{}; int code = 1;
    while (!data.finished && (code = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message); DispatchMessageW(&message);
    }
    if (GetCapture() == window) ReleaseCapture();
    DestroyWindow(window);
    if (enabled && IsWindow(owner)) { EnableWindow(owner, TRUE); SetForegroundWindow(owner); }
    if (code == 0) { PostQuitMessage(static_cast<int>(message.wParam)); return {}; }
    if (code < 0) throw std::runtime_error("Screen selector message loop failed");
    return data.result;
}
}
