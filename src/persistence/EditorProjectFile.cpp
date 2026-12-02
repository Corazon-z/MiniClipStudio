// 这个模块用 nlohmann/json 处理带版本号的项目清单，用 Win32 文件操作发布保存结果。
#include "EditorProjectFile.h"
#define NOMINMAX
#include <Windows.h>
#include "../../third_party/nlohmann-json/json.hpp"
#include <fstream>
#include <limits>
#include <unordered_set>

namespace miniclip {
namespace {
using nlohmann::json;
constexpr int ProjectVersion = 2;
constexpr std::size_t MaxProjectBytes = 4 * 1024 * 1024;
constexpr auto ProjectFormat = "MiniClipStudio";

/// 功能：报告文件操作的 Windows 错误；参数：operation — 操作名；返回：抛出异常。
[[noreturn]] void FileError(const char* operation) {
    const DWORD code = GetLastError();
    throw std::runtime_error(std::string(operation) + "（Windows 错误 " + std::to_string(code) + "）");
}

/// 功能：检查项目扩展名和路径；参数：file — 路径；返回：无，失败时抛异常。
void CheckProjectPath(const std::filesystem::path& file) {
    if (!IsEditorFilePath(file) || _wcsicmp(file.extension().c_str(), L".mcsproj") != 0)
        throw std::runtime_error("请选择扩展名为 .mcsproj 的项目文件。");
}

/// 功能：校验引用并登记编号；参数：reference — 引用；ids — 已登记编号；返回：无，失败时抛异常。
void CheckReference(const AssetReference& reference, std::unordered_set<uint32_t>& ids) {
    if (!reference.id || !ids.insert(reference.id).second)
        throw std::runtime_error("项目中有无效或重复的素材编号。");
    if (!IsEditorFilePath(reference.path)) throw std::runtime_error("项目中有无效的素材绝对路径。");
}

/// 功能：从 JSON 数字读取素材编号；参数：field — 原始 JSON 值；返回：经校验的 uint32_t 正整数。
uint32_t ReadAssetId(const json& field) {
    if (!field.is_number_unsigned()) throw std::runtime_error("项目中的素材编号必须是正整数。");
    const auto number = field.get<uint64_t>();
    if (number < 1 || number > std::numeric_limits<uint32_t>::max())
        throw std::runtime_error("项目中的素材编号超出整数范围。");
    return static_cast<uint32_t>(number);
}

/// 功能：读取时间轴帧数；参数：field — 原始 JSON 值；返回：范围内的非负整数。
int64_t ReadTimelineFrame(const json& field) {
    if (!field.is_number_unsigned() || field.get<uint64_t>() > MaxTimelineFrames)
        throw std::runtime_error("项目时间轴含有非法帧数。");
    return field.get<int64_t>();
}

/// 功能：读取有限长度的项目文本；参数：file — 路径；返回：自有 UTF-8 字节串。
std::string ReadProjectText(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input) throw std::runtime_error("打不开项目文件。");
    const auto length = input.tellg();
    if (length < 0 || length > static_cast<std::streamoff>(MaxProjectBytes))
        throw std::runtime_error("项目文件无法读取或超过 4 MiB。");
    std::string bytes(static_cast<std::size_t>(length), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("读取项目文件失败。");
    if (bytes.starts_with("\xEF\xBB\xBF")) bytes.erase(0, 3);
    return bytes;
}

// 草稿对象拥有文件句柄和草稿路径。异常退出时自动关闭和清理草稿。
class ProjectDraft {
public:
    /// 功能：独占创建同目录草稿；参数：file — 正式路径；返回：无，创建失败时抛异常。
    explicit ProjectDraft(const std::filesystem::path& file) {
        static std::atomic<uint64_t> sequence{0};
        path_ = file.native() + L".part-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(sequence.fetch_add(1));
        handle_ = CreateFileW(path_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) FileError("创建项目草稿失败");
    }

    ProjectDraft(const ProjectDraft&) = delete;
    ProjectDraft& operator=(const ProjectDraft&) = delete;

    /// 功能：关闭句柄并清理未发布的草稿；参数：无；返回：无。
    ~ProjectDraft() {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        if (!path_.empty()) DeleteFileW(path_.c_str());
    }

