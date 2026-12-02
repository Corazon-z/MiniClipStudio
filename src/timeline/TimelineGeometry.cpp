// 坐标、吸附与片段置换不依赖 Win32，便于单独测试。
#include "TimelineGeometry.h"
#include <algorithm>
#include <cstdlib>

namespace miniclip {
std::vector<int64_t> TimelineBoundaries(const std::vector<TimelineClip>& clips) {
    TimelineLength(clips);
    std::vector<int64_t> bounds{0};
    bounds.reserve(clips.size() + 1);
    for (const auto& clip : clips) bounds.push_back(bounds.back() + clip.sourceOut - clip.sourceIn);
    return bounds;
}

int64_t TimelinePixel(const TimelineViewport& view, int64_t frame) {
    const auto scale = (frame - view.firstFrame) * view.width;
    const auto half = view.frameCount / 2;
    return (scale + (scale < 0 ? -half : half)) / view.frameCount;
}

int64_t TimelineFrameAtPixel(const TimelineViewport& view, int x) {
    const auto pixel = std::clamp(x, 0, view.width);
    return view.firstFrame + (pixel * view.frameCount + view.width / 2) / view.width;
}

int64_t TimelineFrameDelta(const TimelineViewport& view, int deltaX) {
    const auto scaled = deltaX * view.frameCount;
    const auto half = view.width / 2;
    return (scaled + (scaled < 0 ? -half : half)) / view.width;
}

std::optional<int64_t> SnapTimelineCut(const std::vector<int64_t>& bounds, const TimelineViewport& view,
                                      int64_t x, int tolerance, int64_t excluded) {
    if (tolerance <= 0) return std::nullopt;
    std::optional<int64_t> frame;
    auto bestDistance = int64_t{tolerance} + 1;
    for (auto cut = std::lower_bound(bounds.begin(), bounds.end(), view.firstFrame);
         cut != bounds.end() && *cut <= view.firstFrame + view.frameCount; ++cut) {
        if (*cut == excluded) continue;
        const auto distance = std::abs(TimelinePixel(view, *cut) - x);
        if (distance < bestDistance) {
            bestDistance = distance;
            frame = *cut;
        }
    }
    return frame;
}

int64_t TimelinePositionAtPixel(const std::vector<int64_t>& bounds, const TimelineViewport& view, int x, int tolerance) {
    if (bounds.size() < 2) return 0;
    const auto total = bounds.back();
    const auto frame = std::clamp(TimelineFrameAtPixel(view, x), int64_t{0}, total - 1);
    return SnapTimelineCut(bounds, view, x, tolerance, total).value_or(frame);
}

std::size_t TimelineInsertionSlot(const std::vector<int64_t>& bounds, int64_t frame) {
    if (bounds.empty()) return 0;
    for (std::size_t i = 0; i + 1 < bounds.size(); ++i)
        if (frame * 2 < bounds[i] + bounds[i + 1]) return i;
    return bounds.size() - 1;
}

std::optional<std::size_t> MoveTimelineClip(std::vector<TimelineClip>& clips, std::size_t source, std::size_t slot) {
    if (source >= clips.size() || slot > clips.size() || slot == source || slot == source + 1) return std::nullopt;
    if (slot < source) std::rotate(clips.begin() + slot, clips.begin() + source, clips.begin() + source + 1);
    else std::rotate(clips.begin() + source, clips.begin() + source + 1, clips.begin() + slot);
    return slot < source ? slot : slot - 1;
}

std::optional<TimelineClip> TrimTimelineClip(TimelineClip clip, TimelineTrimEdge edge, int64_t delta,
                                            int64_t sourceLength, int64_t maxClipLength) {
    if (clip.sourceIn < 0 || clip.sourceOut <= clip.sourceIn || clip.sourceOut > sourceLength) return std::nullopt;
    const auto length = clip.sourceOut - clip.sourceIn;
    if (maxClipLength < length) return std::nullopt;
    const auto extra = maxClipLength - length;
    if (edge == TimelineTrimEdge::In)
        clip.sourceIn += std::clamp(delta, -std::min(clip.sourceIn, extra), length - 1);
    else
        clip.sourceOut += std::clamp(delta, 1 - length, std::min(sourceLength - clip.sourceOut, extra));
    return clip;
}
}
