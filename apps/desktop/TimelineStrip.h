// Win32 时间轴视图，只显示项目并向编辑器发送鼠标操作。
#pragma once
#include <Windows.h>
#include "../../src/timeline/SingleTrack.h"
#include <string>

namespace miniclip {
inline constexpr UINT TimelineSelectMessage = WM_APP + 90;
inline constexpr UINT TimelinePositionMessage = WM_APP + 91;
inline constexpr UINT TimelineMoveMessage = WM_APP + 92;
inline constexpr UINT TimelineTrimInMessage = WM_APP + 93;
inline constexpr UINT TimelineTrimOutMessage = WM_APP + 94;

struct TimelineStripClipInfo {
    std::wstring label;
    std::optional<int64_t> sourceLength;
};

/// 功能：建立时间轴子窗口；参数：parent、id、bounds — 所属窗口、控件编号和父窗口坐标矩形；返回：句柄，失败为空。
HWND CreateTimelineStrip(HWND parent, int id, RECT bounds);

/// 功能：更新片段快照；参数：strip、clips、info、selection — 控件、片段、标题与源长度、选中下标；返回：无。
void SetTimelineStripModel(HWND strip, const std::vector<TimelineClip>& clips, std::vector<TimelineStripClipInfo> info,
                           std::optional<std::size_t> selection);

/// 功能：同步选中片段；参数：strip、selection — 控件与选中下标；返回：无。
void SetTimelineStripSelection(HWND strip, std::optional<std::size_t> selection);

/// 功能：同步作品位置；参数：strip、frame — 控件与项目格；返回：无。
void SetTimelineStripPlayhead(HWND strip, int64_t frame);

/// 功能：设置横轴缩放与吸附；参数：strip、zoom、snap — 控件、倍率与吸附开关；返回：无。
void SetTimelineStripOptions(HWND strip, int zoom, bool snap);
}
