# 源码注释与函数说明的读法

2026-11-24更新。现有产品、平台层及集成测试的82份C++文件已统一说明；Python验证/性能脚本也采用中文函数docstring。原始legacy备份、第三方代码和本地独立课堂不属于本次重写范围。

## 每个函数先回答三个问题

```cpp
/**
 * 功能：打开媒体文件，探测并复制容器及各轨道信息。
 * 参数：path — 本地输入文件路径（Windows宽字符串）。
 * 参数：cancel — 借用的取消标志；为true时取消；空指针表示不监听。
 * 返回：自有媒体信息；关闭输入后仍可使用。
 * 注意：同步执行耗时工作，GUI应交给后台会话调用。
 */
MediaInfo ProbeMediaFile(const std::wstring& path,
    const std::atomic<bool>* cancel = nullptr);
```

功能说明做什么；参数说明输入、输出参数、单位和借用关系；返回说明结果、空值及特殊状态。必要的注意说明线程或资源边界。void写无返回值；构造/析构没有普通返回值；已删除的复制操作明确写不可调用。头文件中未命名的参数按位置说明，函数声明不因加注释而改写。

C++用块注释，不插入Python三引号字符串。Python则在def函数体开头写三引号说明，包含参数/返回段。lambda在表达式前写简短说明；等待谓词返回bool，接收循环可能返回EAGAIN/EOF，不能混淆。

## 先看接口，再跟实现

| 功能 | 建议入口 |
|---|---|
| 录音/WAV | [AudioRecorder.h](../src/capture/audio/AudioRecorder.h)、[WavWriter.cpp](../src/media/mux/WavWriter.cpp) |
| 媒体探测 | [MediaProbe.h](../src/media/probe/MediaProbe.h)、[MediaProbe.cpp](../src/media/probe/MediaProbe.cpp) |
| 首帧PNG | [VideoFrameExport.cpp](../src/media/video/VideoFrameExport.cpp) |
| 转码MP4 | [Transcode.cpp](../src/export/Transcode.cpp)、[TranscodeTrack.cpp](../src/media/encode/TranscodeTrack.cpp) |
| 音频播放 | [AudioPlayer.cpp](../src/playback/AudioPlayer.cpp)、[WasapiOutput.cpp](../src/platform/windows/output/WasapiOutput.cpp) |
| 音视频预览 | [VideoPlayer.cpp](../src/playback/VideoPlayer.cpp)、[VideoPreviewWindow.cpp](../apps/desktop/VideoPreviewWindow.cpp) |
| 摄像头/区域录屏 | [CameraCapture.cpp](../src/capture/camera/CameraCapture.cpp)、[CameraWindow.cpp](../apps/desktop/CameraWindow.cpp) |
| 控制台安全退出 | [ConsoleStopSignal.h](../apps/desktop/ConsoleStopSignal.h) |

函数内部只解释关键步骤、非直观约束、单位、资源和同步；不逐行重复赋值。文件开头概括用途，长篇原理放学习笔记。函数说明和实现应一起维护，注释不是运行结果证明。

## 本次验证范围

515处C++函数声明/定义、71个lambda及22个Python命名函数已覆盖；前者包含接口在.h/.cpp的重复位置。C++词法记号未改，Python剥除说明字符串后的AST未改，工程和历史保留文件指纹一致。实际构建及回归见[开发记录](worklogs/2026-11-24-function-docs.md)。未新增功能或性能优化结论。
