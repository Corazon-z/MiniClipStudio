// 用途：拍摄与区域录屏界面，负责参数选择、预览绘图和安全退出。
#define NOMINMAX
#include "CameraWindow.h"
#include "ConsoleStopSignal.h"
#include "../../src/capture/session/CameraSession.h"
#include "../../src/platform/windows/output/VideoSurface.h"
#include <commdlg.h>
#include <shellapi.h>
#include <cstdio>
#pragma comment(lib, "Comdlg32.lib")
#pragma comment(lib, "Shell32.lib")
namespace miniclip {
namespace {
constexpr wchar_t ClassName[] = L"MiniClipStudioCamera";
constexpr int CameraBox = 3101, ModeBox = 3102, MicrophoneBox = 3103, Refresh = 3104;
constexpr int Preview = 3105, Record = 3106, Stop = 3107, Countdown = 3108, OutputFps = 3109, Status = 3110;
constexpr int SourceBox = 3111, RegionButton = 3112, StopHotkey = 1;
constexpr int Stream = 3113, Watch = 3114;
enum class CaptureAction { Preview, Record, Stream };
HWND current = nullptr; // 仅GUI线程访问。
struct WindowData {
    CameraSession session;
    HWND owner = nullptr;
    bool ownerEnabled = false, owned = false, closing = false;
    std::vector<CameraDevice> cameras;
    std::vector<AudioDevice> microphones;
    std::vector<CameraMode> modes;
    std::shared_ptr<const PreviewPicture> picture;
    BufferedVideoSurface surface;
    std::optional<ScreenRegion> region;
    bool stopHotkey = false, restoreAfterCapture = false;
    bool choosingOptions = false; // 系统对话框/拖选有嵌套消息循环，期间延后销毁WindowData。
    RECT viewport{};
};
// 对话框结束前保留窗口数据；Ctrl+C可先记关闭请求，返回后再由Poll真正销毁。
struct OptionDialogScope {
    WindowData& data;
    /**
     * 功能：标记正在选择参数，暂缓销毁窗口数据。
     * 参数：value — 需要保护的窗口数据，对话框结束前不能销毁。
     * 返回：无（构造函数）。
     */
    explicit OptionDialogScope(WindowData& value) : data(value) { data.choosingOptions = true; }
    /**
     * 功能：结束参数选择标记，允许后续轮询销毁窗口。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~OptionDialogScope() { data.choosingOptions = false; }
};

/**
 * 功能：把UTF-8文字转换为Windows宽字符串。
 * 参数：text — 待显示、转换或校验的文字；UTF-8与宽字符串按声明区分。
 * 返回：转换后的自有字符串；转换失败按本函数错误路径处理。
 */
std::wstring Wide(const std::string& text) {
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (!size) return text.empty() ? L"" : L"无效UTF-8状态";
    std::wstring value(size, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), value.data(), size)) return L"文字转换失败";
    return value;
}

/**
 * 功能：创建一个拍摄窗口控件，失败时抛异常。
 * 参数：parent — 父窗口句柄。
 * 参数：type — Windows控件类名，如BUTTON或EDIT。
 * 参数：caption — 控件显示文字。
 * 参数：style — 控件的Windows样式标志。
 * 参数：id — 控件编号。
 * 参数：x — 横坐标，像素。
 * 参数：y — 纵坐标，像素。
 * 参数：w — 宽度，像素。
 * 参数：h — 高度，像素。
 * 返回：新控件的窗口句柄；创建失败时抛异常。
 */
HWND Control(HWND parent, const wchar_t* type, const wchar_t* caption, DWORD style, int id, int x, int y, int w, int h) {
    HWND child = CreateWindowW(type, caption, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
        x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    if (!child) throw std::runtime_error("Create camera control failed");
    return child;
}

/**
 * 功能：向指定下拉框追加一项UTF-8文字。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：id — 控件编号。
 * 参数：text — 待显示、转换或校验的文字；UTF-8与宽字符串按声明区分。
 * 返回：无返回值。
 */
void Add(HWND window, int id, const std::string& text) {
    if (SendDlgItemMessageW(window, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Wide(text).c_str())) < 0)
        throw std::runtime_error("Fill camera selection failed");
}

/**
 * 功能：读取当前选择，并检查其是否位于自有列表范围内。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：id — 控件编号。
 * 参数：count — 自有列表中的有效元素数量。
 * 返回：有效选项下标；未选中或越界时抛异常。
 */
int Selected(HWND window, int id, size_t count) {
    LRESULT value = SendDlgItemMessageW(window, id, CB_GETCURSEL, 0, 0);
    if (value < 0 || static_cast<size_t>(value) >= count) throw std::runtime_error("请选择有效设备/模式");
    return static_cast<int>(value);
}

/**
 * 功能：在界面显示已选录屏区域，或提示先拖选区域。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：data — 窗口拥有的会话、控件和画面状态；只在GUI线程访问。
 * 返回：无返回值。
 */
void ShowRegion(HWND window, const WindowData& data) {
    SendDlgItemMessageW(window, ModeBox, CB_RESETCONTENT, 0, 0);
    const auto& region = data.region;
    const std::string text = region ? "区域: (" + std::to_string(region->left) + ", " + std::to_string(region->top)
        + ") " + std::to_string(region->width) + "x" + std::to_string(region->height) + "；Ctrl+Shift+F9停止"
        : "请先点击右侧按钮拖选区域，再选择预览、录制或直播";
    Add(window, ModeBox, text); SendDlgItemMessageW(window, ModeBox, CB_SETCURSEL, 0, 0);
}

/**
 * 功能：按录制来源及会话状态，更新拍摄窗口按钮。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：data — 窗口拥有的会话、控件和画面状态；只在GUI线程访问。
 * 返回：无返回值。
 */
void Buttons(HWND window, const WindowData& data) {
    const bool idle = !data.session.Active() && !data.closing;
    const bool screen = SendDlgItemMessageW(window, SourceBox, CB_GETCURSEL, 0, 0) == 1;
    for (int id : {SourceBox, Refresh, Countdown, OutputFps}) EnableWindow(GetDlgItem(window, id), idle);
    for (int id : {CameraBox, ModeBox, MicrophoneBox}) EnableWindow(GetDlgItem(window, id), idle && !screen);
    EnableWindow(GetDlgItem(window, RegionButton), idle && screen);
    const bool ready = idle && (screen ? data.region.has_value() : !data.cameras.empty() && !data.modes.empty());
    EnableWindow(GetDlgItem(window, Preview), ready); EnableWindow(GetDlgItem(window, Record), ready);
    EnableWindow(GetDlgItem(window, Stream), ready && screen);
    EnableWindow(GetDlgItem(window, Watch), screen && !data.closing);
    EnableWindow(GetDlgItem(window, Stop), data.session.Active() && data.session.Snapshot().task == CameraTask::Capture);
}

/**
 * 功能：清除旧模式，并异步查询所选摄像头的新模式。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：data — 窗口拥有的会话、控件和画面状态；只在GUI线程访问。
 * 返回：无返回值。
 */
void Modes(HWND window, WindowData& data) {
    data.modes.clear(); SendDlgItemMessageW(window, ModeBox, CB_RESETCONTENT, 0, 0);
    data.session.QueryModes(data.cameras.at(Selected(window, CameraBox, data.cameras.size())).name);
    Buttons(window, data);
}

/**
 * 功能：打开保存对话框，选择新的MP4输出路径。
 * 参数：window — 当前操作的窗口句柄。
 * 返回：选中的输出路径；用户取消时为空字符串。
 */
std::wstring Output(HWND window) {
    wchar_t path[32768]{};
    SYSTEMTIME time{}; GetLocalTime(&time);
    swprintf_s(path, L"Camera-%04u%02u%02u-%02u%02u%02u.mp4", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
    OPENFILENAMEW dialog{}; dialog.lStructSize = sizeof(dialog); dialog.hwndOwner = window;
    dialog.lpstrFile = path; dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    dialog.lpstrFilter = L"MP4 视频\0*.mp4\0\0"; dialog.lpstrDefExt = L"mp4";
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameW(&dialog)) {
        if (CommDlgExtendedError()) throw std::runtime_error("Camera save dialog failed");
        return {};
    }
    return path;
}

/**
 * 功能：读取界面选项，在后台开始预览、录制或直播。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：data — 窗口拥有的会话、控件和画面状态；只在GUI线程访问。
 * 参数：action — 本次采集任务。
 * 返回：无返回值。
 */
void StartCapture(HWND window, WindowData& data, CaptureAction action) {
    CameraCaptureOptions options;
    const bool screen = SendDlgItemMessageW(window, SourceBox, CB_GETCURSEL, 0, 0) == 1;
    const bool recording = action == CaptureAction::Record;
    options.streamToLocal = action == CaptureAction::Stream;
    if (options.streamToLocal && !screen) throw std::runtime_error("请先切换到手动区域录屏");
    if (screen) {
        if (!data.region) throw std::runtime_error("请先拖选录屏区域");
        options.screenRegion = data.region;
    } else {
        options.camera = data.cameras.at(Selected(window, CameraBox, data.cameras.size())).name;
        options.mode = data.modes.at(Selected(window, ModeBox, data.modes.size()));
    }
    const int microphone = screen ? 0 : Selected(window, MicrophoneBox, data.microphones.size() + 1);
    if (recording && !screen && microphone) options.microphone = data.microphones.at(microphone - 1).name;
    BOOL valid = FALSE;
    options.outputFps = GetDlgItemInt(window, OutputFps, &valid, FALSE);
    if (!valid || options.outputFps < 1 || options.outputFps > 120) throw std::runtime_error("输出帧率需为1—120整数");
    if (options.streamToLocal && options.outputFps > LocalStreamMaxFps)
        throw std::runtime_error("本机直播帧率需为 1—30");
    options.countdownSeconds = GetDlgItemInt(window, Countdown, &valid, FALSE);
    if (!valid || options.countdownSeconds > 10) throw std::runtime_error("倒计时需为0—10秒");
    if (recording) {
        OptionDialogScope dialog(data);
        options.outputFile = Output(window);
        if (options.outputFile.empty() || data.closing) return;
    }
    data.picture.reset(); InvalidateRect(window, &data.viewport, FALSE);
    if (screen && (recording || options.streamToLocal)) {
        if (!RegisterHotKey(window, StopHotkey, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F9))
            throw std::runtime_error("Ctrl+Shift+F9已被占用，无法建立录屏停止快捷键");
        data.stopHotkey = true;
    }
    try { data.session.Start(options); }
    catch (...) { if (data.stopHotkey) UnregisterHotKey(window, StopHotkey); data.stopHotkey = false; throw; }
    SetDlgItemTextW(window, Stop, options.streamToLocal ? L"停止直播" : L"停止并保存");
    Buttons(window, data);
    if (screen && recording) { data.restoreAfterCapture = true; ShowWindow(window, SW_MINIMIZE); }
}

/**
 * 功能：轮询后台任务，显示结果并回收已退出线程。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：data — 窗口拥有的会话、控件和画面状态；只在GUI线程访问。
 * 返回：无返回值。
 */
void Poll(HWND window, WindowData& data) {
    if (!data.owner && ConsoleStopSignal::TakeRequest()) {
        SendMessageW(window, WM_CLOSE, 0, 0);
        return; // 空闲时WM_CLOSE会立即销毁WindowData，不能继续使用data。
    }
    if (data.closing && !data.session.Active() && !data.choosingOptions) {
        DestroyWindow(window); return;
    }
    if (auto picture = data.session.TakePicture()) { data.picture = std::move(picture); InvalidateRect(window, &data.viewport, FALSE); }
    auto snapshot = data.session.Snapshot();
    SetDlgItemTextW(window, Status, Wide(snapshot.message).c_str());
    if (data.session.Active() && data.session.TryJoin()) {
        snapshot = data.session.Snapshot(); // 线程可能恰在前一次快照后结束，join后重新读取最终结果。
        if (data.stopHotkey) { UnregisterHotKey(window, StopHotkey); data.stopHotkey = false; }
        SetDlgItemTextW(window, Stop, L"停止并保存");
        if (data.restoreAfterCapture && !data.closing) { data.restoreAfterCapture = false; ShowWindow(window, SW_RESTORE); }
        if (data.closing) {
            if (!data.choosingOptions) DestroyWindow(window);
            return;
        }
        if (snapshot.state == CameraState::Completed && snapshot.task == CameraTask::Devices) {
            data.cameras = snapshot.cameras; data.microphones = snapshot.microphones;
            SendDlgItemMessageW(window, CameraBox, CB_RESETCONTENT, 0, 0);
            SendDlgItemMessageW(window, MicrophoneBox, CB_RESETCONTENT, 0, 0);
            Add(window, MicrophoneBox, "无声录制 / 不启用麦克风");
            for (const auto& device : data.cameras) Add(window, CameraBox, device.description);
            for (const auto& device : data.microphones) Add(window, MicrophoneBox, device.description);
            SendDlgItemMessageW(window, MicrophoneBox, CB_SETCURSEL, 0, 0);
            const bool screen = SendDlgItemMessageW(window, SourceBox, CB_GETCURSEL, 0, 0) == 1;
            if (!data.cameras.empty()) SendDlgItemMessageW(window, CameraBox, CB_SETCURSEL, 0, 0);
            if (screen) ShowRegion(window, data);
            else if (!data.cameras.empty()) Modes(window, data);
        } else if (snapshot.state == CameraState::Completed && snapshot.task == CameraTask::Modes) {
            data.modes = snapshot.modes;
            for (const auto& mode : data.modes) Add(window, ModeBox, mode.description);
            for (size_t i = 0; i < data.modes.size(); ++i) if (data.modes[i].supported) { SendDlgItemMessageW(window, ModeBox, CB_SETCURSEL, i, 0); break; }
        }
    }
    Buttons(window, data);
}

/**
 * 功能：分发拍摄窗口消息，处理控件、绘图和安全关闭。
 * 参数：window — 当前操作的窗口句柄。
 * 参数：message — Windows消息或待显示的说明。
 * 参数：wParam — Windows消息附带的整数或句柄参数。
 * 参数：lParam — Windows消息附带的位置、指针等参数，按消息类型解释。
 * 返回：Windows消息处理结果，未接管的消息交默认窗口过程。
 */
LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* data = reinterpret_cast<WindowData*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        data = static_cast<WindowData*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data));
    }
    try {
        if (!data) return DefWindowProcW(window, message, wParam, lParam);
        switch (message) {
        case WM_CREATE:
            Control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST, SourceBox, 12, 10, 190, 160);
            Add(window, SourceBox, "摄像头"); Add(window, SourceBox, "手动区域录屏（无声）");
            SendDlgItemMessageW(window, SourceBox, CB_SETCURSEL, 0, 0);
            Control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, CameraBox, 215, 10, 370, 240);
            Control(window, L"BUTTON", L"刷新设备", 0, Refresh, 600, 10, 130, 28);
            Control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, ModeBox, 12, 48, 570, 260);
            Control(window, L"BUTTON", L"拖选录屏区域…", 0, RegionButton, 600, 48, 130, 28);
            Control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, MicrophoneBox, 12, 86, 720, 240);
            Control(window, L"STATIC", L"倒计时(秒)", 0, 3120, 12, 126, 90, 24);
            Control(window, L"EDIT", L"0", WS_BORDER | ES_NUMBER, Countdown, 110, 122, 40, 28);
            Control(window, L"STATIC", L"输出fps", 0, 3121, 170, 126, 70, 24);
            Control(window, L"EDIT", L"30", WS_BORDER | ES_NUMBER, OutputFps, 245, 122, 50, 28);
            Control(window, L"BUTTON", L"只预览", 0, Preview, 315, 122, 110, 28);
            Control(window, L"BUTTON", L"录制MP4…", 0, Record, 440, 122, 130, 28);
            Control(window, L"BUTTON", L"停止并保存", 0, Stop, 585, 122, 145, 28);
            Control(window, L"BUTTON", L"本机直播（无声）", 0, Stream, 12, 158, 155, 28);
            Control(window, L"BUTTON", L"打开观看页", 0, Watch, 178, 158, 130, 28);
            Control(window, L"EDIT", L"正在查询设备…", WS_BORDER | ES_READONLY | ES_AUTOHSCROLL, Status, 12, 198, 720, 28);
            if (!SetTimer(window, 1, 50, nullptr)) throw std::runtime_error("Create camera timer failed");
            return 0;
        case WM_SIZE:
            GetClientRect(window, &data->viewport); data->viewport.top = 238;
            if (data->viewport.bottom < data->viewport.top) data->viewport.bottom = data->viewport.top;
            InvalidateRect(window, nullptr, FALSE); return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == SourceBox && HIWORD(wParam) == CBN_SELCHANGE && !data->session.Active()) {
                const bool screen = SendDlgItemMessageW(window, SourceBox, CB_GETCURSEL, 0, 0) == 1;
                if (screen) {
                    SendDlgItemMessageW(window, MicrophoneBox, CB_SETCURSEL, 0, 0);
                    SetDlgItemTextW(window, OutputFps, L"15");
                    ShowRegion(window, *data);
                } else if (!data->cameras.empty()) Modes(window, *data);
                Buttons(window, *data); return 0;
            }
            if (LOWORD(wParam) == CameraBox && HIWORD(wParam) == CBN_SELCHANGE && !data->session.Active()) Modes(window, *data);
            if (HIWORD(wParam) != BN_CLICKED) return 0;
            if (LOWORD(wParam) == Stop) data->session.Stop();
            if (LOWORD(wParam) == Watch && IsWindowEnabled(GetDlgItem(window, Watch))) {
                const auto opened = ShellExecuteW(window, L"open", LocalWatchPage, nullptr, nullptr, SW_SHOWNORMAL);
                if (reinterpret_cast<INT_PTR>(opened) <= 32) {
                    OptionDialogScope dialog(*data);
                    MessageBoxW(window, LocalWatchPage, L"请在浏览器中打开", MB_OK | MB_ICONINFORMATION);
                }
            }
            if (!data->session.Active() && !data->closing) {
                if (LOWORD(wParam) == Refresh) { data->modes.clear(); SendDlgItemMessageW(window, ModeBox, CB_RESETCONTENT, 0, 0); data->session.QueryDevices(); }
                if (LOWORD(wParam) == Preview) StartCapture(window, *data, CaptureAction::Preview);
                if (LOWORD(wParam) == Record) StartCapture(window, *data, CaptureAction::Record);
                if (LOWORD(wParam) == Stream && IsWindowEnabled(GetDlgItem(window, Stream))) {
                    try { StartCapture(window, *data, CaptureAction::Stream); }
                    catch (const std::exception& error) {
                        OptionDialogScope dialog(*data);
                        MessageBoxW(window, Wide(error.what()).c_str(), L"无法开始本机直播", MB_OK | MB_ICONWARNING);
                    }
                }
                if (LOWORD(wParam) == RegionButton) {
                    OptionDialogScope dialog(*data);
                    const auto selected = SelectScreenRegion(window);
                    if (selected && !data->closing) {
                        data->region = selected;
                        ShowRegion(window, *data);
                    }
                }
            }
            Buttons(window, *data); return 0;
        case WM_TIMER: Poll(window, *data); return 0;
        case WM_HOTKEY:
            if (wParam == StopHotkey && data->stopHotkey) data->session.Stop();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT paint{}; HDC dc = BeginPaint(window, &paint);
            RECT client{}; GetClientRect(window, &client);
            const bool drawn = ClearAroundPreview(dc, client, data->viewport, GetSysColorBrush(COLOR_BTNFACE))
                && data->surface.Draw(dc, data->viewport, data->picture.get()); EndPaint(window, &paint);
            if (!drawn) SetDlgItemTextW(window, Status, L"绘制失败/窗口区域为空"); return 0;
        }
        case WM_CLOSE:
            data->closing = true; data->session.Stop(); Buttons(window, *data);
            if (!data->session.Active() && !data->choosingOptions) DestroyWindow(window); return 0;
        case WM_ERASEBKGND: return 1; // 视频区由完整后台画布覆盖，避免默认浅色擦除插到两帧之间。
        case WM_DESTROY:
            if (data->stopHotkey) UnregisterHotKey(window, StopHotkey);
            KillTimer(window, 1); if (!data->owner) PostQuitMessage(0); return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(window, GWLP_USERDATA, 0); current = nullptr;
            if (data->owner && data->ownerEnabled && IsWindow(data->owner)) EnableWindow(data->owner, TRUE);
            if (data->owned) delete data;
            return DefWindowProcW(window, message, wParam, lParam);
        }
    } catch (const std::exception& error) {
        if (message == WM_CREATE) return -1;
        SetDlgItemTextW(window, Status, Wide(error.what()).c_str());
    }
    return DefWindowProcW(window, message, wParam, lParam);
}
}

