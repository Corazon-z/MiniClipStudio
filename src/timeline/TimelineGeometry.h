// 把单轨的整数时间转换成可滚动视图的像素坐标，并定义拖动落点。
#pragma once
#include "SingleTrack.h"

namespace miniclip {
struct TimelineViewport {
    int64_t firstFrame;
    int64_t frameCount;
    int width;
};

enum class TimelineTrimEdge { In, Out };

/// 功能：构造片段边界表；参数：clips — 有序时间轴；返回：从 0 到末尾的边界。
std::vector<int64_t> TimelineBoundaries(const std::vector<TimelineClip>& clips);

/// 功能：将项目格映射到横坐标；参数：view、frame — 可见范围与项目格；返回：相对左边的像素，可在视口外。
int64_t TimelinePixel(const TimelineViewport& view, int64_t frame);

/// 功能：将横坐标换成最近一格；参数：view、x — 可见范围与局部像素；返回：可见范围内的项目格。
int64_t TimelineFrameAtPixel(const TimelineViewport& view, int x);

/// 功能：把有正负的横向像素差转换成项目格差；参数：view、deltaX — 视口与位移；返回：四舍五入后的格数。
int64_t TimelineFrameDelta(const TimelineViewport& view, int deltaX);

/// 功能：寻找鼠标附近的可见切点；参数：bounds、view、x、tolerance、excluded — 边界、视口、局部坐标、像素阈值和跳过的边界；
/// 返回：最近的候选切点，找不到则为空。
std::optional<int64_t> SnapTimelineCut(const std::vector<int64_t>& bounds, const TimelineViewport& view,
                                      int64_t x, int tolerance, int64_t excluded);

/// 功能：在像素阈值内吸附到可见切点；参数：bounds、view、x、tolerance — 边界、视口、鼠标位置及像素阈值；返回：项目格。
int64_t TimelinePositionAtPixel(const std::vector<int64_t>& bounds, const TimelineViewport& view, int x, int tolerance);

/// 功能：按片段中点确定拖放插槽；参数：bounds、frame — 边界和项目格；返回：删除原片段前的插槽编号。
std::size_t TimelineInsertionSlot(const std::vector<int64_t>& bounds, int64_t frame);

/// 功能：把指定片段移动到插槽；参数：clips、source、slot — 有序清单、原下标、删除前的插槽；返回：移动后下标，无变化时为空。
std::optional<std::size_t> MoveTimelineClip(std::vector<TimelineClip>& clips, std::size_t source, std::size_t slot);

/// 功能：只调整一侧源边界；参数：clip、edge、delta、sourceLength、maxClipLength — 原片段、边、格差、源长度和该片段长度预算；
/// 返回：限制后的新片段，输入范围无效时为空。
std::optional<TimelineClip> TrimTimelineClip(TimelineClip clip, TimelineTrimEdge edge, int64_t delta,
                                            int64_t sourceLength, int64_t maxClipLength);
}
