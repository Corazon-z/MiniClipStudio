// 这个模块处理编辑器中的按钮、素材列表、后台任务和关窗顺序。
#define NOMINMAX
#include "EditorWindow.h"
#include "TimelineStrip.h"
#include "VideoPreviewWindow.h"
#include "../../src/export/TimelinePreview.h"
#include "../../src/persistence/EditorProjectFile.h"
#include "../../src/timeline/ClipHistory.h"
#include "../../src/timeline/TimelineGeometry.h"
#include <commdlg.h>
#include <algorithm>
#include <chrono>
#include <cwchar>
#include <future>
#include <memory>
#include <string_view>
#pragma comment(lib, "Comdlg32.lib")

namespace miniclip {
namespace {
constexpr auto EditorClass = L"MiniClipStudioEditor";
constexpr UINT_PTR EditorTimer = 1;
enum Control { NewProject = 2001, OpenProject, SaveProject, Import, Preview, AssetList, Details, Status,
    SourceIn, SourceOut, AppendClip, ApplyRange, RemoveClip, ClipList, ProjectTime, Locate, Split, Export,
    CancelRender, PlayTimeline, UndoClip, RedoClip, MoveClipUp, MoveClipDown, TrackStrip, TrackZoom, TrackSnap };
enum class Action { Import, Load, Save, Export, PreviewTimeline };
enum class FileChoice { Media, OpenProject, SaveProject, ExportMp4 };
HWND editorWindow = nullptr; // 仅 GUI 线程使用。

struct EditorTaskResult {
    EditorProject project;
    std::shared_ptr<const TimelinePreviewFile> preview;
};

struct EditorWindowData {
    HWND owner = nullptr;
    bool ownedByWindow = false;
    bool dialogOpen = false;
    bool closing = false;
    bool assetsDirty = false;
    EditorProject project;
    ClipHistory history;
    std::filesystem::path projectPath;
    Action action = Action::Import;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::shared_ptr<std::atomic<int64_t>> renderedFrames;
    int64_t lastShownFrames = -1;
    std::future<EditorTaskResult> task;
    std::filesystem::path taskPath;
};

/// 功能：判断任务是否处理整条时间轴；参数：action — 当前动作；返回：导出或作品预览时为 true。
bool RendersTimeline(Action action) { return action == Action::Export || action == Action::PreviewTimeline; }

/// 功能：核对素材和片段的保存状态；参数：data — 当前编辑状态；返回：存在未保存内容时为 true。
bool HasUnsavedChanges(const EditorWindowData& data) {
    return data.assetsDirty || data.history.HasChanges(data.project.clips);
}

// 系统对话框会运行自己的消息循环。这段时间里编辑器暂停接收其他操作和关窗请求。
struct DialogScope {
    /// 功能：登记正在显示对话框；参数：flag — GUI 中的状态；返回：无。
    explicit DialogScope(bool& flag) : open(flag) { open = true; }
    /// 功能：恢复状态；参数：无；返回：无。
    ~DialogScope() { open = false; }
    bool& open;
};

/// 功能：转换 FFmpeg 的 UTF-8 文字；参数：text — 待显示文本；返回：宽字符串。
std::wstring ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int length = static_cast<int>(text.size());
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
    if (!count) return L"无法显示错误文本。";
    std::wstring result(count, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, result.data(), count))
        return L"无法显示错误文本。";
    return result;
}

/// 功能：更新底部提示；参数：window — 窗口；text — 提示；返回：无。
void ShowStatus(HWND window, const std::wstring& text) {
    SetDlgItemTextW(window, Status, text.c_str());
}

/// 功能：从列表的选中行取素材；参数：window — 窗口；data — 当前项目；返回：借用指针或 nullptr。
const EditorAsset* SelectedAsset(HWND window, const EditorWindowData& data) {
    const LRESULT selected = SendDlgItemMessageW(window, AssetList, LB_GETCURSEL, 0, 0);
    if (selected == LB_ERR || static_cast<std::size_t>(selected) >= data.project.assets.size()) return nullptr;
    return &data.project.assets[static_cast<std::size_t>(selected)];
}

/// 功能：判断 FFmpeg 是否识别到动态视频轨；参数：asset — 可能为空的素材指针；返回：有视频时为 true。
bool CanPreview(const EditorAsset* asset) {
    return asset && asset->media && std::any_of(asset->media->streams.begin(), asset->media->streams.end(),
        [](const MediaStreamInfo& stream) { return stream.type == "video" && !stream.attachedPicture; });
}

/// 功能：读取片段列表的选中下标；参数：window、data — 窗口与当前项目；返回：有效下标或空。
std::optional<std::size_t> SelectedClip(HWND window, const EditorWindowData& data) {
    const auto index = static_cast<std::size_t>(SendDlgItemMessageW(window, ClipList, LB_GETCURSEL, 0, 0));
    return index < data.project.clips.size() ? std::optional{index} : std::nullopt;
}

