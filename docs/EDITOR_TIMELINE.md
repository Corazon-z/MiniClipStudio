# S10 单轨剪辑与 MP4 导出

编辑器现在可以把同一素材或不同素材的一部分放到一条顺序播放的时间轴上。支持追加片段、修改入出点、在指定位置分割、删除、定位预览、保存项目以及导出整条时间轴。作品固定为 30 fps，导出为 H.264 视频与 48 kHz 双声道 AAC。无音轨的片段以等长静音占住音频时间。

## 用两段视频手动验收

打开 `MiniClipStudio.slnx`，把 **AudioCapture** 设为启动项目，选 **Debug | x64**，清空以前的调试命令参数并按 **Ctrl+F5**。也可以直接运行这次单独构建的程序。

```powershell
Set-Location 'C:\Projects\MiniClipStudio'
& .\build\timeline-desktop\Release\AudioCapture.exe
```

想先看成品流程，可以直接用 **打开项目…** 打开 `workspace/timeline-manual/双片段示例.mcsproj`，从第 4 步开始。下面的完整步骤还会验收导入与自己设定入出点。

1. 主窗口点 **视频编辑器… → 导入素材…**，选择 `workspace/timeline-manual` 中的 `有声开场.mp4` 和 `无声片尾.mp4`。
2. 在素材列表选 **有声开场**。源入点填 `1.033`，源出点填 `1.933`，点 **加入时间轴尾部**。第一段的作品位置应为 `0.000 - 0.900`。
3. 选 **无声片尾**。源入点填 `0.100`，源出点填 `0.933`，再点 **加入时间轴尾部**。第二段应从 `0.900` 到 `1.733`。
4. **作品位置**填 `0.900`，点 **定位预览**。应打开第二段素材，在源时间约 `0.100` 秒处暂停。新版还可以点 **播放作品** 连续看所有片段。 [S11 操作说明](EDITOR_REVIEW.md)
5. 关掉预览，**作品位置**填 `0.500`，点 **在此分割**。时间轴应变为三段，总长仍为 `1.733` 秒。选中一段可以改入出点后点 **更新选中片段**，也可用 **删除选中片段**。若要按上述长度验收导出，可保留分割后的三个片段。
6. 点 **保存项目…**，退出后重开 `.mcsproj`，确认片段顺序和入出点一致。点 **导出 MP4…**，选择一个新文件名。播放成品，应先出现有声画面，再切到较暗的无声画面，约 `1.733` 秒结束。

## 先分清两种时间

| 名称 | 示例 |
|---|---|
| 源时间 | 第一段选素材内的 `[1.033, 1.933)` 秒，保留约 0.900 秒 |
| 作品时间 | 第一段在作品的 `[0, 0.900)`，第二段从 `0.900` 开始 |

片段模型存的是 `assetId`、`sourceIn` 和 `sourceOut`。时间使用整数格，一格是 1/30 秒。输入秒数四舍五入到最近一格。切点按照 `[开始, 结束)` 计算，所以 `0.900` 秒的格只属于第二段。片段按顺序无缝相接。

```mermaid
flowchart LR
    A[素材编号和源区间] --> B[有序单轨片段]
    B --> C[作品位置映射到源位置]
    C --> D[S05 源位置暂停预览]
    B --> E[逐片段解码和规范化]
    E --> F[按整数帧格与音频样本裁剪]
    F --> G[共用 H.264 与 AAC 编码器]
    G --> H[交错写包并保存 MP4]
```

## 源码从哪里看

| 文件 | 职责 |
|---|---|
| `src/timeline/SingleTrack.*` | 秒转整数帧格、累计长度、查找活跃片段、分割 |
| `src/project/EditorProject.*` | 素材查询、源视频时长和项目所有权 |
| `src/persistence/EditorProjectFile.cpp` | 写项目 V2，读取 V1 和 V2，校验编号及区间 |
| `apps/desktop/EditorWindow.cpp` | 接收控件消息、更新片段、启动定位和后台导出 |
| `src/export/TimelineExport.cpp` | 逐片段读取，输出连续时间戳，处理音频缺失和保存 |
| `src/media/encode/TranscodeTrack.cpp`、`Mp4TrackEncoder.cpp` | 解码、过滤、复用输出编码器与写包 |

当前支持 FFmpeg 能解码的本地 SDR 输入及单、双声道原声。采用第一段的偶数画布，其他画面等比缩放并补边。时间轴要求能读取素材时长。源帧率低时会按 30 fps 取帧，在允许范围内的尾差可沿用最近一帧。多轨、转场和拖动仍待实现。 [撤销与连续预览](EDITOR_REVIEW.md)

V2 在 V1 的 `assets` 基础上增加 `timelineFps: 30` 和 `clips`。示例第一条片段的 `sourceIn: 31`、`sourceOut: 58` 对应源时间 `31/30` 秒到 `58/30` 秒。新版能读旧 V1，打开后时间轴为空。用旧版程序打开带时间轴的 V2 会收到版本提示。

## 自动验证

产品内部使用 FFmpeg C API。下面测试另用命令行工具独立解码成品，检查真正的像素、音频和时间戳。

```powershell
Set-Location 'C:\Projects\MiniClipStudio'
python .\tests\verify_timeline.py `
  --lifecycle .\build\lifecycle\Release\LifecycleTests.exe `
  --ffmpeg 'C:\ffmpeg-9.0.2-full_build-shared\bin\ffmpeg.exe'
```

预期报告包含 `Timeline PASS`，画面 `52` 帧，音画结束 `1.733333` 秒，`0.900` 秒的切点发生画面变化，原声约 `880 Hz`，后半段为静音。只分割没有改区间时，比较两部作品解码出的画面和声音。 [FFmpeg 滤镜文档](https://ffmpeg.org/ffmpeg-filters.html) · [音频 FIFO API](https://ffmpeg.org/doxygen/trunk/group__lavu__audiofifo.html)