/**
 * 功能：打开或激活拍摄与区域录屏窗口。
 * 参数：owner — 所属窗口句柄；空句柄表示独立窗口。
 * 返回：拍摄窗口句柄；创建失败时抛异常。
 */
HWND OpenCameraWindow(HWND owner) {
    if (IsCameraWindowOpen()) { SetForegroundWindow(current); return current; }
    WNDCLASSW type{}; type.lpfnWndProc = Procedure; type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = ClassName; type.hCursor = LoadCursorW(nullptr, IDC_ARROW); type.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) throw std::runtime_error("Register camera window failed");
    auto data = std::make_unique<WindowData>(); data->owner = owner; data->ownerEnabled = owner && IsWindowEnabled(owner);
    HWND window = CreateWindowW(ClassName, L"MiniClipStudio — 摄像头与区域录屏（Ctrl+Shift+F9停止录屏）", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 800, 730, owner, nullptr, type.hInstance, data.get());
    if (!window) throw std::runtime_error("Create camera window failed");
    data->owned = true; auto* borrowed = data.release(); current = window;
    if (owner) EnableWindow(owner, FALSE);
    try { borrowed->session.QueryDevices(); Buttons(window, *borrowed); }
    catch (...) { DestroyWindow(window); throw; }
    ShowWindow(window, SW_SHOW); return window;
}
/**
 * 功能：检查拍摄窗口是否仍存在。
 * 参数：无。
 * 返回：窗口仍存在时为true。
 */
