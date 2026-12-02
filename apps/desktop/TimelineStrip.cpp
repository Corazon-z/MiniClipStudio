// 用 GDI 画尺、片段、播放头和拖放提示。只有鼠标松开时才请求编辑。
#define NOMINMAX
#include "TimelineStrip.h"
#include "../../src/timeline/TimelineGeometry.h"
#include <windowsx.h>
#include <algorithm>
#include <cstdlib>
#include <cwchar>
#include <new>
#pragma comment(lib, "Gdi32.lib")

namespace miniclip {
namespace {
constexpr auto StripClass = L"MiniClipStudioTimelineStrip";
constexpr int Inset = 8, RulerBottom = 25, ClipTop = 28, SnapPixels = 8;
constexpr int HandleWidth = 8, MinHandleSpan = 3 * HandleWidth;

struct TrimDraft {
    TimelineClip clip;
    int64_t edgeFrame;
    int64_t delta;
};

struct StripState {
    std::vector<int64_t> bounds{0};
    std::vector<TimelineClip> clips;
    std::vector<TimelineStripClipInfo> info;
    std::optional<std::size_t> selected, grabbed, dropSlot;
    std::optional<TimelineTrimEdge> trimEdge;
    std::optional<TrimDraft> trimDraft;
    int64_t first = 0, playhead = 0;
    int zoom = 1, pressX = 0;
    bool snap = true, pressed = false;
};

/// 功能：取子窗口的状态；参数：window — 时间轴句柄；返回：借用状态，销毁后为空。
StripState* State(HWND window) {
    return reinterpret_cast<StripState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
}

/// 功能：按倍率求可见格数；参数：state — 视图状态；返回：至少一格。
int64_t VisibleFrames(const StripState& state) {
    return std::max(int64_t{1}, (state.bounds.back() + state.zoom - 1) / state.zoom);
}

/// 功能：构建像素映射；参数：window、state — 控件与视图状态；返回：左端格、格数及有效绘制宽度。
TimelineViewport View(HWND window, const StripState& state) {
    RECT area{};
    GetClientRect(window, &area);
    return {state.first, VisibleFrames(state), std::max(1, static_cast<int>(area.right) - 2 * Inset)};
}

/// 功能：判断两侧是否有空间画把手；参数：视口、状态及片段下标；返回：能用已知的源范围进行拖边裁剪时为真。
bool HasTrimHandles(const TimelineViewport& view, const StripState& state, std::size_t index) {
    const auto sourceLength = state.info[index].sourceLength;
    const auto left = std::max(int64_t{0}, TimelinePixel(view, state.bounds[index]));
    const auto right = std::min(int64_t{view.width}, TimelinePixel(view, state.bounds[index + 1]));
    return sourceLength && *sourceLength >= state.clips[index].sourceOut && right - left >= MinHandleSpan;
}

/// 功能：设置可见左端并刷新原生滚动条；参数：window、state、first — 控件、视图状态及新左端；返回：无。
void ScrollTo(HWND window, StripState& state, int64_t first) {
    const auto visible = VisibleFrames(state);
    const auto total = state.bounds.back();
    state.first = std::clamp(first, int64_t{0}, std::max(int64_t{0}, total - visible));
    SCROLLINFO bar{sizeof(bar), SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL};
    bar.nMax = static_cast<int>(total);
    bar.nPage = static_cast<UINT>(visible + 1);
    bar.nPos = static_cast<int>(state.first);
    SetScrollInfo(window, SB_HORZ, &bar, TRUE);
    InvalidateRect(window, nullptr, FALSE);
}

/// 功能：将滚动条操作换成项目格偏移；参数：window、state、request — 控件、当前视图和请求；返回：无。
void ScrollBar(HWND window, StripState& state, UINT request) {
    const auto page = VisibleFrames(state);
    const auto line = std::max(int64_t{1}, page / 10);
    switch (request) {
    case SB_LINELEFT: ScrollTo(window, state, state.first - line); break;
    case SB_LINERIGHT: ScrollTo(window, state, state.first + line); break;
    case SB_PAGELEFT: ScrollTo(window, state, state.first - page); break;
    case SB_PAGERIGHT: ScrollTo(window, state, state.first + page); break;
    case SB_LEFT: ScrollTo(window, state, 0); break;
    case SB_RIGHT: ScrollTo(window, state, state.bounds.back()); break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO bar{sizeof(bar), SIF_TRACKPOS};
        if (GetScrollInfo(window, SB_HORZ, &bar)) ScrollTo(window, state, bar.nTrackPos);
        break;
    }
    }
}

/// 功能：填充局部色块；参数：dc、area、color — 借用设备上下文、矩形及颜色；返回：无。
void Fill(HDC dc, RECT area, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

/// 功能：根据缩放选择刻度间隔；参数：view — 项目格与宽度；返回：标签有足够间距的格数。
int64_t RulerStep(const TimelineViewport& view) {
    const auto wanted = (80 * view.frameCount + view.width - 1) / view.width;
    for (const int64_t interval : {1, 2, 3, 6, 15}) if (interval >= wanted) return interval;
    for (int64_t units = TimelineFps;; units *= 10)
        for (const int64_t multiple : {1, 2, 5}) if (units * multiple >= wanted) return units * multiple;
}

/// 功能：绘制一遍尺、片段与交互标记；参数：window、state、dc、area — 控件、状态、画布及范围；返回：无。
void DrawStrip(HWND window, const StripState& state, HDC dc, const RECT& area) {
    const auto view = View(window, state);
    const int right = Inset + view.width;
    const int bottom = std::max(ClipTop + 1, static_cast<int>(area.bottom) - 4);
    const auto total = state.bounds.back();
    Fill(dc, area, GetSysColor(COLOR_WINDOW));
    Fill(dc, {0, 0, area.right, RulerBottom}, GetSysColor(COLOR_BTNFACE));
    SetBkMode(dc, TRANSPARENT);
    const auto font = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
    if (!total) {
        RECT hint{Inset, ClipTop, right, bottom};
        DrawTextW(dc, L"加入片段后，拖中央调序，拖两端裁剪。", -1, &hint, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    } else {
        const auto step = RulerStep(view);
        const auto end = std::min(total, view.firstFrame + view.frameCount);
        for (auto mark = (view.firstFrame + step - 1) / step * step; mark <= end; mark += step) {
            const auto x = Inset + static_cast<int>(TimelinePixel(view, mark));
            Fill(dc, {x, RulerBottom - 6, x + 1, RulerBottom}, GetSysColor(COLOR_WINDOWTEXT));
            wchar_t label[32]{};
            swprintf_s(label, L"%.2f 秒", mark / double(TimelineFps));
            RECT text{x + 3, 1, right, RulerBottom - 6};
            if (text.left < right) DrawTextW(dc, label, -1, &text, DT_SINGLELINE | DT_NOPREFIX);
        }
        for (std::size_t index = 0; index < state.info.size(); ++index) {
            const auto a = state.bounds[index], b = state.bounds[index + 1];
            if (b <= view.firstFrame || a >= end) continue;
            const int left = Inset + static_cast<int>(TimelinePixel(view, std::max(a, view.firstFrame)));
            const int limit = Inset + static_cast<int>(TimelinePixel(view, std::min(b, end)));
            if (limit <= left) continue;
            const bool selected = state.selected == index;
            const auto background = selected ? GetSysColor(COLOR_HIGHLIGHT) : GetSysColor(COLOR_3DFACE);
            Fill(dc, {left, ClipTop, limit, bottom}, background);
            Fill(dc, {limit - 1, ClipTop, limit, bottom}, GetSysColor(COLOR_3DSHADOW));
            const auto foreground = GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT);
            RECT text{left + 4, ClipTop, limit - 3, bottom};
            if (HasTrimHandles(view, state, index)) {
                if (a >= view.firstFrame) {
                    Fill(dc, {left + 3, ClipTop + 3, left + 5, bottom - 3}, foreground);
                    text.left = left + HandleWidth;
                }
                if (b <= end) {
                    Fill(dc, {limit - 5, ClipTop + 3, limit - 3, bottom - 3}, foreground);
                    text.right = limit - HandleWidth;
                }
            }
            SetTextColor(dc, foreground);
            if (text.left < text.right)
                DrawTextW(dc, state.info[index].label.c_str(), -1, &text, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        if (state.playhead >= view.firstFrame && state.playhead <= end) {
            const auto x = Inset + static_cast<int>(TimelinePixel(view, state.playhead));
            Fill(dc, {x, 0, x + 2, bottom}, RGB(185, 34, 56));
        }
        if (state.trimDraft || state.dropSlot) {
            const auto position = state.trimDraft ? state.trimDraft->edgeFrame : state.bounds[*state.dropSlot];
            if (position >= view.firstFrame && position <= end) {
                const auto x = Inset + static_cast<int>(TimelinePixel(view, position));
                Fill(dc, {x - 2, ClipTop - 3, x + 2, bottom}, RGB(205, 102, 0));
            }
        }
        if (state.trimDraft) {
            const auto& clip = state.trimDraft->clip;
            wchar_t label[96]{};
            swprintf_s(label, L"裁剪  源 %.3f – %.3f 秒", clip.sourceIn / double(TimelineFps),
                       clip.sourceOut / double(TimelineFps));
            Fill(dc, {0, 0, area.right, RulerBottom}, GetSysColor(COLOR_BTNFACE));
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            RECT text{Inset, 0, right, RulerBottom};
            DrawTextW(dc, label, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }
    }
    if (font) SelectObject(dc, font);
}

/// 功能：在内存画完整画面再复制到窗口；参数：window、state — 控件与视图状态；返回：无。
void PaintStrip(HWND window, const StripState& state) {
    PAINTSTRUCT paint{};
    HDC screen = BeginPaint(window, &paint);
    RECT area{};
    GetClientRect(window, &area);
    if (screen && area.right > 0 && area.bottom > 0) {
        const auto buffer = CreateCompatibleDC(screen);
        const auto bitmap = buffer ? CreateCompatibleBitmap(screen, area.right, area.bottom) : nullptr;
        const auto old = bitmap ? SelectObject(buffer, bitmap) : nullptr;
        if (old) {
            DrawStrip(window, state, buffer, area);
            BitBlt(screen, 0, 0, area.right, area.bottom, buffer, 0, 0, SRCCOPY);
            SelectObject(buffer, old);
        } else DrawStrip(window, state, screen, area);
        if (bitmap) DeleteObject(bitmap);
        if (buffer) DeleteDC(buffer);
    }
    EndPaint(window, &paint);
}

/// 功能：以鼠标横坐标更新项目位置；参数：window、state、x — 控件、状态和像素；返回：无。
void PickPosition(HWND window, const StripState& state, int x) {
    const auto frame = TimelinePositionAtPixel(state.bounds, View(window, state), x - Inset, state.snap ? SnapPixels : 0);
    SendMessageW(GetParent(window), TimelinePositionMessage, static_cast<WPARAM>(frame), 0);
}

/// 功能：按绘制边界命中片段；参数：view、state、x — 视口、状态与局部像素；返回：被点到的片段下标。
std::optional<std::size_t> HitClip(const TimelineViewport& view, const StripState& state, int x) {
    if (x < 0 || x >= view.width) return std::nullopt;
    for (std::size_t i = 0; i < state.info.size(); ++i)
        if (TimelinePixel(view, state.bounds[i]) <= x && x < TimelinePixel(view, state.bounds[i + 1])) return i;
    return std::nullopt;
}

/// 功能：判断鼠标是否点在片段内侧的把手；参数：视口、状态、片段下标及局部横坐标；返回：入点、出点或空。
std::optional<TimelineTrimEdge> HitTrimHandle(const TimelineViewport& view, const StripState& state,
                                             std::size_t index, int x) {
    if (!HasTrimHandles(view, state, index)) return std::nullopt;
    const auto left = TimelinePixel(view, state.bounds[index]);
    const auto right = TimelinePixel(view, state.bounds[index + 1]);
    if (state.bounds[index] >= view.firstFrame && x - left < HandleWidth) return TimelineTrimEdge::In;
    if (state.bounds[index + 1] <= view.firstFrame + view.frameCount && right - x <= HandleWidth)
        return TimelineTrimEdge::Out;
    return std::nullopt;
}

/// 功能：根据鼠标位移试算裁剪；参数：视口、拖动状态、片段下标、调整方向及横坐标；返回：临时源范围、边的位置和有效位移。
std::optional<TrimDraft> PreviewTrim(const TimelineViewport& view, const StripState& state,
                                     std::size_t index, TimelineTrimEdge edge, int x) {
    const auto& clip = state.clips[index];
    const auto sourceLength = state.info[index].sourceLength;
    if (!sourceLength) return std::nullopt;
    const bool changesIn = edge == TimelineTrimEdge::In;
    const auto edgeFrame = state.bounds[index + (changesIn ? 0 : 1)];
    const int pixelDelta = x - state.pressX;
    auto delta = TimelineFrameDelta(view, pixelDelta);
    if (state.snap && pixelDelta) {
        const auto target = TimelinePixel(view, edgeFrame) + pixelDelta;
        if (const auto snap = SnapTimelineCut(state.bounds, view, target, SnapPixels, edgeFrame)) delta = *snap - edgeFrame;
    }
    const auto maxClipLength = MaxTimelineFrames - state.bounds.back() + clip.sourceOut - clip.sourceIn;
    const auto candidate = TrimTimelineClip(clip, edge, delta, *sourceLength, maxClipLength);
    if (!candidate) return std::nullopt;
    const auto applied = changesIn ? candidate->sourceIn - clip.sourceIn : candidate->sourceOut - clip.sourceOut;
    return TrimDraft{*candidate, edgeFrame + applied, applied};
}

/// 功能：清除拖动状态和鼠标捕获；参数：window、state — 控件与状态；返回：无。
void EndGesture(HWND window, StripState& state) {
    state.pressed = false;
    state.grabbed.reset();
    state.dropSlot.reset();
    state.trimEdge.reset();
    state.trimDraft.reset();
    if (GetCapture() == window) ReleaseCapture();
    InvalidateRect(window, nullptr, FALSE);
}

/// 功能：处理时间轴鼠标与滚动消息；参数：window、message、wParam、lParam — Win32 消息；返回：消息处理结果。
LRESULT CALLBACK TimelineStripProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = State(window);
    if (!state && message == WM_CREATE) {
        try {
            state = new StripState;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            ScrollTo(window, *state, 0);
            return 0;
        } catch (...) { return -1; }
    }
    if (!state) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: PaintStrip(window, *state); return 0;
    case WM_HSCROLL:
        if (!state->pressed) ScrollBar(window, *state, LOWORD(wParam));
        return 0;
    case WM_SIZE:
        if (state->pressed) EndGesture(window, *state);
        break;
    case WM_SETCURSOR: {
        POINT cursor{};
        RECT area{};
        GetClientRect(window, &area);
        if (LOWORD(lParam) == HTCLIENT && GetCursorPos(&cursor) && ScreenToClient(window, &cursor)
            && cursor.y >= ClipTop && cursor.y < area.bottom - 4) {
            const auto view = View(window, *state);
            const auto x = cursor.x - Inset;
            const auto clip = HitClip(view, *state, x);
            if (clip && HitTrimHandle(view, *state, *clip, x)) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        if (state->clips.empty()) return 0;
        SetFocus(window);
        SetCapture(window);
        state->pressed = true;
        state->pressX = GET_X_LPARAM(lParam);
        RECT area{};
        GetClientRect(window, &area);
        const auto y = GET_Y_LPARAM(lParam);
        if (y >= ClipTop && y < area.bottom - 4) {
            const auto view = View(window, *state);
            const auto x = state->pressX - Inset;
            state->grabbed = HitClip(view, *state, x);
            if (state->grabbed) state->trimEdge = HitTrimHandle(view, *state, *state->grabbed, x);
        }
        if (state->grabbed) SendMessageW(GetParent(window), TimelineSelectMessage, *state->grabbed, 0);
        else PickPosition(window, *state, state->pressX);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (state->pressed) {
            const auto x = GET_X_LPARAM(lParam);
            if (!state->grabbed) PickPosition(window, *state, x);
            else if (state->dropSlot || state->trimDraft || std::abs(x - state->pressX) >= GetSystemMetrics(SM_CXDRAG)) {
                const auto view = View(window, *state);
                if (state->trimEdge) state->trimDraft = PreviewTrim(view, *state, *state->grabbed, *state->trimEdge, x);
                else state->dropSlot = TimelineInsertionSlot(state->bounds, TimelineFrameAtPixel(view, x - Inset));
                InvalidateRect(window, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (state->pressed) {
            const auto grabbed = state->grabbed;
            const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
            const auto edge = state->trimEdge;
            const bool dragged = state->dropSlot || state->trimDraft || std::abs(x - state->pressX) >= GetSystemMetrics(SM_CXDRAG);
            const auto view = View(window, *state);
            const auto draft = grabbed && edge && dragged ? PreviewTrim(view, *state, *grabbed, *edge, x) : std::nullopt;
            EndGesture(window, *state);
            if (grabbed && dragged) {
                RECT area{};
                GetClientRect(window, &area);
                if (y >= 0 && y < area.bottom) {
                    if (edge) {
                        if (draft && draft->delta) {
                            const UINT action = *edge == TimelineTrimEdge::In ? TimelineTrimInMessage : TimelineTrimOutMessage;
                            SendMessageW(GetParent(window), action, *grabbed, static_cast<LPARAM>(draft->delta));
                        }
                    } else {
                        const auto slot = TimelineInsertionSlot(state->bounds, TimelineFrameAtPixel(view, x - Inset));
                        SendMessageW(GetParent(window), TimelineMoveMessage, *grabbed, slot);
                    }
                }
            } else if (grabbed) PickPosition(window, *state, x);
        }
        return 0;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED: if (state->pressed) EndGesture(window, *state); return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE && state->pressed) { EndGesture(window, *state); return 0; }
        break;
    case WM_GETDLGCODE:
        if (state->pressed && wParam == VK_ESCAPE) return DLGC_WANTMESSAGE;
        break;
    case WM_NCDESTROY:
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        delete state;
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}
}

HWND CreateTimelineStrip(HWND parent, int id, RECT bounds) {
    WNDCLASSW type{};
    type.lpfnWndProc = TimelineStripProc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = StripClass;
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowW(StripClass, L"图形时间轴", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_HSCROLL,
        bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), type.hInstance, nullptr);
}

void SetTimelineStripModel(HWND strip, const std::vector<TimelineClip>& clips, std::vector<TimelineStripClipInfo> info,
                           std::optional<std::size_t> selection) {
    if (auto* state = State(strip)) {
        if (info.size() != clips.size()) return;
        auto bounds = TimelineBoundaries(clips);
        if (state->pressed) EndGesture(strip, *state);
        state->clips = clips;
        state->bounds = std::move(bounds);
        state->info = std::move(info);
        state->selected = selection;
        ScrollTo(strip, *state, state->first);
    }
}

void SetTimelineStripSelection(HWND strip, std::optional<std::size_t> selection) {
    if (auto* state = State(strip)) {
        state->selected = selection;
        InvalidateRect(strip, nullptr, FALSE);
    }
}

void SetTimelineStripPlayhead(HWND strip, int64_t frame) {
    if (auto* state = State(strip)) {
        state->playhead = frame;
        auto first = state->first;
        const auto visible = VisibleFrames(*state);
        if (frame < first || frame > first + visible) first = frame - visible / 2;
        ScrollTo(strip, *state, first);
    }
}

void SetTimelineStripOptions(HWND strip, int zoom, bool snap) {
    if (auto* state = State(strip)) {
        const bool scaleChanged = state->zoom != zoom;
        state->zoom = std::max(1, zoom);
        state->snap = snap;
        const auto center = std::clamp(state->playhead, int64_t{0}, state->bounds.back());
        ScrollTo(strip, *state, scaleChanged ? center - VisibleFrames(*state) / 2 : state->first);
    }
}
}
