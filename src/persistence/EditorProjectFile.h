// 这个模块读写 .mcsproj 项目文件。文件保存素材引用，探测信息在打开时重建。
#pragma once
#include "../project/EditorProject.h"

namespace miniclip {
enum class ProjectSaveMode { CreateNew, ReplaceExisting };

/// 功能：把项目快照保存成 UTF-8 JSON。草稿写完后才替换正式文件。
/// 参数：file — .mcsproj 目标路径；project — 借用的项目快照。
/// 参数：mode — 默认只创建新文件；用户确认覆盖后才传 ReplaceExisting。
/// 返回：无；路径、序列化或磁盘操作失败时抛异常。
void SaveEditorProject(const std::filesystem::path& file, const EditorProject& project,
                       ProjectSaveMode mode = ProjectSaveMode::CreateNew);

/// 功能：校验项目 JSON，再按原顺序探测其中的媒体引用。
/// 参数：file — .mcsproj 路径；cancel — 借用的任务取消标志。
/// 返回：完整项目快照，包含缺失素材；格式错误或取消时抛异常。
EditorProject LoadEditorProject(const std::filesystem::path& file, const std::atomic<bool>& cancel);
}
