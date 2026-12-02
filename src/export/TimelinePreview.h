// 将同一时间轴渲染成供现有播放器连续读取的临时 MP4。
#pragma once
#include "TimelineExport.h"
#include <memory>

namespace miniclip {
class TimelinePreviewFile {
public:
    /// 功能：创建独占预览目录；参数：parent — 临时目录所在位置；返回：无，创建失败时报错。
    explicit TimelinePreviewFile(const std::filesystem::path& parent);
    /// 功能：释放预览文件和目录；参数：无；返回：无。
    ~TimelinePreviewFile();
    TimelinePreviewFile(const TimelinePreviewFile&) = delete;
    TimelinePreviewFile& operator=(const TimelinePreviewFile&) = delete;

    /// 功能：取得预览路径；参数：无；返回：仅在对象存活时可借用的路径。
    const std::filesystem::path& Path() const { return file_; }

private:
    std::filesystem::path directory_, file_;
};

/// 功能：以正式导出的规则生成连续预览；参数：project、parent、cancel、progress — 借用项目、临时目录、取消和进度回调；返回：拥有文件的共享对象。
std::shared_ptr<const TimelinePreviewFile> RenderTimelinePreview(const EditorProject& project,
    const std::filesystem::path& parent, const std::atomic<bool>* cancel = nullptr,
    const std::function<void(int64_t)>& progress = {});
}
