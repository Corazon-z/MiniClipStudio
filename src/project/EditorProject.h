// 这个模块定义编辑项目的素材清单，并复用 S01 探测素材信息。
#pragma once
#include "../media/probe/MediaProbe.h"
#include "../timeline/SingleTrack.h"
#include <filesystem>

namespace miniclip {
inline constexpr std::size_t MaxEditorAssets = 256;

enum class AssetAvailability { Ready, Missing, Unreadable };

struct AssetReference {
    uint32_t id;
    std::filesystem::path path;
};

struct EditorAsset {
    AssetReference reference;
    AssetAvailability availability = AssetAvailability::Unreadable;
    std::optional<MediaInfo> media;
    std::string error;
};

struct EditorProject {
    std::vector<EditorAsset> assets;
    std::vector<TimelineClip> clips;
};

/// 功能：按编号查找素材；参数：project、id — 项目与编号；返回：借用指针，未找到则为空。
const EditorAsset* FindEditorAsset(const EditorProject& project, uint32_t id);

/// 功能：取动态视频的片段出点上限；参数：asset — 已探测素材；返回：以 30 fps 计的完整格数，未知返回空。
std::optional<int64_t> EditorVideoLength(const EditorAsset& asset);

/// 功能：判断路径是否为可保存的普通 Windows 绝对路径。
/// 参数：path — 待检查的磁盘或共享文件路径。
/// 返回：有完整根目录且没有设备路径前缀或控制字符时为 true。
bool IsEditorFilePath(const std::filesystem::path& path);

/// 功能：判断两个路径是否指向同一个文件，含同路径和文件别名。
/// 参数：left、right — 待比较的路径；这里只比较，不修改文件。
/// 返回：路径相同或文件系统确认两者相同时为 true。
bool SameEditorFile(const std::filesystem::path& left, const std::filesystem::path& right);

/// 功能：探测一个已有编号的文件引用，并记录缺失或无法读取的原因。
/// 参数：reference — 素材编号与绝对路径；cancel — 借用的取消标志。
/// 返回：含探测状态的自有素材；取消时抛出 MediaProbeCancelled。
EditorAsset InspectEditorAsset(AssetReference reference, const std::atomic<bool>& cancel);

/// 功能：去重并将选中的媒体加入项目快照；任一新素材失败则整批失败。
/// 参数：project — 待更新的值副本；paths — 选中的路径；cancel — 借用的取消标志。
/// 返回：加入新素材后的项目；原项目由调用方保留到成功为止。
EditorProject ImportEditorAssets(EditorProject project, const std::vector<std::filesystem::path>& paths,
                                 const std::atomic<bool>& cancel);
}
