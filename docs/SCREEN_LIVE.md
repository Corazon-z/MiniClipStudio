# 本机区域直播

MiniClipStudio 可以把手动选中的屏幕区域通过 WebRTC 发给本机浏览器。直播入口在「拍摄 / 区域录屏…」中，最高 30 fps。大区域等比缩小到 1280×720 以内，发布 H.264 视频。当前直播只有画面，服务端使用本机 MediaMTX。

## 手动验收

2026-12-02 用户已手动验收本机无声直播。长时间运行、真实桌面性能与有声直播按产品路线继续补齐。 [后续任务](FEATURE_IMPLEMENTATION_ORDER.md#product-roadmap)

1. 打开一个 PowerShell 窗口，启动 MediaMTX。前次实验的可执行文件可以直接复用。看到 `127.0.0.1:18889 (TCP/HTTP)` 的监听日志后保留窗口。如果还开着旧服务，用这份配置重启，确认新路径可用。

```powershell
Set-Location "C:\Projects\MiniClipStudio"
& .\workspace\webrtc-lab-tools\mediamtx-v1.21.4\mediamtx.exe .\labs\webrtc\mediamtx-local.yml
```

2. 打开根 `MiniClipStudio.slnx`，选择 **Release / x64**，启动项目选 **AudioCapture**。清空旧命令参数，生成后按 **Ctrl+F5** 运行。也可以直接运行已生成的程序。

```powershell
Set-Location "C:\Projects\MiniClipStudio"
& .\AudioCapture\x64\Release\AudioCapture.exe
```

3. 打开记事本或一个能滚动的窗口作为素材。在 MiniClipStudio 里点 **「拍摄 / 区域录屏…」→「手动区域录屏（无声）」→「拖选录屏区域…」**，在素材窗口上拖一块区域。把播放器和录制控制窗放到选区外，方便对照。
4. 点 **「本机直播（无声）」**。看到状态栏显示正在直播后，点 **「打开观看页」**，或在浏览器打开播放地址。在选中的记事本里打字或滚动，确认浏览器里跟着变化。服务端应有 `is publishing to path 'miniclip-screen'` 和 `is reading from path 'miniclip-screen'`。 [本机播放页](http://127.0.0.1:18889/miniclip-screen/)
5. 点 **「停止直播」**或按 **Ctrl+Shift+F9**。等待状态栏显示「直播已结束」和帧数。再点击直播试一次，检查能否重开。最后在 MediaMTX 窗口按 Ctrl+C 停止服务。

如果状态栏提示「本机直播连接失败」，先确认服务仍在监听，且已加载新的配置文件。浏览器提示流尚不可用时，在状态栏显示直播后刷新。独立亮条实验继续使用 `/miniclip/`，区域直播使用 `/miniclip-screen/`。 [服务器配置](../labs/webrtc/mediamtx-local.yml)

## 数据怎样走

```mermaid
flowchart LR
  A["Win32 选区和开始按钮"] --> B["CameraSession 工作线程"]
  B --> C["gdigrab 读取屏幕画面"]
  C --> D["FFmpeg 解码成 AVFrame"]
  D --> E["swscale 等比缩放并转换为 YUV420P"]
  E --> F["x264 编成 H.264"]
  F --> G["WHIP 发送编码包"]
  G --> H["MediaMTX / 浏览器"]
```

- 界面调用 `CameraSession::Start` 启动后台线程。现有采集入口 `RunCameraCapture` 先校验物理选区，再建立 WHIP 会话，最后打开 gdigrab。先连接可以避免把握手前的旧截图送进直播。两种数据出口独立，MP4 录制走已有文件输出，本机直播走 `WhipVideoPublisher`。 [界面入口](../apps/desktop/CameraWindow.cpp) · [采集入口](../src/capture/camera/CameraCapture.cpp)
- `WhipVideoPublisher::Open` 准备编码器、输出轨道和复用帧包。`Publish` 短暂借用解码后的 RGB 系列画面，由 swscale 按行跨度读取并转换为 YUV420P。帧时间戳先减去采集原点，再由微秒换到编码时钟。关闭 B 帧，设置约一秒的关键帧间隔，便于后来打开网页的读者解码。 [发布模块](../src/media/stream/WhipVideoPublisher.cpp)
- 第一版按顺序抓取、转换、编码和发送。它复用图像缓冲和转换上下文，按阶段累计时间，内存里不会随开播时间保存越来越多的统计样本。网络慢时，采集线程可能等待当前发送调用，画面刷新率也可能下降。连接设置了握手和 HTTP 超时。 [FFmpeg WHIP 文档](https://ffmpeg.org/ffmpeg-formats.html#whip)
- 界面发出原子停止请求后，后台退出读包循环，排空解码器和编码器并调用 `av_write_trailer` 关闭输出。发布对象负责释放编解码和封装资源。窗口通过 `TryJoin` 确认线程真的退出，才重新允许开播。 [线程会话](../src/capture/session/CameraSession.cpp)

自动检查的颜色、发送量和累计耗时见开发记录。人工验收请核对拖选、默认浏览器打开、实时内容变化与快捷键停止。跨设备、系统声音、麦克风 Opus、网络受限情况下的恢复和端到端时延测量属于后续阶段。 [开发记录](worklogs/2026-12-02-screen-live.md)