/// 功能：显示时间轴秒数；参数：frame — 作品或素材帧号；返回：三位小数的秒值。
std::wstring SecondsText(int64_t frame) {
    const auto ms = (frame * 1000 + TimelineFps / 2) / TimelineFps;
    return std::to_wstring(ms / 1000) + L"." + std::to_wstring(1000 + ms % 1000).substr(1);
}

/// 功能：将秒数输入转换为时间格；参数：window、id — 窗口和编辑框编号；返回：最近一格。
int64_t ReadTimeField(HWND window, int id) {
    wchar_t input[64]{};
    const int length = GetDlgItemTextW(window, id, input, static_cast<int>(std::size(input)));
    wchar_t* end = nullptr;
    const double seconds = std::wcstod(input, &end);
    if (!length || end == input || *end || length == static_cast<int>(std::size(input)) - 1)
        throw std::runtime_error("请输入完整的秒数，例如 0.5 或 2。");
    return TimelineFrameAtSeconds(seconds);
}

/// 功能：把片段的源入点和出点显示在输入框；参数：window、clip — 窗口与片段；返回：无。
void ShowClipRange(HWND window, const TimelineClip& clip) {
    SetDlgItemTextW(window, SourceIn, SecondsText(clip.sourceIn).c_str());
    SetDlgItemTextW(window, SourceOut, SecondsText(clip.sourceOut).c_str());
}

/// 功能：更新窗口标题及未保存标记；参数：window、data — 窗口与项目；返回：无。
void ShowProjectTitle(HWND window, const EditorWindowData& data) {
    const std::wstring name = data.projectPath.empty() ? L"未命名项目" : data.projectPath.filename().native();
    const auto title = L"MiniClipStudio — 视频编辑器 — " + name + (HasUnsavedChanges(data) ? L" *" : L"");
    SetWindowTextW(window, title.c_str());
}

/// 功能：按项目顺序重画片段列表；参数：window、data、select — 窗口、项目和期望选中的下标；返回：无。
void RenderClips(HWND window, const EditorWindowData& data, std::size_t select = 0) {
    SendDlgItemMessageW(window, ClipList, LB_RESETCONTENT, 0, 0);
    std::vector<TimelineStripClipInfo> stripInfo;
    stripInfo.reserve(data.project.clips.size());
    int64_t position = 0;
    for (const auto& clip : data.project.clips) {
        const auto* asset = FindEditorAsset(data.project, clip.assetId);
        const auto end = position + clip.sourceOut - clip.sourceIn;
        auto label = std::to_wstring(stripInfo.size() + 1) + L". ";
        if (asset) label += asset->reference.path.filename().native();
        if (!CanPreview(asset)) label += L" [不可用]";
        stripInfo.push_back({std::move(label), CanPreview(asset) ? EditorVideoLength(*asset) : std::nullopt});
        auto row = SecondsText(position) + L" - " + SecondsText(end) + L" 秒    #" + std::to_wstring(clip.assetId);
        if (asset) row += L"  " + asset->reference.path.filename().native();
        row += L"    源 " + SecondsText(clip.sourceIn) + L" - " + SecondsText(clip.sourceOut);
        if (!CanPreview(asset)) row += L"  [不可用]";
        if (SendDlgItemMessageW(window, ClipList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str())) < 0)
            throw std::runtime_error("无法更新片段列表。");
        position = end;
    }
    if (!data.project.clips.empty()) {
        select = (std::min)(select, data.project.clips.size() - 1);
        SendDlgItemMessageW(window, ClipList, LB_SETCURSEL, select, 0);
        ShowClipRange(window, data.project.clips[select]);
    }
    SetTimelineStripModel(GetDlgItem(window, TrackStrip), data.project.clips, std::move(stripInfo), SelectedClip(window, data));
}

/// 功能：根据任务和选择更新按钮；参数：window — 窗口；data — 当前状态；返回：无。
void UpdateControls(HWND window, const EditorWindowData& data) {
    const bool idle = !data.task.valid() && !data.closing && !IsVideoPreviewWindowOpen();
    for (const int id : {NewProject, OpenProject, SaveProject, Import}) EnableWindow(GetDlgItem(window, id), idle);
    EnableWindow(GetDlgItem(window, Preview), idle && CanPreview(SelectedAsset(window, data)));
    EnableWindow(GetDlgItem(window, AppendClip), idle && CanPreview(SelectedAsset(window, data)));
    const auto selected = SelectedClip(window, data);
    for (const int id : {ApplyRange, RemoveClip}) EnableWindow(GetDlgItem(window, id), idle && selected.has_value());
    EnableWindow(GetDlgItem(window, MoveClipUp), idle && selected && *selected > 0);
    EnableWindow(GetDlgItem(window, MoveClipDown), idle && selected && *selected + 1 < data.project.clips.size());
    EnableWindow(GetDlgItem(window, UndoClip), idle && data.history.CanUndo());
    EnableWindow(GetDlgItem(window, RedoClip), idle && data.history.CanRedo());
    for (const int id : {Locate, Split, Export, PlayTimeline})
        EnableWindow(GetDlgItem(window, id), idle && !data.project.clips.empty());
    for (const int id : {TrackStrip, TrackZoom, TrackSnap}) EnableWindow(GetDlgItem(window, id), idle);
    EnableWindow(GetDlgItem(window, CancelRender), data.task.valid() && RendersTimeline(data.action) &&
        !data.closing && !data.cancel->load());
}

