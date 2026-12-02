// 这个模块把单轨有序片段渲染到同一条 H.264 轨和连续 AAC 轨。
#pragma once
#include "Transcode.h"
#include "../project/EditorProject.h"

namespace miniclip {
/// 功能：将整个项目按时间轴顺序导出成新 MP4；参数：project、output、cancel、progress — 借用项目、路径、取消及后台进度回调；返回：帧、样本和耗时统计。
TranscodeMetrics ExportTimelineMp4(const EditorProject& project, const std::filesystem::path& output,
    const std::atomic<bool>* cancel = nullptr, const std::function<void(int64_t)>& progress = {});
}
