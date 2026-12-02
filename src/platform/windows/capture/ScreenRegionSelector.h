// 用途：显示拖选覆盖层，返回校验后的屏幕物理像素区域。
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <optional>
namespace miniclip {
struct ScreenRegion { int left = 0, top = 0, width = 0, height = 0; };

/**
 * 功能：整理拖选方向、裁到桌面范围，再校验并收成偶数尺寸。
 * 参数：start — 拖动起点，屏幕物理像素坐标。
 * 参数：end — 拖动终点，屏幕物理像素坐标。
 * 参数：desktop — 虚拟桌面的物理像素边界。
 * 返回：有效区域；太小、太大或不相交时为nullopt。
 */
std::optional<ScreenRegion> NormalizeScreenRegion(POINT start, POINT end, const RECT& desktop);

/**
 * 功能：在物理像素坐标下读取整个虚拟桌面范围。
 * 参数：无。
 * 返回：虚拟桌面矩形，单位物理像素，左上角可能为负。
 */
RECT PhysicalDesktopBounds();

/**
 * 功能：显示覆盖层，让用户拖选录屏区域。
 * 参数：owner — 所属窗口句柄；空句柄表示独立窗口。
 * 返回：拖选区域；Esc、右键或退出时为空。
 */
std::optional<ScreenRegion> SelectScreenRegion(HWND owner);
}