bool IsCameraWindowOpen() { return current && IsWindow(current); }
/**
 * 功能：向拍摄窗口投递正常关闭请求。
 * 参数：无。
 * 返回：无返回值。
 */
void RequestCameraClose() {
    if (IsCameraWindowOpen() && !PostMessageW(current, WM_CLOSE, 0, 0)) throw std::runtime_error("Request camera close failed");
}
/**
 * 功能：处理拍摄窗口内的Tab等键盘导航消息。
 * 参数：message — 输入/输出参数：消息循环取得的Windows消息。
 * 返回：true表示消息已处理，false表示调用方继续分发。
 */
bool ProcessCameraMessage(MSG& message) { return IsCameraWindowOpen() && IsDialogMessageW(current, &message); }

/**
 * 功能：运行独立拍摄窗口的消息循环。
 * 参数：无。
 * 返回：窗口消息循环的退出码；消息读取失败时抛异常。
 */
int RunCameraWindow() {
    HWND window = OpenCameraWindow(nullptr);
    MSG message{}; int code;
    while ((code = GetMessageW(&message, nullptr, 0, 0)) > 0)
        if (!ProcessCameraMessage(message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    if (IsWindow(window)) DestroyWindow(window);
    if (code < 0) throw std::runtime_error("Camera message loop failed");
    return static_cast<int>(message.wParam);
}
}
