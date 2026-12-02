// 这个模块把文件路径转成有稳定编号的素材，并保存 S01 探测得到的普通 C++ 数据。
#include "EditorProject.h"
#include "../media/ffmpeg/FfmpegSupport.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <string_view>

namespace miniclip {
const EditorAsset* FindEditorAsset(const EditorProject& project, uint32_t id) {
    const auto match = std::find_if(project.assets.begin(), project.assets.end(),
        [id](const EditorAsset& asset) { return asset.reference.id == id; });
    return match == project.assets.end() ? nullptr : &*match;
}

std::optional<int64_t> EditorVideoLength(const EditorAsset& asset) {
    if (!asset.media) return std::nullopt;
    for (const auto& stream : asset.media->streams) {
        if (stream.type != "video" || stream.attachedPicture) continue;
        const auto length = stream.durationSeconds ? stream.durationSeconds : asset.media->durationSeconds;
        if (!length || !std::isfinite(*length) || *length <= 0) return std::nullopt;
        return static_cast<int64_t>(std::floor((std::min)(*length * TimelineFps + 1e-7, double(MaxTimelineFrames))));
    }
    return std::nullopt;
}

bool IsEditorFilePath(const std::filesystem::path& path) {
    const std::wstring_view text = path.native();
    const auto windowsPath = std::filesystem::path(path).make_preferred();
    const std::wstring_view native = windowsPath.native();
    return path.is_absolute() && path.has_filename() && text.size() <= 4096 &&
        !native.starts_with(L"\\\\?\\") && !native.starts_with(L"\\\\.\\") &&
        std::none_of(text.begin(), text.end(), [](wchar_t c) { return c < L' '; });
}

bool SameEditorFile(const std::filesystem::path& left, const std::filesystem::path& right) {
    if (left == right) return true;
    std::error_code error;
    return std::filesystem::equivalent(left, right, error) && !error;
}

EditorAsset InspectEditorAsset(AssetReference reference, const std::atomic<bool>& cancel) {
    if (cancel.load()) throw MediaProbeCancelled();
    EditorAsset asset{std::move(reference)};
    std::error_code error;
    const auto status = std::filesystem::status(asset.reference.path, error);
    if (status.type() == std::filesystem::file_type::not_found) {
        asset.availability = AssetAvailability::Missing;
        asset.error = "找不到源文件。文件可能已被移动、改名或删除。";
    } else if (error || !std::filesystem::is_regular_file(status)) {
        asset.error = "源路径无法访问，或没有指向普通文件。";
    } else {
        try {
            auto media = ProbeMediaFile(asset.reference.path.native(), &cancel);
            const auto usable = [](const MediaStreamInfo& stream) {
                return stream.type == "audio" || (stream.type == "video" && !stream.attachedPicture);
            };
            if (std::none_of(media.streams.begin(), media.streams.end(), usable))
                asset.error = "没有可用的音轨或动态视频轨。";
            else {
                asset.media = std::move(media);
                asset.availability = AssetAvailability::Ready;
            }
        } catch (const MediaProbeCancelled&) { throw; }
        catch (const std::runtime_error& failure) { asset.error = failure.what(); }
    }
    if (cancel.load()) throw MediaProbeCancelled();
    return asset;
}

EditorProject ImportEditorAssets(EditorProject project, const std::vector<std::filesystem::path>& paths,
                                 const std::atomic<bool>& cancel) {
    uint32_t lastId = 0;
    for (const auto& asset : project.assets) lastId = (std::max)(lastId, asset.reference.id);
    for (const auto& selected : paths) {
        if (cancel.load()) throw MediaProbeCancelled();
        const auto path = std::filesystem::absolute(selected).lexically_normal().make_preferred();
        if (!IsEditorFilePath(path)) throw std::runtime_error("素材路径无效或过长。");
        const auto sameFile = [&](const EditorAsset& asset) { return SameEditorFile(path, asset.reference.path); };
        if (std::any_of(project.assets.begin(), project.assets.end(), sameFile)) continue;
        if (project.assets.size() >= MaxEditorAssets) throw std::runtime_error("项目最多可保存 256 个素材。");
        if (lastId == (std::numeric_limits<uint32_t>::max)()) throw std::runtime_error("项目的素材编号已用尽。");
        auto asset = InspectEditorAsset({++lastId, path}, cancel);
        if (asset.availability != AssetAvailability::Ready)
            throw std::runtime_error(Utf8(path.native()) + "：" + asset.error);
        project.assets.push_back(std::move(asset));
    }
    if (cancel.load()) throw MediaProbeCancelled();
    return project;
}
}
