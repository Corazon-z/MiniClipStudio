// 用途：管理音频解码队列、播放线程和设备输出。
#pragma once
#include "../media/audio/AudioDecode.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace miniclip {
enum class PlaybackState { Idle, Opening, Playing, Paused, Stopping, Completed, Stopped, Failed };
struct PlaybackSnapshot {
    PlaybackState state = PlaybackState::Idle;
    int64_t decodedFrames = 0;
    int64_t submittedFrames = 0;
    int64_t playedFrames = 0; // submitted - device padding，应用格式下的消费估算；不是精确硬件呈现时钟。
    size_t queueHighWater = 0;
    unsigned deviceBufferFrames = 0;
    uint64_t starvationCount = 0; // 已启动且无设备数据、无队列数据时的连续饥饿区间数。
    std::string message;
};

/**
 * 功能：判断播放状态是否属于成功、停止或失败等终态。
 * 参数：state — 待检查的播放状态或探测控制信息。
 * 返回：该状态属于终态时为true。
 */
bool PlaybackFinished(PlaybackState state);

/**
 * 功能：将播放状态转换为固定的状态文字。
 * 参数：state — 待检查的播放状态或探测控制信息。
 * 返回：固定UTF-8状态文字的借用指针，不可释放。
 */
const char* PlaybackStateText(PlaybackState state);
class AudioPlayer {
public:
    static constexpr size_t QueueCapacity = 8;

    /**
     * 功能：初始化AudioPlayer，建立空闲状态。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    AudioPlayer() = default;

    /**
     * 功能：停止播放并回收工作线程。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~AudioPlayer();

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    AudioPlayer(const AudioPlayer&) = delete;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    AudioPlayer& operator=(const AudioPlayer&) = delete;

    /**
     * 功能：初始化新播放请求，并启动后台播放线程。
     * 参数：file — 本地输入文件路径（Windows宽字符串）。
     * 返回：无返回值。
     */
    void Start(const std::wstring& file);

    /**
     * 功能：发布暂停或继续请求，由播放线程操作设备。
     * 参数：paused — true表示暂停，false表示继续。
     * 返回：无返回值。
     */
    void SetPaused(bool paused);

    /**
     * 功能：发出合作停止请求，实际退出由工作线程完成。
     * 参数：无。
     * 返回：无返回值。
     * 注意：只提出请求，不保证线程已退出；销毁前还须真实join。
     */
    void Stop();

    /**
     * 功能：设置后续提交样本的音量，不修改系统总音量。
     * 参数：volume — 音量增益，0为静音、1为原音量。
     * 返回：无返回值。
     */
    void SetVolume(float volume);

    /**
     * 功能：在锁保护下复制一份一致的会话状态。
     * 参数：无。
     * 返回：PlaybackSnapshot状态副本，不借用可变的内部状态。
     */
    PlaybackSnapshot Snapshot() const;

    /**
     * 功能：零等待检查工作线程，确认退出后再回收。
     * 参数：无。
     * 返回：线程已退出并回收时为true；否则为false。
     */
    bool TryJoin();

    /**
     * 功能：检查会话是否仍持有尚未回收的工作线程。
     * 参数：无。
     * 返回：仍有需要回收的线程时为true；不代表线程一定还在执行。
     */
    bool Active() const { return worker_.joinable(); }

    /**
     * 功能：请求停止并等待线程真正退出，完成退出兜底。
     * 参数：无。
     * 返回：无返回值。
     */
    void Shutdown();
private:

    /**
     * 功能：消费有限队列，驱动设备输出并更新播放状态。
     * 参数：file — 本地输入文件路径（Windows宽字符串）。
     * 返回：无返回值。
     */
    void Run(std::wstring file);

    /**
     * 功能：解码音频并写入有界队列，供输出线程消费。
     * 参数：file — 本地输入文件路径（Windows宽字符串）。
     * 返回：无返回值。
     */
    void Produce(const std::wstring& file);
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<PcmBlock> queue_;
    PlaybackSnapshot snapshot_;
    bool paused_ = false;
    bool producerDone_ = false;
    std::string producerError_;
    std::atomic<bool> stop_{false};
    std::atomic<float> volume_{1.0f};
    std::thread worker_;
};
}
