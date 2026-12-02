// 单轨片段使用左闭右开区间 [sourceIn, sourceOut)，相接的两段只在一侧拥有切点。
#include "SingleTrack.h"
#include <cmath>
#include <stdexcept>

namespace miniclip {
int64_t TimelineFrameAtSeconds(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0 || seconds > MaxTimelineFrames / double(TimelineFps))
        throw std::runtime_error("时间应为 0 至 86400 秒之间的有限数字。");
    return std::llround(seconds * TimelineFps);
}

int64_t TimelineLength(const std::vector<TimelineClip>& clips) {
    if (clips.size() > MaxTimelineClips) throw std::runtime_error("时间轴最多支持 256 个片段。");
    int64_t length = 0;
    for (const auto& clip : clips) {
        if (!clip.assetId || clip.sourceIn < 0 || clip.sourceOut <= clip.sourceIn || clip.sourceOut > MaxTimelineFrames)
            throw std::runtime_error("片段的出点必须晚于入点，且至少相差一帧。");
        length += clip.sourceOut - clip.sourceIn;
        if (length > MaxTimelineFrames) throw std::runtime_error("作品总长不能超过 24 小时。");
    }
    return length;
}

std::optional<TimelinePosition> ResolveTimelineFrame(const std::vector<TimelineClip>& clips, int64_t projectFrame) {
    if (projectFrame < 0 || projectFrame >= TimelineLength(clips)) return std::nullopt;
    int64_t offset = projectFrame;
    for (std::size_t i = 0; i < clips.size(); ++i) {
        const auto& clip = clips[i];
        const auto length = clip.sourceOut - clip.sourceIn;
        if (offset < length) return TimelinePosition{i, clip.sourceIn + offset};
        offset -= length;
    }
    return std::nullopt;
}

std::size_t SplitTimelineClip(std::vector<TimelineClip>& clips, int64_t projectFrame) {
    const auto cut = ResolveTimelineFrame(clips, projectFrame);
    if (!cut || cut->sourceFrame == clips[cut->clipIndex].sourceIn)
        throw std::runtime_error("分割位置必须落在片段内部，不能正好位于起点、切点或结尾。");
    if (clips.size() >= MaxTimelineClips) throw std::runtime_error("时间轴最多支持 256 个片段。");
    const auto right = cut->clipIndex + 1;
    const TimelineClip tail{clips[cut->clipIndex].assetId, cut->sourceFrame, clips[cut->clipIndex].sourceOut};
    clips.insert(clips.begin() + right, tail);
    clips[cut->clipIndex].sourceOut = cut->sourceFrame;
    return right;
}
}
