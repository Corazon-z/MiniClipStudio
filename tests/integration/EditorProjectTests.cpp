// 这个测试覆盖导入去重、UTF-8 项目重开、缺失引用和失败时的文件保护。
#include "EditorProjectTests.h"
#include "PreviewFixtures.h"
#include "TranscodeTests.h"
#include "../../src/export/TimelineExport.h"
#include "../../src/export/TimelinePreview.h"
#include "../../src/timeline/ClipHistory.h"
#include "../../src/timeline/TimelineGeometry.h"
#include "../../apps/desktop/TimelineStrip.h"
#include "../../src/persistence/EditorProjectFile.h"
#include <Windows.h>
#include <fstream>
#include <iostream>
#include <iterator>

namespace {
using namespace miniclip;

/// 功能：检查测试条件；参数：condition — 条件；message — 失败原因；返回：失败时抛异常。
void Expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

/// 功能：检查操作被拒绝；参数：operation — 操作；message — 没有拒绝时的报错；返回：无。
void ExpectRejected(auto operation, const char* message) {
    try { operation(); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error(message);
}

/// 功能：读取测试文件原始字节；参数：file — 文件路径；返回：字节串。
std::string ReadBytes(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    Expect(static_cast<bool>(input), "Could not read fixture bytes");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

/// 功能：写入测试文件；参数：file — 路径；text — 内容；返回：失败时抛异常。
void WriteText(const std::filesystem::path& file, const std::string& text) {
    std::ofstream output(file, std::ios::binary);
    output << text;
    output.close();
    Expect(static_cast<bool>(output), "Could not write invalid fixture");
}

struct StripEvents {
    int64_t frame = -1;
    std::optional<std::size_t> selected;
    std::optional<std::pair<std::size_t, std::size_t>> move;
    struct Trim {
        std::size_t index;
        TimelineTrimEdge edge;
        int64_t delta;
        bool operator==(const Trim&) const = default;
    };
    std::optional<Trim> trim;
};

/// 功能：保存测试控件发出的消息；参数：window、message、wParam、lParam — Win32 消息参数；返回：消息处理结果。
LRESULT CALLBACK TestStripParent(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* events = reinterpret_cast<StripEvents*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (events) {
        if (message == TimelinePositionMessage) { events->frame = static_cast<int64_t>(wParam); return 0; }
        if (message == TimelineSelectMessage) { events->selected = static_cast<std::size_t>(wParam); return 0; }
        if (message == TimelineMoveMessage) {
            events->move = std::pair{static_cast<std::size_t>(wParam), static_cast<std::size_t>(lParam)};
            return 0;
        }
        if (message == TimelineTrimInMessage || message == TimelineTrimOutMessage) {
            const auto edge = message == TimelineTrimInMessage ? TimelineTrimEdge::In : TimelineTrimEdge::Out;
            events->trim = StripEvents::Trim{static_cast<std::size_t>(wParam), edge, static_cast<int64_t>(lParam)};
            return 0;
        }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

/// 功能：给自建控件发送鼠标、取消和滚动消息；参数：无；返回：失败时抛异常。
void TestTimelineStripEvents() {
    WNDCLASSW windowType{};
    windowType.lpfnWndProc = TestStripParent;
    windowType.hInstance = GetModuleHandleW(nullptr);
    windowType.lpszClassName = L"MiniClipStudioTimelineTestParent";
    Expect(RegisterClassW(&windowType) != 0, "Register timeline test host");
    StripEvents events;
    const auto parent = CreateWindowW(windowType.lpszClassName, L"Timeline test host", WS_OVERLAPPEDWINDOW,
        0, 0, 440, 150, nullptr, nullptr, windowType.hInstance, &events);
    Expect(parent != nullptr, "Create timeline test host");
    try {
        const auto strip = CreateTimelineStrip(parent, 1, {0, 0, 400, 104});
        Expect(strip != nullptr, "Create native timeline strip");
        SetTimelineStripModel(strip, {{1, 0, 30}, {2, 0, 60}}, {{L"A", 45}, {L"B", 60}}, 0);
        RECT area{};
        GetClientRect(strip, &area);
        const auto width = static_cast<int>(area.right) - 16;
        const auto x = [width](int64_t frame) { return static_cast<WORD>(8 + TimelinePixel({0, 90, width}, frame)); };
        const auto click = [strip](WORD x, WORD y) {
            SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
            SendMessageW(strip, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
        };
        click(x(30) + 7, 10);
        Expect(events.frame == 30, "Ruler near a cut must snap in pixel coordinates");
        SetTimelineStripOptions(strip, 1, false);
        click(x(30) + 7, 10);
        Expect(events.frame > 30, "Disabled snapping must preserve the requested position");
        click(x(50), 38);
        Expect(events.selected == 1 && !events.move, "Click should select without reordering");
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x(50), 38));
        SendMessageW(strip, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x(30), 38));
        Expect(!events.move, "Dragging should not commit before mouse release");
        SendMessageW(strip, WM_LBUTTONUP, 0, MAKELPARAM(x(0), 38));
        Expect(events.move && *events.move == std::pair<std::size_t, std::size_t>{1, 0}, "Drop must use latest mouse position");
        events.move.reset();
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x(50), 38));
        SendMessageW(strip, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x(0), 38));
        SendMessageW(strip, WM_CANCELMODE, 0, 0);
        SendMessageW(strip, WM_LBUTTONUP, 0, MAKELPARAM(x(0), 38));
        Expect(!events.move, "Cancelled drag must not issue an edit");
        const auto rightHandle = x(30) - 3;
        click(rightHandle, 38);
        Expect(!events.trim && !events.move, "Clicking a handle must not edit the clip");
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(rightHandle, 38));
        SendMessageW(strip, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x(15) - 3, 38));
        Expect(!events.trim && !events.move, "Trim must wait for mouse release");
        SendMessageW(strip, WM_LBUTTONUP, 0, MAKELPARAM(x(24) - 3, 38));
        Expect(events.trim == StripEvents::Trim{0, TimelineTrimEdge::Out, -6} && !events.move,
            "Drag of the first right handle must use release delta without reordering");
        events.trim.reset();
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x(30) + 3, 38));
        SendMessageW(strip, WM_LBUTTONUP, 0, MAKELPARAM(x(36) + 3, 38));
        Expect(events.trim == StripEvents::Trim{1, TimelineTrimEdge::In, 6}, "Hit the second clip's left handle");
        events.trim.reset();
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(rightHandle, 38));
        SendMessageW(strip, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x(24) - 3, 38));
        SendMessageW(strip, WM_KEYDOWN, VK_ESCAPE, 0);
        SendMessageW(strip, WM_LBUTTONUP, 0, MAKELPARAM(x(24) - 3, 38));
        Expect(!events.trim && !events.move, "Escape must discard the trim draft");
        SetTimelineStripOptions(strip, 2, false);
        SendMessageW(strip, WM_HSCROLL, SB_RIGHT, 0);
        click(8, 10);
        Expect(events.frame == 45, "Scrolling at 2x must change the timeline origin");
    } catch (...) { DestroyWindow(parent); throw; }
    DestroyWindow(parent);
}
}

