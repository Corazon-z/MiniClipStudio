# 本机 WebRTC 视频发布实验

C++ 生成 640×360、30 fps 的 YUV420P 测试画面，FFmpeg C API 用 libx264 编成 H.264，再经 WHIP 发给 MediaMTX。浏览器从 MediaMTX 订阅一条 WebRTC 播放会话。

```mermaid
flowchart LR
  A["合成 YUV420P 画面"] --> B["FFmpeg / libx264 编码"]
  B --> C["WHIP / WebRTC 发布"]
  C --> D["本机 MediaMTX"]
  D --> E["WebRTC 浏览器播放"]
  B --> F["测量编码耗时"]
  C --> G["测量发送调用耗时"]
```

## 手动验收

这一步验收独立的 `WhipVideoLab.exe`，看到的内容是合成测试画面。主窗口录屏接入在后续阶段。本机若已有下方两个 EXE，可以直接开始。初次在另一台电脑运行时，参考文末的生成步骤。

1. 打开 **PowerShell 窗口 A**，运行下面两行。看到监听 `127.0.0.1:18889` 的日志后，保留这个窗口。

```powershell
Set-Location "C:\Projects\MiniClipStudio"
& .\workspace\webrtc-lab-tools\mediamtx-v1.21.4\mediamtx.exe .\labs\webrtc\mediamtx-local.yml
```

2. 打开 **PowerShell 窗口 B**，启动测试视频。留 60 秒用于观察，实验时长可设为 5–120 秒。

```powershell
Set-Location "C:\Projects\MiniClipStudio"
& .\build\webrtc-lab\bin\WhipVideoLab.exe 60 ultrafast
$LASTEXITCODE
```

3. 趁窗口 B 还在运行，在 Edge 地址栏打开 `http://127.0.0.1:18889/miniclip/`。应看到一条亮色竖条在画面中持续横向移动。该实验只有视频轨。
4. 等窗口 B 自动结束。末尾应出现 `WHIP_LAB preset=ultrafast frames=1800 packets=1800 ...`，随后打印退出码 `0`。窗口 A 同时应有 `is publishing to path 'miniclip'` 和 `is reading from path 'miniclip'` 两条记录。浏览器画面持续移动并满足上述日志和退出条件，即可判定通过。
5. 若要做性能对照，保持窗口 A 运行，在窗口 B 将 `ultrafast` 换为 `veryfast` 再执行同样步骤。记录两次的 `encode_p95_ms`、`send_p95_ms` 和 `payload_bytes`。验收结束后在窗口 A 按 Ctrl+C 关闭服务。

如果窗口 B 先出现 `Connection to tcp://127.0.0.1:18889 failed`，再出现 `Connect to local WHIP server`，发布端在建立 TCP 连接这一步就失败了。先回窗口 A 确认 MediaMTX 仍在运行，并看到 `127.0.0.1:18889 (TCP/HTTP)` 的监听日志。在窗口 B 运行下面的命令也能核对。

```powershell
netstat -ano -p tcp | Select-String ':18889\s'
```

确认有本地地址为 `127.0.0.1:18889` 的 `LISTENING` 行，再重跑发布命令。若窗口 A 没有监听日志，查看它的最后一条报错，例如配置路径错误或端口已被占用。若浏览器显示 `stream not found` 或 `no stream`，在窗口 B 正在发布时刷新页面。

### 首次准备或重新生成

从官方发布页获取 MediaMTX v1.21.4 的 Windows AMD64 包并解压，示例路径为 `workspace/webrtc-lab-tools/mediamtx-v1.21.4`。[MediaMTX v1.21.4](https://github.com/bluenviron/mediamtx/releases/tag/v1.21.4)

在 VS 中打开独立工程，选择 **Release / x64**，按 **Ctrl+Shift+B** 生成。工程复用现有 `FFmpeg.props`，程序和运行时 DLL 输出到 `build/webrtc-lab/bin`。[WhipVideoLab.vcxproj](WhipVideoLab.vcxproj)

## 源码和协议

- `FillTestFrame` 使用 `AVFrame.data` 找到 Y、U、V 三个平面，以 `linesize` 定位每一行。帧号作为 PTS，时间基为 1/30 秒。
- `PublishTestVideo` 创建编码器和 WHIP 输出上下文。写 header 建立会话，逐帧送给编码器、取出 `AVPacket`、换算时间戳并发包。结束时送空帧排空编码器，再写 trailer 关闭会话。局部资源对象归还上下文，`NewFrame` 和 `NewPacket` 返回的智能指针归还帧和包。
- WHIP 用 HTTP 交换 SDP，在 ICE 确认媒体路径、DTLS 建立安全会话后通过 SRTP 传送媒体。MediaMTX 的播放页另建一条观看会话。FFmpeg 将 WHIP 封装器标为实验性功能。[WHIP RFC 9725](https://www.rfc-editor.org/rfc/rfc9725.html) · [FFmpeg WHIP](https://ffmpeg.org/ffmpeg-formats.html#whip) · [MediaMTX 浏览器播放](https://mediamtx.org/docs/read/webrtc)

| 指标 | 含义 |
|---|---|
| `handshake_ms` | `avformat_write_header` 建立发布连接的耗时 |
| `encode_p95_ms` | 每次送帧加随后取包的累计调用耗时的 P95 |
| `send_p95_ms` | 每次 `av_interleaved_write_frame` 调用耗时的 P95 |
| `payload_bytes` | 编码包交给封装器前的字节总量 |
| `wall_ms` | 发帧循环及排空的用时，包含按帧率等待 |

P95 是将样本排序后取第 95 百分位。端到端延迟需要另外测量网络、接收端缓冲、解码和显示的合计效果。可在相同输入和机器上重复跑两个档位，对照耗时、码量和画质。主程序的真实选区直播通过同一个本机服务的 `/miniclip-screen/` 路径发布。 [主程序区域直播](../../docs/SCREEN_LIVE.md)
