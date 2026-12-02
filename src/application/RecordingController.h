// 用途：持有后台任务与线程，管理启动、停止和真实回收。
#pragma once
#include "../capture/audio/AudioRecorder.h"
#include "../media/probe/MediaProbe.h"
#include <memory>
#include <thread>
namespace miniclip {
// worker根据这个枚举选择录音、枚举或探测，避免用多个bool拼出含义不明的任务状态。
enum class TaskKind { RecordAudio, EnumerateDevices, ProbeMedia };
struct RecordingJob {
    TaskKind kind = TaskKind::RecordAudio;
    CaptureOptions options;
    std::wstring probeFile;
    MediaInfo mediaInfo; // worker写，GUI在join后读
    // 运行中共享的停止请求：GUI写、worker读。atomic不强杀线程，worker需主动检查并返回。
    std::atomic<bool> cancel{false};
    // 运行中共享进度：worker写、GUI读，单位为每声道样本。
    std::atomic<int64_t> progress{0};
    // 普通结果和设备数组只允许GUI在线程结束且join后读取，不能边写边读。
    CaptureResult result;
    std::vector<AudioDevice> devices;
};

class RecordingController {
public:

    /**
     * 功能：初始化RecordingController，建立空闲状态。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    RecordingController() = default;

    /**
     * 功能：停止任务并真实等待后台线程退出。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~RecordingController();

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    RecordingController(const RecordingController&) = delete;
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    RecordingController& operator=(const RecordingController&) = delete;

    /**
     * 功能：取得控制器当前任务，供控制线程查询。
     * 参数：无。
     * 返回：当前任务的借用指针；无任务时为空，调用方不可释放。
     */
    RecordingJob* Current() const { return job_.get(); }

    /**
     * 功能：接管任务，并启动后台录音或查询线程。
     * 参数：job — 转移给控制器的任务独占智能指针，调用后不再由原处管理。
     * 返回：无返回值。
     */
    void Start(std::unique_ptr<RecordingJob> job);

    /**
     * 功能：零等待检查工作线程，确认退出后再回收。
     * 参数：无。
     * 返回：没有线程或本次已回收线程时为true；线程未退出时为false。
     */
    bool TryJoin();

    /**
     * 功能：清除已回收线程对应的任务。
     * 参数：无。
     * 返回：无返回值。
     */
    void ClearFinished();

    /**
     * 功能：请求停止并等待线程真正退出，完成退出兜底。
     * 参数：无。
     * 返回：无返回值。
     */
    void Shutdown();
private:
    std::unique_ptr<RecordingJob> job_;
    std::thread worker_;
};
}