void TestEditorProject(const std::filesystem::path& testFolder) {
    const auto folder = std::filesystem::absolute(testFolder);
    Expect(std::filesystem::create_directory(folder), "Use a new editor test directory");
    const auto video = folder / L"中文 第一段.nut";
    const auto second = folder / L"第二段 素材.nut";
    const auto file = folder / L"保存 的项目.mcsproj";
    const auto invalid = folder / L"invalid.mcsproj";
    MakePreviewFixture(video.native(), PreviewFixtureKind::AudioVideo);
    MakePreviewFixture(second.native(), PreviewFixtureKind::SilentVideo);
    const auto originalVideo = ReadBytes(video);
    const auto originalSecond = ReadBytes(second);
    std::atomic<bool> cancel{false};

    auto project = ImportEditorAssets({}, {video, second, video}, cancel);
    Expect(project.assets.size() == 2, "Should preserve order and skip duplicate inputs");
    Expect(project.assets[0].reference.id == 1 && project.assets[1].reference.id == 2, "Expected stable asset IDs");
    Expect(project.assets[0].media && project.assets[0].media->streams.size() == 3, "Probe should find one video track and two audio tracks");
    Expect(project.assets[1].media && project.assets[1].media->streams.size() == 1, "Probe should find the silent video track");
    ExpectRejected([&] { ImportEditorAssets(project, {folder / L"absent.mp4"}, cancel); }, "Import should reject missing input");
    SaveEditorProject(file, project);
    const auto saved = ReadBytes(file);
    ExpectRejected([&] { SaveEditorProject(file, {}); }, "A create-only save must not overwrite an existing project");
    Expect(ReadBytes(file) == saved, "Rejected creation changed existing bytes");
    const auto loaded = LoadEditorProject(file, cancel);
    Expect(loaded.assets.size() == 2 && loaded.assets[0].reference.path == video && loaded.assets[1].reference.path == second,
        "Project should preserve Unicode paths and asset order");
    for (std::size_t index = 0; index < loaded.assets.size(); ++index) {
        Expect(loaded.assets[index].reference.id == project.assets[index].reference.id, "Opening changed an ID");
        Expect(loaded.assets[index].availability == AssetAvailability::Ready && loaded.assets[index].media && loaded.assets[index].media->durationSeconds,
            "Opening should rebuild available metadata and duration");
    }

    const std::string prefix = R"({"format":"MiniClipStudio","version":1,"assets":)";
    WriteText(invalid, "{broken");
    ExpectRejected([&] { LoadEditorProject(invalid, cancel); }, "Should reject broken JSON");
    WriteText(invalid, R"({"format":"MiniClipStudio","version":1})");
    ExpectRejected([&] { LoadEditorProject(invalid, cancel); }, "Should reject a missing assets field");
    WriteText(invalid, R"({"format":"MiniClipStudio","version":3,"assets":[]})");
    ExpectRejected([&] { LoadEditorProject(invalid, cancel); }, "Should reject unsupported version");
    WriteText(invalid, prefix + R"([{"id":1,"path":"C:/a.mp4"},{"id":1,"path":"C:/b.mp4"}]})");
    ExpectRejected([&] { LoadEditorProject(invalid, cancel); }, "Should reject duplicate IDs");
    WriteText(invalid, prefix + R"([{"id":1,"path":"relative.mp4"}]})");
    ExpectRejected([&] { LoadEditorProject(invalid, cancel); }, "Should reject a relative asset reference");

    const auto alias = folder / L"源视频的别名.mcsproj";
    Expect(CreateHardLinkW(alias.c_str(), video.c_str(), nullptr), "Could not create a fixture hard link");
    Expect(ImportEditorAssets(project, {alias}, cancel).assets.size() == 2, "Should deduplicate file aliases");
    ExpectRejected([&] { SaveEditorProject(alias, project, ProjectSaveMode::ReplaceExisting); },
        "Should reject saving over a media alias");
    const HANDLE lock = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    Expect(lock != INVALID_HANDLE_VALUE, "Could not lock the existing project");
    bool rejectedWrite = false;
    try { SaveEditorProject(file, {}, ProjectSaveMode::ReplaceExisting); }
    catch (const std::runtime_error&) { rejectedWrite = true; }
    catch (...) { CloseHandle(lock); throw; }
    CloseHandle(lock);
    Expect(rejectedWrite && ReadBytes(file) == saved, "Blocked replacement should preserve original project bytes");
    for (const auto& entry : std::filesystem::directory_iterator(folder))
        Expect(entry.path().filename().native().find(L".part-") == std::wstring::npos, "Failed save orphaned its draft");

    cancel.store(true);
    bool cancelled = false;
    try { LoadEditorProject(file, cancel); }
    catch (const MediaProbeCancelled&) { cancelled = true; }
    Expect(cancelled, "Load should honor a preexisting cancellation request");
    cancel.store(false);
    Expect(ReadBytes(video) == originalVideo && ReadBytes(second) == originalSecond, "Import and saving changed media bytes");
    std::filesystem::rename(second, folder / L"改名后的第二段.nut");
    const auto reopened = LoadEditorProject(file, cancel);
    Expect(reopened.assets.size() == 2 && reopened.assets[0].availability == AssetAvailability::Ready &&
        reopened.assets[1].availability == AssetAvailability::Missing && reopened.assets[1].reference.id == 2 &&
        reopened.assets[1].reference.path == second && !reopened.assets[1].media,
        "Opening should preserve the original path and ID of missing media");
    SaveEditorProject(file, {}, ProjectSaveMode::ReplaceExisting);
    Expect(LoadEditorProject(file, cancel).assets.empty(), "Replacing the project should save the new snapshot");
    std::cout << "Editor project PASS: import, metadata, Unicode, IDs, reopen, missing media, validation, cancellation, safe save\n";
}

