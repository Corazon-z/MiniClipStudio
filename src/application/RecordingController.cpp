// 用途：持有后台任务与线程，管理启动、停止和真实回收。
#include "RecordingController.h"
#include <Windows.h>
#include <stdexcept>
namespace miniclip {

/**
 * 功能：停止任务并真实等待后台线程退出。
 * 参数：无。
 * 返回：无（析构函数）。
 */
RecordingController::~RecordingController() { Shutdown(); }

/**
 * 功能：接管任务，并启动后台录音或查询线程。
 * 参数：job — 转移给控制器的任务独占智能指针，调用后不再由原处管理。
 * 返回：无返回值。
 */
void RecordingController::Start(std::unique_ptr<RecordingJob> job) {
    if (job_ || worker_.joinable()) throw std::logic_error("Recording task is still active");
    if (!job) throw std::invalid_argument("Missing recording job");
    job_ = std::move(job);
    RecordingJob* shared = job_.get(); // 借用到worker真正退出，不能提前reset。
    try {
        // 新线程借用shared，分别调用ListAudioDevices、ProbeMediaFile或RunAudioCapture。
        // 这些调用完成后写结果；Job仍由控制器持有，异常不能逃出线程入口导致进程终止。
        worker_ = std::thread(
        /**
         * 功能：执行音频采集并记录结果。
         * 参数：无；外部状态由捕获列表提供。
         * 返回：无返回值。
         */
        [shared] {
            try {
                if (shared->kind == TaskKind::EnumerateDevices) {
                    shared->devices = ListAudioDevices();
                    shared->result.success = true;
                } else if (shared->kind == TaskKind::ProbeMedia) {
                    shared->mediaInfo = ProbeMediaFile(shared->probeFile, &shared->cancel);
                    shared->result.success = true;
                } else shared->result = RunAudioCapture(shared->options, shared->cancel, shared->progress);
            } catch (const MediaProbeCancelled& error) {
                shared->result.cancelled = true;
                shared->result.message = error.what();
            } catch (const std::exception& error) { shared->result.message = error.what(); }
        });
    } catch (...) { job_.reset(); throw; }
}

/**
 * 功能：零等待检查工作线程，确认退出后再回收。
 * 参数：无。
 * 返回：没有线程或本次已回收线程时为true；线程未退出时为false。
 */
bool RecordingController::TryJoin() {
    if (!worker_.joinable()) return true;
    DWORD status = WaitForSingleObject(worker_.native_handle(), 0);
    if (status == WAIT_TIMEOUT) return false;
    if (status != WAIT_OBJECT_0) throw std::runtime_error("Thread observation failed, Windows error " + std::to_string(GetLastError()));
    worker_.join(); // 确认退出后join建立同步，调用者才能读取普通result。
    return true;
}

/**
 * 功能：清除已回收线程对应的任务。
 * 参数：无。
 * 返回：无返回值。
 */
void RecordingController::ClearFinished() {
    if (worker_.joinable()) throw std::logic_error("Cannot discard an unjoined task");
    job_.reset();
}

/**
 * 功能：请求停止并等待线程真正退出，完成退出兜底。
 * 参数：无。
 * 返回：无返回值。
 */
void RecordingController::Shutdown() {
    if (job_) job_->cancel.store(true);
    if (worker_.joinable()) worker_.join();
    job_.reset();
}
}
