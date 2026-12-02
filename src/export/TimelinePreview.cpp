// 从后台渲染到播放器关闭，始终有人拥有临时文件。
#define NOMINMAX
#include "TimelinePreview.h"
#include <Windows.h>

namespace miniclip {
TimelinePreviewFile::TimelinePreviewFile(const std::filesystem::path& parent) {
    static std::atomic<uint64_t> sequence{0};
    const auto prefix = L"MiniClipStudio-preview-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64()) + L"-";
    for (;;) {
        directory_ = parent / (prefix + std::to_wstring(sequence.fetch_add(1)));
        file_ = directory_ / L"preview.mp4";
        std::error_code error;
        if (std::filesystem::create_directory(directory_, error)) return;
        if (error) throw std::runtime_error("无法创建作品预览的临时目录（错误 " + std::to_string(error.value()) + "）。");
    }
}

TimelinePreviewFile::~TimelinePreviewFile() {
    std::error_code ignored;
    std::filesystem::remove(file_, ignored);
    std::filesystem::remove(directory_, ignored);
}

std::shared_ptr<const TimelinePreviewFile> RenderTimelinePreview(const EditorProject& project,
    const std::filesystem::path& parent, const std::atomic<bool>* cancel, const std::function<void(int64_t)>& progress) {
    if (cancel && cancel->load()) throw TranscodeCancelled();
    auto preview = std::make_shared<TimelinePreviewFile>(parent);
    ExportTimelineMp4(project, preview->Path(), cancel, progress);
    return preview;
}
}
