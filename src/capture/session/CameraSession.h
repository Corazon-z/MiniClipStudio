// 用途：为拍摄与录屏管理后台线程、停止请求、状态和最新画面。
#pragma once
#include "../camera/CameraCapture.h"
#include "../DeviceCatalog.h"
#include <mutex>
#include <thread>
namespace miniclip {
enum class CameraTask { Devices, Modes, Capture };
enum class CameraState { Idle, Working, Completed, Failed };
struct CameraSnapshot {
    CameraTask task = CameraTask::Devices;
    CameraState state = CameraState::Idle;
    std::string message;
    CameraCaptureResult result;
    uint64_t replacedPictures = 0; // GUI没取走时新图替换旧图；不表示录制丢帧。
    std::vector<CameraDevice> cameras;
    std::vector<AudioDevice> microphones;
    std::vector<CameraMode> modes;
};
class CameraSession {
public:
    /**
     * 功能：初始化CameraSession，建立空闲状态。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    CameraSession() = default;

    /**
     * 功能：停止采集并真实等待工作线程退出。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~CameraSession();
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    CameraSession(const CameraSession&) = delete;
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    CameraSession& operator=(const CameraSession&) = delete;

    /**
     * 功能：在后台查询摄像头和麦克风清单。
     * 参数：无。
     * 返回：无返回值。
     */
    void QueryDevices();
    /**
     * 功能：在后台查询指定摄像头支持的采集模式。
     * 参数：camera — 摄像头唯一标识的UTF-8副本。
     * 返回：无返回值。
     */
    void QueryModes(const std::string& camera);
    /**
     * 功能：复制采集参数，在后台执行预览或录制。
     * 参数：options — 采集配置，包括来源、输出、帧率及倒计时。
     * 返回：无返回值。
     */
    void Start(const CameraCaptureOptions& options);

    /**
     * 功能：发出合作停止请求，实际退出由工作线程完成。
     * 参数：无。
     * 返回：无返回值。
     * 注意：只提出请求，不保证线程已退出；销毁前还须真实join。
     */
    void Stop();

    /**
     * 功能：零等待检查工作线程，确认退出后再回收。
     * 参数：无。
     * 返回：没有线程或本次已回收线程时为true；线程未退出时为false。
     */
    bool TryJoin();
    /**
     * 功能：检查会话是否仍持有尚未回收的工作线程。
     * 参数：无。
     * 返回：仍有需要回收的线程时为true；不代表线程一定还在执行。
     */
    bool Active() const;

    /**
     * 功能：在锁保护下复制一份一致的会话状态。
     * 参数：无。
     * 返回：CameraSnapshot状态副本，不借用可变的内部状态。
     */
    CameraSnapshot Snapshot() const;
    /**
     * 功能：取得最新画面的共享所有权，不借用临时像素地址。
     * 参数：无。
     * 返回：当前可用画面的共享智能指针；无可用画面或代次不符时为空。
     * 注意：像素由共享智能指针保活，调用方不要另行释放裸地址。
     */
    std::shared_ptr<const PreviewPicture> TakePicture();
private:

    /**
     * 功能：初始化会话状态，并建立执行指定任务的后台线程。
     * 参数：task — 当前后台任务类型。
     * 参数：work — 在线程内同步执行的任务；异常由会话边界接住。
     * 返回：无返回值。
     */
    void Launch(CameraTask task, std::function<void()> work);
    mutable std::mutex mutex_;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    CameraSnapshot snapshot_;
    std::shared_ptr<const PreviewPicture> latest_;
};
}
