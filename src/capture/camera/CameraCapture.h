// 用途：采集摄像头或屏幕区域，复用解码、预览及MP4录制流程。
#pragma once
#include "../../platform/windows/capture/CameraCatalog.h"
#include "../../platform/windows/capture/ScreenRegionSelector.h"
#include "../../playback/PreviewTypes.h"
#include "../../export/Transcode.h"
#include "../../media/stream/WhipVideoPublisher.h"
namespace miniclip {
struct CameraCaptureOptions {
    std::string camera, microphone; // 空麦克风表示无声，设备名来自枚举，不是显示序号。
    CameraMode mode;
    std::wstring outputFile; // 空表示只预览；录制必须使用新的.mp4路径。
    int outputFps = 30, countdownSeconds = 0;
    double durationSeconds = 0; // 0表示等停止；真实设备按墙钟限制录制时长。
    std::wstring testInput; // 明确的测试适配口：顺序处理文件，绝不冒称真实硬件。
    // 非空时选用gdigrab区域输入，复用预览/编码/停止发布；区域首版仅录画面，摄像头麦克风行为保留。
    std::optional<ScreenRegion> screenRegion;
    bool streamToLocal = false; // 手动区域无声直播。
};
struct CameraCaptureResult {
    bool saved = false, stopped = false;
    int64_t previewFrames = 0, originUs = 0;
    TranscodeMetrics media;
    std::optional<WhipVideoStats> stream;
};

/**
 * 功能：采集摄像头或屏幕区域，按任务预览、录制MP4或发布本机直播。
 * 参数：options — 采集配置，包括来源、输出、帧率及倒计时。
 * 参数：stop — 共享停止标志；true表示应结束当前工作。
 * 参数：picture — 可选预览回调，在采集线程同步接收自有BGRA画面。
 * 参数：onStatus — 可选的同步状态回调，在采集线程执行。
 * 返回：预览/录制结果，含是否停止、是否保存及媒体统计。
 * 注意：同步在调用线程执行耗时工作；GUI应交给后台会话调用。
 * 注意：回调在采集线程执行；停止后仍须排空并完成MP4发布。
 */
CameraCaptureResult RunCameraCapture(const CameraCaptureOptions& options, const std::atomic<bool>& stop,
    const std::function<void(PreviewPicture)>& picture = {}, const std::function<void(const std::string&)>& onStatus = {});
}