    /// 功能：写入完整 JSON 后发布；参数：file、bytes、mode — 路径、文本和覆盖策略；返回：无。
    void Publish(const std::filesystem::path& file, const std::string& bytes, ProjectSaveMode mode) {
        DWORD written = 0;
        const DWORD length = static_cast<DWORD>(bytes.size());
        if (!WriteFile(handle_, bytes.data(), length, &written, nullptr)) FileError("写入项目草稿失败");
        if (written != length) throw std::runtime_error("项目草稿没有完整写入。");
        if (!FlushFileBuffers(handle_)) FileError("刷新项目草稿失败");
        if (!CloseHandle(handle_)) FileError("关闭项目草稿失败");
        handle_ = INVALID_HANDLE_VALUE;
        DWORD flags = MOVEFILE_WRITE_THROUGH;
        if (mode == ProjectSaveMode::ReplaceExisting) flags |= MOVEFILE_REPLACE_EXISTING;
        if (!MoveFileExW(path_.c_str(), file.c_str(), flags)) FileError("发布项目文件失败");
        path_.clear();
    }

private:
    std::filesystem::path path_;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

struct ProjectReferences {
    std::vector<AssetReference> assets;
    std::vector<TimelineClip> clips;
};

/// 功能：校验 JSON 并还原素材与片段；参数：file — 项目路径；返回：项目的有序引用。
ProjectReferences ReadReferences(const std::filesystem::path& file) {
    const auto bytes = ReadProjectText(file);
    if (bytes.find('\0') != std::string::npos) throw std::runtime_error("项目 JSON 含有无效字节。");
    // 项目只有几层。限制深度，避免解析与清理过深的损坏文档。
    const auto checkDepth = [](int depth, json::parse_event_t, json&) {
        if (depth > 8) throw std::runtime_error("项目 JSON 嵌套过深。");
        return true;
    };
    const auto root = json::parse(bytes, checkDepth);
    const auto& version = root.at("version");
    if (root.at("format") != ProjectFormat || !version.is_number_integer() || (version != 1 && version != ProjectVersion))
        throw std::runtime_error("项目格式或版本不受支持。");

    const auto& entries = root.at("assets");
    if (!entries.is_array()) throw std::runtime_error("项目的素材列表格式有误。");
    if (entries.size() > MaxEditorAssets) throw std::runtime_error("项目最多可保存 256 个素材。");
    ProjectReferences references;
    references.assets.reserve(entries.size());
    std::unordered_set<uint32_t> ids;
    for (const auto& entry : entries) {
        const auto& path = entry.at("path").get_ref<const std::string&>();
        AssetReference reference{ReadAssetId(entry.at("id")), std::u8string(path.begin(), path.end())};
        CheckReference(reference, ids);
        references.assets.push_back(std::move(reference));
    }
    if (version == 1) return references;

    if (!root.at("timelineFps").is_number_integer() || root.at("timelineFps") != TimelineFps)
        throw std::runtime_error("项目时间轴帧率不受支持。");
    const auto& clips = root.at("clips");
    if (!clips.is_array() || clips.size() > MaxTimelineClips) throw std::runtime_error("项目的片段列表无效。");
    for (const auto& entry : clips) {
        const auto id = ReadAssetId(entry.at("assetId"));
        if (!ids.contains(id)) throw std::runtime_error("时间轴片段引用了项目中不存在的素材编号。");
        references.clips.push_back({id, ReadTimelineFrame(entry.at("sourceIn")), ReadTimelineFrame(entry.at("sourceOut"))});
    }
    TimelineLength(references.clips);
    return references;
}
}

void SaveEditorProject(const std::filesystem::path& file, const EditorProject& project, ProjectSaveMode mode) {
    CheckProjectPath(file);
    if (project.assets.size() > MaxEditorAssets) throw std::runtime_error("项目最多可保存 256 个素材。");
    TimelineLength(project.clips);
    try {
        auto entries = json::array();
        std::unordered_set<uint32_t> ids;
        for (const auto& asset : project.assets) {
            const auto& reference = asset.reference;
            CheckReference(reference, ids);
            if (SameEditorFile(file, reference.path)) throw std::runtime_error("项目不能覆盖任何源素材。");
            const auto path = reference.path.u8string();
            entries.push_back({{"id", reference.id}, {"path", std::string(path.begin(), path.end())}});
        }
        auto clips = json::array();
        for (const auto& clip : project.clips) {
            if (!ids.contains(clip.assetId)) throw std::runtime_error("时间轴片段引用了项目中不存在的素材编号。");
            clips.push_back({{"assetId", clip.assetId}, {"sourceIn", clip.sourceIn}, {"sourceOut", clip.sourceOut}});
        }
        const json root = {{"format", ProjectFormat}, {"version", ProjectVersion}, {"assets", std::move(entries)},
            {"timelineFps", TimelineFps}, {"clips", std::move(clips)}};
        const auto bytes = root.dump(2) + '\n';
        if (bytes.size() > MaxProjectBytes) throw std::runtime_error("项目数据超过 4 MiB。");
        ProjectDraft(file).Publish(file, bytes, mode);
    } catch (const json::exception& failure) {
        throw std::runtime_error("生成项目 JSON 失败（JSON 错误 " + std::to_string(failure.id) + "）");
    }
}

EditorProject LoadEditorProject(const std::filesystem::path& file, const std::atomic<bool>& cancel) {
    if (cancel.load()) throw MediaProbeCancelled();
    CheckProjectPath(file);
    ProjectReferences references;
    try { references = ReadReferences(file); }
    catch (const json::parse_error& failure) {
        throw std::runtime_error("项目 JSON 格式无效（字节 " + std::to_string(failure.byte) + "）");
    } catch (const json::exception& failure) {
        throw std::runtime_error("项目 JSON 缺少字段或字段类型有误（JSON 错误 " + std::to_string(failure.id) + "）");
    }
    EditorProject project;
    project.assets.reserve(references.assets.size());
    project.clips = std::move(references.clips);
    for (auto& reference : references.assets)
        project.assets.push_back(InspectEditorAsset(std::move(reference), cancel));
    if (cancel.load()) throw MediaProbeCancelled();
    return project;
}
}
