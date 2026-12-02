# 视频编辑器第一步 · 素材库与项目文件

主窗口的 **视频编辑器…** 打开独立编辑窗口。可以导入一批本地音视频，在列表中看到素材编号和名称，选中后查看时长、编码与轨道。有动态视频轨的素材可以进入已有的 S05 播放器。项目从 **保存项目…** 写为 `.mcsproj`，再从 **打开项目…** 恢复素材清单。这是已由用户验收的 S08/S09。项目现可另存为含片段的 V2，V1 继续可读。 [S10 单轨剪辑与导出](EDITOR_TIMELINE.md)

## 在 Visual Studio 2026 验收

1. 打开根目录的 `MiniClipStudio.slnx`，将 **AudioCapture** 设为启动项目。选 **Debug | x64**，在「项目属性 → 调试 → 命令参数」清空之前填过的 `--probe`、`--preview` 等参数。用 **Ctrl+F5** 运行。
2. 在主窗口底部点 **视频编辑器…**。在编辑器点 **导入素材…**，用 Ctrl 选同一目录的两段测试 MP4，也可分两次导入。期望左边两行编号和文件名，右边按选中行更新，能看到文件时长及视频、音频轨（以素材实际轨道为准）。再次导入同一文件，列表行数不变。
3. 选中一段有视频轨的素材，点 **预览所选视频**。确认 S05 窗口显示该素材，关闭预览后回到编辑器。
4. 点 **保存项目…**，保存为 `我的剪辑.mcsproj`。可以只输入项目名，程序会补全后缀。标题上的 `*` 消失。关闭编辑器和程序，重新运行，再从编辑器点 **打开项目…**。期望素材编号、文件名和顺序恢复，并且可以重新查看信息。
5. 关闭编辑器后，只给其中一段**测试素材副本**改名。重新打开同一项目，该行应显示 **[缺失]**。点这行能看原路径，预览不可用。另一段仍可用。把测试素材改回原名，再打开项目，应恢复可用。

如果要立即运行这次验证用的独立 Release 构建，可以在 PowerShell 执行下面的命令。

```powershell
Set-Location 'C:\Projects\MiniClipStudio'
& .\build\editor-desktop\Release\AudioCapture.exe
```

本机 `workspace/editor-window-check` 已有两段自动生成的测试视频。`中文 开场.mp4` 含 H.264 视频和 AAC 音频，`片尾.mp4` 只有 H.264 视频。两段都约 2 秒。可直接用来验收导入与轨道展示。

## 数据如何流动

```mermaid
flowchart LR
  UI[Win32 编辑器] -->|文件路径与项目副本| Import[后台导入]
  Import --> Probe[S01 FFmpeg 探测]
  Probe -->|时长与轨道的值对象| List[素材清单]
  List -->|编号和路径| Save[写入项目 JSON]
  Save -->|重开后重新探测| List
  List -->|选中素材的路径| Preview[S05 视频预览]
```

- `apps/desktop/EditorWindow.cpp` 接收按钮和列表通知，以 `std::async` 启动一次后台操作，GUI 用 `WM_TIMER` 查看 `future` 是否已经完成，然后更新控件。
- `src/project/EditorProject.cpp` 使用按顺序存放的 `std::vector`。`ImportEditorAssets` 查重、分配递增编号，再用 `InspectEditorAsset` 调用 `ProbeMediaFile`。后者使用 `avformat_open_input` 和 `avformat_find_stream_info` 读取容器及轨道信息。
- `src/persistence/EditorProjectFile.cpp` 先验证 JSON 结构，才按素材路径做媒体探测。保存用 `CreateFileW`、`WriteFile`、`FlushFileBuffers`、`CloseHandle` 和 `MoveFileExW` 完成。先独占创建同目录草稿，写好后再发布。首次保存若发现目标已存在就报错，确认覆盖时才允许替换。 [Win32 文件替换 API](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-movefileexw)

## `.mcsproj` V1 文件示意

```json
{
  "format": "MiniClipStudio",
  "version": 1,
  "assets": [
    { "id": 1, "path": "D:\\编辑素材\\开场.mp4" },
    { "id": 2, "path": "D:\\编辑素材\\第二段.mp4" }
  ]
}
```

文件内容是 UTF-8 文本，反斜杠由 JSON 序列化器转义。项目保存的是本机绝对路径，移动媒体后需要恢复原路径。每个项目上限 256 项和 4 MiB。项目重开时按顺序重新读取元数据，所以大量素材和慢磁盘会增加等待时间。

## 可重复的集成验证

在 VS 构建 `tests/integration/LifecycleTests.vcxproj` 的 x64 版本后，可以用测试程序生成自己的素材并验证项目文件。

```powershell
Set-Location 'C:\Projects\MiniClipStudio'
$caseDir = Join-Path 'workspace' ('editor-check-' + [DateTime]::UtcNow.Ticks)
& .\build\lifecycle\Release\LifecycleTests.exe --test-editor-project $caseDir
```

期望输出 `Editor project PASS`，退出码为 `0`。测试检查素材次序、中文路径、重复导入、源字节保护、项目文件校验、保存失败和素材缺失。`workspace` 下只保存测试样本和证据。
