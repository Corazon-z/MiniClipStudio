// 用途：为拍摄与录屏管理后台线程、停止请求、状态和最新画面。
#include "CameraSession.h"
#include <Windows.h>
namespace miniclip {

/**
 * 功能：停止采集并真实等待工作线程退出。
 * 参数：无。
 * 返回：无（析构函数）。
 */
CameraSession::~CameraSession() { Stop(); if (worker_.joinable()) worker_.join(); }

/**
 * 功能：初始化会话状态，并建立执行指定任务的后台线程。
 * 参数：task — 当前后台任务类型。
 * 参数：work — 在线程内同步执行的任务；异常由会话边界接住。
 * 返回：无返回值。
 */
void CameraSession::Launch(CameraTask task, std::function<void()> work) {
    if (worker_.joinable()) throw std::logic_error("Join the previous camera task first");
    stop_.store(false);
    { std::lock_guard lock(mutex_); snapshot_ = {}; snapshot_.task = task; snapshot_.state = CameraState::Working; latest_.reset(); }
    try {
        worker_ = std::thread(
        /**
         * 功能：转发状态文字，供GUI轮询显示。
         * 参数：无；外部状态由捕获列表提供。
         * 返回：无返回值。
         */
        [this, work = std::move(work)] {
            try {
                work();
                std::lock_guard lock(mutex_); snapshot_.state = CameraState::Completed;
            } catch (const std::exception& error) {
                std::lock_guard lock(mutex_); snapshot_.state = CameraState::Failed; snapshot_.message = error.what();
            } catch (...) {
                std::lock_guard lock(mutex_); snapshot_.state = CameraState::Failed; snapshot_.message = "Unknown camera task failure";
            }
        });
    } catch (...) { std::lock_guard lock(mutex_); snapshot_.state = CameraState::Failed; throw; }
}

/**
 * 功能：在后台查询摄像头和麦克风清单。
 * 参数：无。
 * 返回：无返回值。
 */
void CameraSession::QueryDevices() {
    Launch(CameraTask::Devices,
    /**
     * 功能：转发状态文字，供GUI轮询显示。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：无返回值。
     */
    [this] {
        auto cameras = ListCameraDevices();
        std::vector<AudioDevice> microphones;
        std::string warning;
        try { microphones = ListAudioDevices(); } catch (const std::exception& error) { warning = error.what(); }
        std::lock_guard lock(mutex_);
        snapshot_.cameras = std::move(cameras); snapshot_.microphones = std::move(microphones);
        snapshot_.message = snapshot_.cameras.empty() ? "No camera / 未检测到摄像头" : "Devices ready / 请选择摄像头及模式";
        if (!warning.empty()) snapshot_.message += "; microphone query: " + warning;
    });
}

/**
 * 功能：在后台查询指定摄像头支持的采集模式。
 * 参数：camera — 摄像头唯一标识的UTF-8副本。
 * 返回：无返回值。
 */
void CameraSession::QueryModes(const std::string& camera) {
    Launch(CameraTask::Modes,
    /**
     * 功能：转发状态文字，供GUI轮询显示。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：无返回值。
     */
    [this, camera] {
        auto modes = ListCameraModes(camera);
        std::lock_guard lock(mutex_); snapshot_.modes = std::move(modes);
        snapshot_.message = "Modes ready / 模式来自驱动；unsupported不能录制";
    });
}

/**
 * 功能：复制采集参数，在后台执行预览或录制。
 * 参数：options — 采集配置，包括来源、输出、帧率及倒计时。
 * 返回：无返回值。
 */
void CameraSession::Start(const CameraCaptureOptions& options) {
    Launch(CameraTask::Capture,
    /**
     * 功能：转发状态文字，供GUI轮询显示。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：无返回值。
     */
    [this, options] {
        auto result = RunCameraCapture(options, stop_,
        /**
         * 功能：接收自有画面，放入队列或替换最新画面。
         * 参数：picture — 本次交付的自有BGRA画面。
         * 返回：无返回值。
         */
        [this](PreviewPicture picture) {
            auto shared = std::make_shared<const PreviewPicture>(std::move(picture));
            std::lock_guard lock(mutex_);
            if (latest_) ++snapshot_.replacedPictures;
            latest_ = std::move(shared);
        },
        /**
         * 功能：转发状态文字，供GUI轮询显示。
         * 参数：message — 要显示或转发的UTF-8状态文字。
         * 返回：无返回值。
         */
        [this](const std::string& message) { std::lock_guard lock(mutex_); snapshot_.message = message; });
        std::string message;
        if (options.streamToLocal) {
            if (result.stream && result.stream->packets > 0) {
                const auto& stats = *result.stream;
                message = "直播已结束  " + std::to_string(stats.width) + "×" + std::to_string(stats.height)
                    + "   " + std::to_string(stats.frames) + " 帧   " + std::to_string(stats.bytes) + " 编码字节";
            } else {
                message = "直播已停止，未发送画面";
            }
        } else {
            message = result.saved ? "MP4 saved / MP4已完整保存" : "Preview stopped / 预览已停止，未保存文件";
        }
        std::lock_guard lock(mutex_); snapshot_.result = result;
        snapshot_.message = std::move(message);
    });
}

/**
 * 功能：发出合作停止请求，实际退出由工作线程完成。
 * 参数：无。
 * 返回：无返回值。
 * 注意：只提出请求，不保证线程已退出；销毁前还须真实join。
 */
void CameraSession::Stop() { stop_.store(true); }

/**
 * 功能：检查会话是否仍持有尚未回收的工作线程。
 * 参数：无。
 * 返回：仍有需要回收的线程时为true；不代表线程一定还在执行。
 */
bool CameraSession::Active() const { return worker_.joinable(); }
/**
 * 功能：零等待检查工作线程，确认退出后再回收。
 * 参数：无。
 * 返回：没有线程或本次已回收线程时为true；线程未退出时为false。
 */
bool CameraSession::TryJoin() {
    if (!worker_.joinable()) return true;
    const DWORD state = WaitForSingleObject(worker_.native_handle(), 0);
    if (state == WAIT_TIMEOUT) return false;
    if (state != WAIT_OBJECT_0) throw std::runtime_error("Observe camera worker failed");
    worker_.join(); return true;
}

/**
 * 功能：在锁保护下复制一份一致的会话状态。
 * 参数：无。
 * 返回：CameraSnapshot状态副本，不借用可变的内部状态。
 */
CameraSnapshot CameraSession::Snapshot() const { std::lock_guard lock(mutex_); return snapshot_; }
/**
 * 功能：取得最新画面的共享所有权，不借用临时像素地址。
 * 参数：无。
 * 返回：当前可用画面的共享智能指针；无可用画面或代次不符时为空。
 * 注意：像素由共享智能指针保活，调用方不要另行释放裸地址。
 */
std::shared_ptr<const PreviewPicture> CameraSession::TakePicture() {
    std::lock_guard lock(mutex_); auto picture = std::move(latest_); return picture;
}
}