void TestSingleTrack(const std::filesystem::path& testFolder) {
    const auto folder = std::filesystem::absolute(testFolder);
    Expect(std::filesystem::create_directory(folder), "Use a new timeline test directory");
    const auto first = folder / L"有声 25fps.nut";
    const auto second = folder / L"无声 25fps.nut";
    MakeTranscodeFixture(first.native());
    MakePreviewFixture(second.native(), PreviewFixtureKind::SilentVideo);
    const auto firstBytes = ReadBytes(first);
    const auto secondBytes = ReadBytes(second);
    std::atomic<bool> cancel{false};
    auto project = ImportEditorAssets({}, {first, second}, cancel);
    project.clips = {{1, 31, 58}, {2, 3, 28}};
    const auto bounds = TimelineBoundaries(project.clips);
    Expect(bounds == std::vector<int64_t>{0, 27, 52}, "Wrong cumulative timeline boundaries");
    const TimelineViewport zoomed{20, 20, 200};
    Expect(TimelinePixel(zoomed, 27) == 70 && TimelineFrameAtPixel(zoomed, 70) == 27, "Wrong zoomed time-to-pixel mapping");
    Expect(TimelinePositionAtPixel(bounds, zoomed, 76, 8) == 27 && TimelinePositionAtPixel(bounds, zoomed, 76, 0) == 28,
        "Snap radius must be expressed in pixels");
    Expect(TimelinePositionAtPixel(bounds, {0, 52, 520}, 520, 8) == 51, "Playhead must land on a playable frame");
    Expect(TimelineFrameDelta(zoomed, -15) == -2 && TimelineFrameDelta(zoomed, 15) == 2,
        "Positive and negative pixel deltas must round symmetrically");
    Expect(!SnapTimelineCut(bounds, zoomed, 76, 8, 27), "Trim snap must skip the moving edge");
    Expect(SnapTimelineCut(bounds, {0, 52, 520}, 527, 8, 27) == 52, "Trim may snap to the project end");
    const auto clip = project.clips.front();
    Expect(TrimTimelineClip(clip, TimelineTrimEdge::In, -100, 100, 80) == TimelineClip{1, 0, 58},
        "Left edge must stop at source start");
    Expect(TrimTimelineClip(clip, TimelineTrimEdge::In, 100, 100, 80) == TimelineClip{1, 57, 58},
        "Left edge must retain one frame");
    Expect(TrimTimelineClip(clip, TimelineTrimEdge::Out, -100, 100, 80) == TimelineClip{1, 31, 32},
        "Right edge must retain one frame");
    Expect(TrimTimelineClip(clip, TimelineTrimEdge::Out, 100, 62, 80) == TimelineClip{1, 31, 62},
        "Right edge must stop at source end");
    Expect(TrimTimelineClip(clip, TimelineTrimEdge::Out, 100, 100, 30) == TimelineClip{1, 31, 61},
        "Trim extension must honor total timeline capacity");
    Expect(!TrimTimelineClip(clip, TimelineTrimEdge::In, -1, 57, 80), "Invalid source envelope must not be trimmed");
    Expect(TimelineInsertionSlot(bounds, 13) == 0 && TimelineInsertionSlot(bounds, 14) == 1,
        "Clip drop boundary should be at the midpoint");
    auto reordered = project.clips;
    Expect(MoveTimelineClip(reordered, 0, 2) == 1 && reordered[0] == project.clips[1] && TimelineLength(reordered) == 52,
        "Rightward reorder must account for removing the dragged clip");
    Expect(MoveTimelineClip(reordered, 1, 0) == 0 && reordered == project.clips && !MoveTimelineClip(reordered, 0, 1),
        "Moving back must restore the order, and dropping in place is a no-op");
    TestTimelineStripEvents();
    Expect(TimelineFrameAtSeconds(0.9) == 27 && TimelineLength(project.clips) == 52, "Unexpected timeline quantization");
    const auto beforeCut = ResolveTimelineFrame(project.clips, 26);
    const auto atCut = ResolveTimelineFrame(project.clips, 27);
    Expect(beforeCut && beforeCut->clipIndex == 0 && beforeCut->sourceFrame == 57, "Incorrect frame immediately before cut");
    Expect(atCut && atCut->clipIndex == 1 && atCut->sourceFrame == 3, "Cut should belong to the following clip");
    Expect(!ResolveTimelineFrame(project.clips, 52), "Timeline endpoint must be excluded");
    auto split = project.clips;
    Expect(SplitTimelineClip(split, 10) == 1 && split[0].sourceOut == 41 && split[1].sourceIn == 41 &&
        split[1].sourceOut == 58 && TimelineLength(split) == 52, "Split changed content or duration");
    ExpectRejected([&] { SplitTimelineClip(split, 27); }, "Split should reject an existing cut");

    auto edited = project.clips;
    ClipHistory history;
    history.MarkSaved(edited);
    Expect(!history.HasChanges(edited) && !history.Apply(edited, project.clips) && !history.CanUndo(),
        "A no-op should not dirty the timeline or add undo history");
    Expect(history.Apply(edited, split) && history.HasChanges(edited), "Split should add undo history");
    Expect(history.Undo(edited) && edited == project.clips && !history.HasChanges(edited), "Undo should restore saved timeline");
    ExpectRejected([&] { history.Apply(edited, {{1, 20, 20}}); }, "History must reject invalid edits");
    Expect(history.CanRedo() && history.Redo(edited) && edited == split, "Invalid edits must preserve redo history");
    history.MarkSaved(edited);
    Expect(history.Undo(edited) && history.HasChanges(edited), "Undo across a save must mark changed content");
    Expect(history.Redo(edited) && !history.HasChanges(edited), "Redo to a save must clear timeline changes");
    history.Undo(edited);
    Expect(history.Apply(edited, {project.clips[1], project.clips[0]}) && !history.CanRedo(),
        "Reordering after undo must clear the abandoned redo branch");
    Expect(history.Undo(edited) && edited == project.clips, "Undo should restore original clip order");

    ClipHistory limited;
    std::vector<TimelineClip> changing;
    for (std::size_t i = 0; i <= ClipHistory::Limit; ++i) limited.Apply(changing, {{1, 0, static_cast<int64_t>(i + 1)}});
    for (std::size_t i = 0; i < ClipHistory::Limit; ++i) Expect(limited.Undo(changing), "Expected a recent undo entry");
    Expect(!limited.Undo(changing) && changing.size() == 1 && changing[0].sourceOut == 1, "Undo history must be bounded");

    const auto old = folder / L"旧格式.mcsproj";
    WriteText(old, R"({"format":"MiniClipStudio","version":1,"assets":[]})");
    Expect(LoadEditorProject(old, cancel).clips.empty(), "V1 must load as an empty track");
    WriteText(old, R"({"format":"MiniClipStudio","version":2,"assets":[],"timelineFps":30,"clips":[{"assetId":8,"sourceIn":0,"sourceOut":2}]})");
    ExpectRejected([&] { LoadEditorProject(old, cancel); }, "V2 must reject a dangling asset ID");

    const auto document = folder / L"双片段.mcsproj";
    SaveEditorProject(document, project);
    project = LoadEditorProject(document, cancel);
    Expect(project.clips.size() == 2 && project.clips[0].sourceIn == 31 && project.clips[1].sourceOut == 28 &&
        project.clips[1].assetId == 2, "Project did not preserve clips across reopening");
    const auto output = folder / L"成片.mp4";
    const auto metrics = ExportTimelineMp4(project, output, &cancel);
    Expect(metrics.videoFrames == 52 && metrics.audioSamples == 83200 && metrics.audioTracks == 1, "Unexpected output frame/sample counts");
    Expect(metrics.outputBytes == std::filesystem::file_size(output), "Timeline size metric differs from final file");
    auto splitProject = project;
    SplitTimelineClip(splitProject.clips, 10);
    const auto splitMetrics = ExportTimelineMp4(splitProject, folder / L"只分割未删减.mp4", &cancel);
    Expect(splitMetrics.videoFrames == metrics.videoFrames && splitMetrics.audioSamples == metrics.audioSamples,
        "Splitting without removal changed the work duration");
    ExpectRejected([&] { ExportTimelineMp4(project, output, &cancel); }, "Timeline export must reject existing output");
    Expect(ReadBytes(first) == firstBytes && ReadBytes(second) == secondBytes, "Timeline export changed source media");

    auto movedProject = project;
    Expect(MoveTimelineClip(movedProject.clips, 1, 0) == 0, "Expected second clip to move to the front");
    const auto movedDocument = folder / L"调序后.mcsproj";
    SaveEditorProject(movedDocument, movedProject);
    const auto reopened = LoadEditorProject(movedDocument, cancel);
    Expect(reopened.clips == movedProject.clips, "Reopen changed the saved drag order");
    const auto movedMetrics = ExportTimelineMp4(reopened, folder / L"调序后.mp4", &cancel);
    Expect(movedMetrics.videoFrames == metrics.videoFrames && movedMetrics.audioSamples == metrics.audioSamples,
        "Changing order must preserve total duration");

    auto trimmedProject = project;
    auto draft = project.clips;
    const auto sourceLength = EditorVideoLength(*FindEditorAsset(project, 1));
    Expect(sourceLength.has_value(), "Trim fixture must have a known video length");
    const auto newClip = TrimTimelineClip(draft.front(), TimelineTrimEdge::Out, -6, *sourceLength, MaxTimelineFrames);
    Expect(newClip == TimelineClip{1, 31, 52}, "Right trim moved the wrong source edge");
    draft.front() = *newClip;
    ClipHistory trimHistory;
    Expect(trimHistory.Apply(trimmedProject.clips, draft) && !trimHistory.Apply(trimmedProject.clips, draft),
        "One trim should create one undo entry");
    Expect(ResolveTimelineFrame(trimmedProject.clips, 21)->sourceFrame == 3, "Following clip must ripple to the new cut");
    Expect(trimHistory.Undo(trimmedProject.clips) && trimmedProject.clips == project.clips && !trimHistory.CanUndo(),
        "One undo must restore the full trim");
    Expect(trimHistory.Redo(trimmedProject.clips) && trimmedProject.clips == draft, "Redo must replay trim");
    const auto trimmedDocument = folder / L"裁剪后.mcsproj";
    SaveEditorProject(trimmedDocument, trimmedProject);
    trimmedProject = LoadEditorProject(trimmedDocument, cancel);
    Expect(trimmedProject.clips == draft, "Reopening must preserve the trimmed source range");
    const auto trimmedOutput = folder / L"裁剪后.mp4";
    const auto trimmedMetrics = ExportTimelineMp4(trimmedProject, trimmedOutput, &cancel);
    Expect(trimmedMetrics.videoFrames == 46 && trimmedMetrics.audioSamples == 73600, "Trim changed duration incorrectly");
    Expect(ReadBytes(first) == firstBytes && ReadBytes(second) == secondBytes, "Trim must preserve source files");

    const auto temporaryParent = folder / L"preview-temp";
    Expect(std::filesystem::create_directory(temporaryParent), "Create preview test folder");
    {
        const auto trimmedPreview = RenderTimelinePreview(trimmedProject, temporaryParent, &cancel);
        Expect(ReadBytes(trimmedPreview->Path()) == ReadBytes(trimmedOutput), "Trimmed preview and output must agree");
    }
    auto preview = RenderTimelinePreview(project, temporaryParent, &cancel);
    auto playbackOwner = preview;
    const auto previewPath = preview->Path();
    Expect(ReadBytes(previewPath) == ReadBytes(output), "Preview must match the exported MP4");
    preview.reset();
    Expect(std::filesystem::is_regular_file(previewPath), "Preview was removed while playback still owned it");
    playbackOwner.reset();
    Expect(std::filesystem::is_empty(temporaryParent), "Closed preview left a temporary file or folder");
    bool previewCancelled = false;
    try { RenderTimelinePreview(project, temporaryParent, &cancel, [&](int64_t n) { if (n == 4) cancel.store(true); }); }
    catch (const TranscodeCancelled&) { previewCancelled = true; }
    Expect(previewCancelled && std::filesystem::is_empty(temporaryParent), "Cancelled preview left temporary files");
    cancel.store(false);
    ExpectRejected([&] { RenderTimelinePreview({}, temporaryParent, &cancel); }, "Empty preview must fail");
    Expect(std::filesystem::is_empty(temporaryParent), "Failed preview left temporary files");

    const auto abandoned = folder / L"cancelled.mp4";
    bool cancelled = false;
    try { ExportTimelineMp4(project, abandoned, &cancel, [&](int64_t frames) { if (frames == 4) cancel.store(true); }); }
    catch (const TranscodeCancelled&) { cancelled = true; }
    Expect(cancelled && !std::filesystem::exists(abandoned), "Timeline did not cancel and clean up its output");
    for (const auto& entry : std::filesystem::directory_iterator(folder))
        Expect(entry.path().filename().native().find(L".part-") == std::wstring::npos, "Timeline left a draft after cancellation");
    std::cout << "Timeline PASS: geometry, Win32 strip gestures, boundaries, split, V1/V2, export, history, preview and cleanup\n";
    std::cout << "Rendered " << metrics.videoFrames << " pictures and " << metrics.audioSamples
        << " samples/channel in " << metrics.totalSeconds << " s\n";
}
