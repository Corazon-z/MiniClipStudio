// 快照只保存素材编号和整数区间，不持有媒体缓冲。
#include "ClipHistory.h"
#include <utility>

namespace miniclip {
namespace {
/// 功能：加入一个有界快照；参数：stack、clips — 历史队列与当前片段；返回：无。
void Remember(std::deque<std::vector<TimelineClip>>& stack, const std::vector<TimelineClip>& clips) {
    stack.push_back(clips);
    if (stack.size() > ClipHistory::Limit) stack.pop_front();
}

/// 功能：从一侧历史切换到另一侧；参数：from、to、current — 原历史、目标历史和当前清单；返回：成功时为 true。
bool Restore(std::deque<std::vector<TimelineClip>>& from, std::deque<std::vector<TimelineClip>>& to,
             std::vector<TimelineClip>& current) {
    if (from.empty()) return false;
    Remember(to, current);
    current = std::move(from.back());
    from.pop_back();
    return true;
}
}

bool ClipHistory::Apply(std::vector<TimelineClip>& current, std::vector<TimelineClip> replacement) {
    TimelineLength(replacement);
    if (current == replacement) return false;
    Remember(undo_, current);
    current = std::move(replacement);
    redo_.clear();
    return true;
}

bool ClipHistory::Undo(std::vector<TimelineClip>& current) { return Restore(undo_, redo_, current); }
bool ClipHistory::Redo(std::vector<TimelineClip>& current) { return Restore(redo_, undo_, current); }

void ClipHistory::MarkSaved(const std::vector<TimelineClip>& current) { saved_ = current; }
}
