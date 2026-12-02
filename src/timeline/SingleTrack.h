// 单轨时间轴的纯计算。每一格是 1/30 秒，片段首尾相接。
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

namespace miniclip {
inline constexpr int TimelineFps = 30;
inline constexpr int64_t MaxTimelineFrames = 24LL * 60 * 60 * TimelineFps;
inline constexpr std::size_t MaxTimelineClips = 256;

struct TimelineClip {
    uint32_t assetId = 0;
    int64_t sourceIn = 0;
    int64_t sourceOut = 0;

    bool operator==(const TimelineClip&) const = default;
};

struct TimelinePosition {
    std::size_t clipIndex;
    int64_t sourceFrame;
};

/// 功能：将秒数对齐到 30 fps 的最近一格；参数：seconds — 非负秒数；返回：整数格，超范围时报错。
int64_t TimelineFrameAtSeconds(double seconds);

/// 功能：校验片段并累计总长；参数：clips — 按播放顺序排列的片段；返回：作品长度，单位为格。
int64_t TimelineLength(const std::vector<TimelineClip>& clips);

/// 功能：将作品坐标映射到素材坐标；参数：clips — 片段；projectFrame — 作品上的一格；返回：命中的片段和源位置。
std::optional<TimelinePosition> ResolveTimelineFrame(const std::vector<TimelineClip>& clips, int64_t projectFrame);

/// 功能：在作品坐标处把一个片段分成两段；参数：clips — 待修改单轨；projectFrame — 切点；返回：新右半段的下标。
std::size_t SplitTimelineClip(std::vector<TimelineClip>& clips, int64_t projectFrame);
}
