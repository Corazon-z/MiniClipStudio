// 记录单轨片段的撤销、重做和上次保存时的顺序与区间。
#pragma once
#include "SingleTrack.h"
#include <deque>

namespace miniclip {
class ClipHistory {
public:
    static constexpr std::size_t Limit = 64;

    /// 功能：应用有效编辑并记录旧片段；参数：current、replacement — 当前与新清单；返回：实际改变时为 true。
    bool Apply(std::vector<TimelineClip>& current, std::vector<TimelineClip> replacement);
    /// 功能：恢复上一次编辑前的清单；参数：current — 待更新清单；返回：成功时为 true。
    bool Undo(std::vector<TimelineClip>& current);
    /// 功能：恢复刚撤销的清单；参数：current — 待更新清单；返回：成功时为 true。
    bool Redo(std::vector<TimelineClip>& current);

    /// 功能：记录保存点；参数：current — 刚保存的清单；返回：无。
    void MarkSaved(const std::vector<TimelineClip>& current);
    /// 功能：比较保存点；参数：current — 当前清单；返回：内容有变化时为 true。
    bool HasChanges(const std::vector<TimelineClip>& current) const { return current != saved_; }
    /// 功能：查询撤销可用性；参数：无；返回：有历史时为 true。
    bool CanUndo() const { return !undo_.empty(); }
    /// 功能：查询重做可用性；参数：无；返回：有刚撤销的历史时为 true。
    bool CanRedo() const { return !redo_.empty(); }

private:
    std::deque<std::vector<TimelineClip>> undo_, redo_;
    std::vector<TimelineClip> saved_;
};
}