/// 功能：显示所选素材的完整详情或失败原因；参数：window — 窗口；data — 当前项目；返回：无。
void ShowDetails(HWND window, const EditorWindowData& data) {
    const auto* asset = SelectedAsset(window, data);
    std::wstring text = L"导入素材后，点击左侧列表查看时长和轨道信息。";
    if (asset) {
        text = L"素材编号 " + std::to_wstring(asset->reference.id) + L"\r\n";
        if (asset->media) {
            const auto report = ToWide(FormatMediaInfo(*asset->media));
            for (const auto c : report) {
                if (c == L'\n') text += L'\r';
                text += c;
            }
        } else {
            text += asset->reference.path.native() + L"\r\n\r\n" + ToWide(asset->error);
        }
    }
    SetDlgItemTextW(window, Details, text.c_str());
    UpdateControls(window, data);
}

/// 功能：显示项目名和素材清单；参数：window — 窗口；data — 项目；返回：无。
void RenderProject(HWND window, const EditorWindowData& data) {
    ShowProjectTitle(window, data);
    SendDlgItemMessageW(window, AssetList, LB_RESETCONTENT, 0, 0);
    for (const auto& asset : data.project.assets) {
        std::wstring row = L"#" + std::to_wstring(asset.reference.id) + L"  " + asset.reference.path.filename().native();
        if (asset.availability == AssetAvailability::Missing) row += L"  [缺失]";
        else if (asset.availability == AssetAvailability::Unreadable) row += L"  [无法读取]";
        const auto added = SendDlgItemMessageW(window, AssetList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        if (added < 0) throw std::runtime_error("无法更新素材列表。");
    }
    if (!data.project.assets.empty()) SendDlgItemMessageW(window, AssetList, LB_SETCURSEL, 0, 0);
    RenderClips(window, data);
    ShowDetails(window, data);
}

/// 功能：打开系统文件对话框并读取绝对路径；参数：window、data、choice — 窗口、状态、选择类型；返回：选中路径，取消时为空。
std::vector<std::filesystem::path> ChooseFiles(HWND window, EditorWindowData& data, FileChoice choice) {
    const DialogScope dialog(data.dialogOpen);
    const bool media = choice == FileChoice::Media;
    const bool exporting = choice == FileChoice::ExportMp4;
    const bool saving = choice == FileChoice::SaveProject || exporting;
    std::vector<wchar_t> names(65536, L'\0');
    if (choice == FileChoice::SaveProject && !data.projectPath.empty()) {
        const auto name = data.projectPath.filename().native();
        std::copy(name.begin(), name.end(), names.begin());
    }
    OPENFILENAMEW options{};
    options.lStructSize = sizeof(options);
    options.hwndOwner = window;
    options.lpstrFile = names.data();
    options.nMaxFile = static_cast<DWORD>(names.size());
    options.lpstrFilter = media ? L"常用音视频\0*.mp4;*.mov;*.mkv;*.avi;*.wav;*.mp3;*.m4a;*.flac;*.webm\0所有文件\0*.*\0"
        : (exporting ? L"MP4 视频\0*.mp4\0" : L"MiniClipStudio 项目\0*.mcsproj\0");
    const auto projectFolder = data.projectPath.parent_path();
    options.lpstrInitialDir = !media && !projectFolder.empty() ? projectFolder.c_str() : nullptr;
    options.lpstrTitle = media ? L"导入素材（按 Ctrl 可多选）" :
        (exporting ? L"导出时间轴为 MP4" : (saving ? L"保存项目" : L"打开项目"));
    options.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_DONTADDTORECENT;
    options.Flags |= saving ? OFN_NOTESTFILECREATE : OFN_FILEMUSTEXIST;
    if (media) options.Flags |= OFN_ALLOWMULTISELECT;
    const BOOL chosen = saving ? GetSaveFileNameW(&options) : GetOpenFileNameW(&options);
    if (!chosen) {
        const DWORD error = CommDlgExtendedError();
        if (error == FNERR_BUFFERTOOSMALL) throw std::runtime_error("本次选择的素材过多，请分批导入。");
        if (error) throw std::runtime_error("文件对话框失败（错误 " + std::to_string(error) + "）");
        return {};
    }
    std::filesystem::path first(names.data());
    if (exporting && !first.has_extension()) first += L".mp4";
    // 单选直接得到完整路径；多选时第一个字符串是目录，后续是文件名，空字符串表示结束。
    if (!media || options.nFileOffset <= first.native().size()) return {first};
    const auto* next = names.data() + options.nFileOffset;
    std::vector<std::filesystem::path> paths;
    while (*next) {
        const std::wstring_view filename(next);
        paths.push_back(first / filename);
        next += filename.size() + 1;
    }
    return paths;
}

/// 功能：补齐项目后缀并确认覆盖；参数：window、data、path — 窗口、状态和待补齐的路径；返回：策略或取消。
std::optional<ProjectSaveMode> ConfirmSaveTarget(HWND window, EditorWindowData& data, std::filesystem::path& path) {
    if (!path.has_extension()) path += L".mcsproj";
    if (_wcsicmp(path.extension().c_str(), L".mcsproj") != 0)
        throw std::runtime_error("请选择扩展名为 .mcsproj 的项目文件。");
    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    if (error) throw std::runtime_error("无法检查项目保存路径。");
    if (!exists) return ProjectSaveMode::CreateNew;
    const DialogScope dialog(data.dialogOpen);
    return MessageBoxW(window, (L"要替换这个项目吗？\r\n" + path.native()).c_str(),
        L"保存项目", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) == IDYES
        ? std::optional{ProjectSaveMode::ReplaceExisting} : std::nullopt;
}

/// 功能：询问是否放弃未保存的清单；参数：window — 窗口；data — 保存状态；返回：同意时为 true。
bool ConfirmDiscard(HWND window, EditorWindowData& data) {
    if (!HasUnsavedChanges(data)) return true;
    const DialogScope dialog(data.dialogOpen);
    return MessageBoxW(window, L"当前项目有未保存的更改。要放弃这些更改吗？",
        L"MiniClipStudio", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) == IDYES;
}

/// 功能：启动后台任务；参数：window、data、action、paths、saveMode — 窗口、状态、动作、路径和覆盖策略；返回：无。
void StartTask(HWND window, EditorWindowData& data, Action action, std::vector<std::filesystem::path> paths,
               ProjectSaveMode saveMode = ProjectSaveMode::CreateNew) {
    data.action = action;
    data.taskPath = paths.empty() ? std::filesystem::path{} : paths.front();
    data.cancel = std::make_shared<std::atomic<bool>>(false);
    data.renderedFrames.reset();
    data.lastShownFrames = -1;
    if (RendersTimeline(action)) data.renderedFrames = std::make_shared<std::atomic<int64_t>>(0);
    // worker 只持有路径、值快照和取消标志。它既不借用窗口控件，也不接触 GUI 的项目对象。
    auto snapshot = action == Action::Load ? EditorProject{} : data.project;
    data.task = std::async(std::launch::async,
        [action, paths = std::move(paths), snapshot = std::move(snapshot), cancel = data.cancel,
         renderedFrames = data.renderedFrames, saveMode]() mutable -> EditorTaskResult {
        if (action == Action::Import) return {ImportEditorAssets(std::move(snapshot), paths, *cancel), {}};
        if (action == Action::Load) return {LoadEditorProject(paths.front(), *cancel), {}};
        if (action == Action::Save) {
            SaveEditorProject(paths.front(), snapshot, saveMode);
            return {};
        }
        const auto report = [&](int64_t frames) { renderedFrames->store(frames, std::memory_order_relaxed); };
        if (action == Action::PreviewTimeline)
            return {{}, RenderTimelinePreview(snapshot, std::filesystem::temp_directory_path(), cancel.get(), report)};
        ExportTimelineMp4(snapshot, paths.front(), cancel.get(), report);
        return {};
    });
    UpdateControls(window, data);
    if (action == Action::PreviewTimeline) ShowStatus(window, L"正在生成作品预览，完成后从开头播放…");
    else if (action == Action::Export) ShowStatus(window, L"正在准备导出…");
    else ShowStatus(window, action == Action::Save ? L"正在保存项目…" : L"正在读取素材信息…");
}

/// 功能：应用成功的后台结果；参数：window、data、result — 当前窗口、状态与项目快照；返回：无。
void AcceptTaskResult(HWND window, EditorWindowData& data, EditorTaskResult result) {
    if (data.action == Action::PreviewTimeline) {
        if (data.cancel->load()) throw TranscodeCancelled();
        OpenTimelinePreviewWindow(window, std::move(result.preview));
        ShowStatus(window, L"已生成作品预览，关闭播放窗口可继续编辑。");
        return;
    }
    if (data.action == Action::Export) {
        ShowStatus(window, L"已导出 MP4：" + data.taskPath.native());
        return;
    }
    const auto oldCount = data.project.assets.size();
    if (data.action != Action::Save) data.project = std::move(result.project);
    if (data.action != Action::Import) {
        data.projectPath = std::move(data.taskPath);
        if (data.action == Action::Load) data.history = {};
        data.history.MarkSaved(data.project.clips);
        data.assetsDirty = false;
    } else if (data.project.assets.size() != oldCount) data.assetsDirty = true;
    RenderProject(window, data);
    if (data.action == Action::Load) SetDlgItemTextW(window, ProjectTime, L"0");
    if (data.action == Action::Import) {
        const auto added = data.project.assets.size() - oldCount;
        ShowStatus(window, added ? L"已导入 " + std::to_wstring(added) + L" 个新素材。" : L"所选素材已在项目中。");
    } else if (data.action == Action::Save) {
        ShowStatus(window, L"项目已保存。源媒体留在原处。");
    } else {
        const auto unavailable = std::count_if(data.project.assets.begin(), data.project.assets.end(),
            [](const EditorAsset& a) { return a.availability != AssetAvailability::Ready; });
        ShowStatus(window, L"项目已打开，共 " + std::to_wstring(data.project.assets.size()) +
            L" 个素材，" + std::to_wstring(unavailable) + L" 个不可用，" +
            std::to_wstring(data.project.clips.size()) + L" 个片段。");
    }
}

/// 功能：接收完成的任务结果并更新 GUI；参数：window — 窗口；data — 含 future 的状态；返回：无。
void PollEditor(HWND window, EditorWindowData& data) {
    if (data.dialogOpen) return;
    if (data.task.valid() && data.task.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        try {
            auto result = data.task.get();
            if (!data.closing) AcceptTaskResult(window, data, std::move(result));
        } catch (const TranscodeCancelled&) {
            if (!data.closing) ShowStatus(window, data.action == Action::PreviewTimeline
                ? L"已取消生成作品预览。" : L"导出已取消。未生成成品。");
        } catch (const std::exception& failure) {
            if (!data.closing) ShowStatus(window, L"操作失败：" + ToWide(failure.what()));
        }
        data.cancel.reset();
        data.renderedFrames.reset();
    } else if (data.renderedFrames && data.task.valid() && !data.cancel->load()) {
        const auto frames = data.renderedFrames->load(std::memory_order_relaxed);
        if (frames != data.lastShownFrames && frames > 0) {
            data.lastShownFrames = frames;
            const auto* stage = data.action == Action::PreviewTimeline ? L"正在生成预览，已处理画面 " : L"正在导出，已处理画面 ";
            ShowStatus(window, stage + SecondsText(frames) + L" / " +
                SecondsText(TimelineLength(data.project.clips)) + L" 秒。正在处理画面与声音…");
        }
    }
    if (data.closing && !data.task.valid() && !IsVideoPreviewWindowOpen()) DestroyWindow(window);
    else UpdateControls(window, data);
}

/// 功能：确认关窗意图并停止后台读取和预览；参数：window、data — 窗口和状态；返回：接受时为 true。
bool BeginClose(HWND window, EditorWindowData& data) {
    if (data.closing) return true;
    if (data.dialogOpen) return false;
    if (data.task.valid() && data.action == Action::Save) {
        ShowStatus(window, L"正在保存项目，保存完成后可关闭窗口。");
        return false;
    }
    if (!ConfirmDiscard(window, data)) return false;
    RequestVideoPreviewClose();
    data.closing = true;
    if (data.cancel) data.cancel->store(true);
    ShowStatus(window, L"正在结束编辑器任务…");
    PollEditor(window, data);
    return true;
}

/// 功能：建立窗口控件和轮询定时器；参数：window — 编辑器窗口；返回：创建成功时为 true。
bool CreateControls(HWND window) {
    const auto add = [window](int id, const wchar_t* type, const wchar_t* caption, DWORD style,
                              int x, int y, int width, int height) {
        HWND control = CreateWindowW(type, caption, WS_CHILD | WS_VISIBLE | style, x, y, width, height,
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        if (control) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        return control != nullptr;
    };
    const bool created = add(NewProject, L"BUTTON", L"新建项目", WS_TABSTOP, 12, 12, 112, 30) &&
        add(OpenProject, L"BUTTON", L"打开项目…", WS_TABSTOP, 132, 12, 112, 30) &&
        add(SaveProject, L"BUTTON", L"保存项目…", WS_TABSTOP, 252, 12, 112, 30) &&
        add(Import, L"BUTTON", L"导入素材…", WS_TABSTOP, 372, 12, 112, 30) &&
        add(Preview, L"BUTTON", L"预览所选视频", WS_TABSTOP, 492, 12, 125, 30) &&
        add(UndoClip, L"BUTTON", L"撤销", WS_TABSTOP, 627, 12, 79, 30) &&
        add(RedoClip, L"BUTTON", L"重做", WS_TABSTOP, 716, 12, 79, 30) &&
        add(AssetList, L"LISTBOX", L"", WS_TABSTOP | WS_BORDER | WS_VSCROLL | WS_HSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            12, 54, 265, 186) &&
        add(Details, L"EDIT", L"", WS_TABSTOP | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            287, 54, 557, 186) &&
        add(0, L"STATIC", L"单轨片段（30 fps）", 0, 12, 246, 180, 20) &&
        add(0, L"STATIC", L"横轴缩放", 0, 480, 246, 72, 20) &&
        add(TrackZoom, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, 555, 242, 127, 128) &&
        add(TrackSnap, L"BUTTON", L"吸附到切点", WS_TABSTOP | BS_AUTOCHECKBOX, 698, 242, 135, 23) &&
        add(0, L"STATIC", L"源入点（秒）", 0, 12, 276, 85, 22) &&
        add(SourceIn, L"EDIT", L"0", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 102, 271, 60, 25) &&
        add(0, L"STATIC", L"源出点（秒）", 0, 173, 276, 85, 22) &&
        add(SourceOut, L"EDIT", L"1", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 263, 271, 60, 25) &&
        add(AppendClip, L"BUTTON", L"加入时间轴尾部", WS_TABSTOP, 337, 269, 126, 29) &&
        add(ApplyRange, L"BUTTON", L"更新选中片段", WS_TABSTOP, 474, 269, 119, 29) &&
        add(RemoveClip, L"BUTTON", L"删除选中片段", WS_TABSTOP, 604, 269, 119, 29) &&
        add(MoveClipUp, L"BUTTON", L"上移", WS_TABSTOP, 731, 269, 53, 29) &&
        add(MoveClipDown, L"BUTTON", L"下移", WS_TABSTOP, 791, 269, 53, 29) &&
        CreateTimelineStrip(window, TrackStrip, {12, 306, 844, 409}) &&
        add(ClipList, L"LISTBOX", L"", WS_TABSTOP | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            12, 416, 832, 69) &&
        add(0, L"STATIC", L"作品位置（秒）", 0, 12, 499, 100, 22) &&
        add(ProjectTime, L"EDIT", L"0", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 122, 494, 62, 25) &&
        add(Locate, L"BUTTON", L"定位预览", WS_TABSTOP, 196, 492, 101, 29) &&
        add(Split, L"BUTTON", L"在此分割", WS_TABSTOP, 308, 492, 101, 29) &&
        add(Export, L"BUTTON", L"导出 MP4…", WS_TABSTOP, 420, 492, 106, 29) &&
        add(PlayTimeline, L"BUTTON", L"播放作品", WS_TABSTOP, 537, 492, 101, 29) &&
        add(CancelRender, L"BUTTON", L"取消生成", WS_TABSTOP, 648, 492, 101, 29) &&
        add(Status, L"EDIT", L"", WS_TABSTOP | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            12, 532, 832, 48);
    if (!created) return false;
    for (const auto* label : {L"适合窗口", L"2×", L"4×", L"8×"})
        if (SendDlgItemMessageW(window, TrackZoom, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label)) < 0) return false;
    SendDlgItemMessageW(window, TrackZoom, CB_SETCURSEL, 0, 0);
    CheckDlgButton(window, TrackSnap, BST_CHECKED);
    return SetTimer(window, EditorTimer, 50, nullptr) != 0;
}

/// 功能：把源入出点校验为一段素材；参数：window、asset — 输入框所在窗口与借用的素材；返回：合法片段。
TimelineClip ClipFromFields(HWND window, const EditorAsset* asset) {
    if (!CanPreview(asset)) throw std::runtime_error("请选择一份可用的视频素材。");
    const auto in = ReadTimeField(window, SourceIn);
    const auto out = ReadTimeField(window, SourceOut);
    const auto length = EditorVideoLength(*asset);
    if (!length || out > *length) throw std::runtime_error("出点超出视频时长，或此素材的时长未知。");
    if (out <= in) throw std::runtime_error("出点应比入点至少晚一帧（约 0.033 秒）。");
    return {asset->reference.id, in, out};
}

/// 功能：刷新已改变的片段清单；参数：window、data、select、message — 窗口、工程、选中行和反馈；返回：无。
void RefreshEditedClips(HWND window, const EditorWindowData& data, std::size_t select, const wchar_t* message) {
    ShowProjectTitle(window, data);
    RenderClips(window, data, select);
    UpdateControls(window, data);
    ShowStatus(window, std::wstring(message) + L"。作品长度 " + SecondsText(TimelineLength(data.project.clips)) + L" 秒。");
}

/// 功能：将可撤销的编辑写入工程；参数：window、data、clips、select — 窗口、状态、新清单和选中行；返回：无。
void CommitClips(HWND window, EditorWindowData& data, std::vector<TimelineClip> clips, std::size_t select) {
    if (data.history.Apply(data.project.clips, std::move(clips)))
        RefreshEditedClips(window, data, select, L"时间轴已更新");
    else ShowStatus(window, L"片段没有变化。");
}

/// 功能：将拖边位移应用到工程并记入历史；参数：窗口、状态、片段下标、边及格差；返回：无。
void CommitTrim(HWND window, EditorWindowData& data, std::size_t index, TimelineTrimEdge edge, int64_t delta) {
    const auto& clip = data.project.clips[index];
    const auto* asset = FindEditorAsset(data.project, clip.assetId);
    const auto sourceLength = CanPreview(asset) ? EditorVideoLength(*asset) : std::nullopt;
    if (!sourceLength) return;
    const auto maxClipLength = MaxTimelineFrames - TimelineLength(data.project.clips) + clip.sourceOut - clip.sourceIn;
    if (const auto trimmed = TrimTimelineClip(clip, edge, delta, *sourceLength, maxClipLength)) {
        auto clips = data.project.clips;
        clips[index] = *trimmed;
        CommitClips(window, data, std::move(clips), index);
    }
}

/// 功能：接收图形时间轴的定位、选择、调序及裁剪；参数：window、data、message、wParam、lParam — 父窗口和子控件消息；返回：无。
void HandleStripMessage(HWND window, EditorWindowData& data, UINT message, WPARAM wParam, LPARAM lParam) {
    if (data.closing || data.task.valid() || data.dialogOpen || IsVideoPreviewWindowOpen()) return;
    if (message == TimelinePositionMessage) {
        SetDlgItemTextW(window, ProjectTime, SecondsText(static_cast<int64_t>(wParam)).c_str());
        return;
    }
    const auto index = static_cast<std::size_t>(wParam);
    if (index >= data.project.clips.size()) return;
    if (message == TimelineSelectMessage) {
        SendDlgItemMessageW(window, ClipList, LB_SETCURSEL, index, 0);
        ShowClipRange(window, data.project.clips[index]);
        SetTimelineStripSelection(GetDlgItem(window, TrackStrip), index);
        UpdateControls(window, data);
    } else if (message == TimelineMoveMessage) {
        auto clips = data.project.clips;
        if (const auto target = MoveTimelineClip(clips, index, static_cast<std::size_t>(lParam)))
            CommitClips(window, data, std::move(clips), *target);
    } else {
        const auto edge = message == TimelineTrimInMessage ? TimelineTrimEdge::In : TimelineTrimEdge::Out;
        CommitTrim(window, data, index, edge, static_cast<int64_t>(lParam));
    }
}

/// 功能：处理按钮与列表操作；参数：window、data、command — 窗口、状态和控件通知；返回：无。
void HandleCommand(HWND window, EditorWindowData& data, WPARAM command) {
    if (data.dialogOpen || data.closing) return;
    const auto id = LOWORD(command);
    const auto notice = HIWORD(command);
    if (id == ProjectTime && notice == EN_CHANGE) {
        // 输入一半的数字先留在输入框，真正执行定位或分割时才显示输入错误。
        try { SetTimelineStripPlayhead(GetDlgItem(window, TrackStrip), ReadTimeField(window, ProjectTime)); }
        catch (const std::runtime_error&) {}
        return;
    }
    if ((id == TrackZoom && notice == CBN_SELCHANGE) || (id == TrackSnap && notice == BN_CLICKED)) {
        const auto option = SendDlgItemMessageW(window, TrackZoom, CB_GETCURSEL, 0, 0);
        if (option >= 0 && option <= 3)
            SetTimelineStripOptions(GetDlgItem(window, TrackStrip), 1 << option, IsDlgButtonChecked(window, TrackSnap) == BST_CHECKED);
        return;
    }
    if (id == AssetList && HIWORD(command) == LBN_SELCHANGE) { ShowDetails(window, data); return; }
    if (id == ClipList && HIWORD(command) == LBN_SELCHANGE) {
        const auto index = SelectedClip(window, data);
        if (index) ShowClipRange(window, data.project.clips[*index]);
        SetTimelineStripSelection(GetDlgItem(window, TrackStrip), index);
        UpdateControls(window, data);
        return;
    }
    if (id == CancelRender && HIWORD(command) == BN_CLICKED && data.task.valid() && RendersTimeline(data.action)) {
        data.cancel->store(true);
        ShowStatus(window, L"正在取消生成…");
        UpdateControls(window, data);
        return;
    }
    if (HIWORD(command) != BN_CLICKED || data.task.valid() || IsVideoPreviewWindowOpen()) return;
    switch (id) {
    case NewProject:
        if (ConfirmDiscard(window, data)) {
            data.project = {};
            data.projectPath.clear();
            data.assetsDirty = false;
            data.history = {};
            RenderProject(window, data);
            SetDlgItemTextW(window, ProjectTime, L"0");
            ShowStatus(window, L"已新建空项目。");
        }
        break;
    case Import:
        if (auto paths = ChooseFiles(window, data, FileChoice::Media); !paths.empty())
            StartTask(window, data, Action::Import, std::move(paths));
        break;
    case OpenProject:
        if (!ConfirmDiscard(window, data)) break;
        if (auto paths = ChooseFiles(window, data, FileChoice::OpenProject); !paths.empty())
            StartTask(window, data, Action::Load, std::move(paths));
        break;
    case SaveProject:
        if (auto paths = ChooseFiles(window, data, FileChoice::SaveProject); !paths.empty()) {
            if (const auto mode = ConfirmSaveTarget(window, data, paths.front()))
                StartTask(window, data, Action::Save, std::move(paths), *mode);
        }
        break;
    case Preview:
        if (const auto* asset = SelectedAsset(window, data); CanPreview(asset))
            OpenVideoPreviewWindow(window, asset->reference.path.native());
        break;
    case UndoClip:
    case RedoClip: {
        const auto select = SelectedClip(window, data).value_or(0);
        const bool undoing = id == UndoClip;
        const bool changed = undoing ? data.history.Undo(data.project.clips) : data.history.Redo(data.project.clips);
        if (changed) RefreshEditedClips(window, data, select, undoing ? L"已撤销片段编辑" : L"已重做片段编辑");
        break;
    }
    case MoveClipUp:
    case MoveClipDown:
        if (const auto index = SelectedClip(window, data)) {
            const bool up = id == MoveClipUp;
            if ((up && *index > 0) || (!up && *index + 1 < data.project.clips.size())) {
                auto clips = data.project.clips;
                const auto target = up ? *index - 1 : *index + 1;
                std::swap(clips[*index], clips[target]);
                CommitClips(window, data, std::move(clips), target);
            }
        }
        break;
    case AppendClip: {
        auto clips = data.project.clips;
        const auto index = clips.size();
        clips.push_back(ClipFromFields(window, SelectedAsset(window, data)));
        CommitClips(window, data, std::move(clips), index);
        break;
    }
    case ApplyRange:
    case RemoveClip:
        if (const auto index = SelectedClip(window, data)) {
            auto clips = data.project.clips;
            if (id == ApplyRange) clips[*index] = ClipFromFields(window, FindEditorAsset(data.project, clips[*index].assetId));
            else clips.erase(clips.begin() + *index);
            CommitClips(window, data, std::move(clips), *index);
        }
        break;
    case Split: {
        auto clips = data.project.clips;
        const auto select = SplitTimelineClip(clips, ReadTimeField(window, ProjectTime));
        CommitClips(window, data, std::move(clips), select);
        break;
    }
    case Locate: {
        const auto position = ResolveTimelineFrame(data.project.clips, ReadTimeField(window, ProjectTime));
        if (!position) throw std::runtime_error("作品位置超出片段范围。");
        const auto* asset = FindEditorAsset(data.project, data.project.clips[position->clipIndex].assetId);
        if (!CanPreview(asset)) throw std::runtime_error("当前位置的素材不可用。");
        OpenVideoPreviewWindow(window, asset->reference.path.native(), position->sourceFrame / double(TimelineFps));
        ShowStatus(window, L"已定位第 " + std::to_wstring(position->clipIndex + 1) +
            L" 段的源位置 " + SecondsText(position->sourceFrame) + L" 秒。");
        break;
    }
    case Export:
        if (auto paths = ChooseFiles(window, data, FileChoice::ExportMp4); !paths.empty())
            StartTask(window, data, Action::Export, std::move(paths));
        break;
    case PlayTimeline:
        StartTask(window, data, Action::PreviewTimeline, {});
        break;
    }
}

/// 功能：处理编辑器窗口消息；参数：window、message、wParam、lParam — Win32 消息参数；返回：处理结果。
LRESULT CALLBACK EditorWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
        return TRUE;
    }
    auto* data = reinterpret_cast<EditorWindowData*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!data) return DefWindowProcW(window, message, wParam, lParam);
    try {
        switch (message) {
        case WM_CREATE:
            if (!CreateControls(window)) return -1;
            RenderProject(window, *data);
            return 0;
        case WM_COMMAND: HandleCommand(window, *data, wParam); return 0;
        case TimelineSelectMessage:
        case TimelinePositionMessage:
        case TimelineMoveMessage:
        case TimelineTrimInMessage:
        case TimelineTrimOutMessage:
            HandleStripMessage(window, *data, message, wParam, lParam);
            return 0;
        case WM_TIMER: if (wParam == EditorTimer) PollEditor(window, *data); return 0;
        case WM_CLOSE: return BeginClose(window, *data);
        case WM_DESTROY:
            KillTimer(window, EditorTimer);
            if (data->cancel) data->cancel->store(true);
            if (editorWindow == window) {
                editorWindow = nullptr;
                if (IsWindow(data->owner)) {
                    EnableWindow(data->owner, TRUE);
                    SetForegroundWindow(data->owner);
                }
            }
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            if (data->ownedByWindow) delete data;
            return DefWindowProcW(window, message, wParam, lParam);
        default: return DefWindowProcW(window, message, wParam, lParam);
        }
    } catch (const std::exception& failure) {
        ShowStatus(window, L"操作失败：" + ToWide(failure.what()));
        return message == WM_CREATE ? -1 : 0;
    }
}
}

void OpenEditorWindow(HWND owner) {
    if (IsEditorWindowOpen()) { SetForegroundWindow(editorWindow); return; }
    WNDCLASSW type{};
    type.lpfnWndProc = EditorWindowProc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = EditorClass;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("注册编辑器窗口失败。");
    auto data = std::make_unique<EditorWindowData>();
    data->owner = owner;
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, type.lpszClassName, L"MiniClipStudio — 视频编辑器",
        WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 875, 625,
        owner, nullptr, type.hInstance, data.get());
    if (!window) throw std::runtime_error("创建编辑器窗口失败。");
    data->ownedByWindow = true;
    data.release();
    editorWindow = window;
    EnableWindow(owner, FALSE);
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
}

bool IsEditorWindowOpen() { return editorWindow && IsWindow(editorWindow); }

bool RequestEditorClose() { return !IsEditorWindowOpen() || SendMessageW(editorWindow, WM_CLOSE, 0, 0) != 0; }

bool ProcessEditorMessage(MSG& message) {
    return IsEditorWindowOpen() && IsWindowEnabled(editorWindow) && IsDialogMessageW(editorWindow, &message);
}
}
