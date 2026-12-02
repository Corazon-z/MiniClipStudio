// 用途：按共同时间协调音视频预览、暂停、跳转和停止。
#pragma once
#include "PreviewTypes.h"
#include "AudioPlayer.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
namespace miniclip {
struct VideoPlaybackSnapshot {
    PlaybackState state = PlaybackState::Idle;
    uint64_t generation = 0, acknowledgedGeneration = 0;
    int64_t positionUs = 0, requestedUs = 0;
    std::optional<int64_t> durationUs;
    bool audioMaster = false, seeking = false;
    int64_t decodedVideoFrames = 0, scheduledFrames = 0, droppedFrames = 0, paintedFrames = 0;
    int64_t lastPictureUs = -1, maxScheduleLatenessUs = 0, maxPaintLatenessUs = 0;
    int64_t submittedAudioFrames = 0, insertedSilenceFrames = 0, lateAudioFrames = 0;
    uint64_t starvationIntervals = 0;
    size_t videoQueueHighWater = 0, audioQueueHighWater = 0;
    std::string message;
};
class VideoPlayer {
public:
    static constexpr size_t VideoCapacity = 3, AudioCapacity = 8;

    /**
     * 功能：初始化VideoPlayer，建立空闲状态。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    VideoPlayer() = default;

    /**
     * 功能：停止预览并回收全部工作线程。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~VideoPlayer();

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    VideoPlayer(const VideoPlayer&) = delete;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    VideoPlayer& operator=(const VideoPlayer&) = delete;

    /**
     * 功能：初始化新播放请求，并启动后台播放线程。
     * 参数：file — 本地输入文件路径（Windows宽字符串）。
     * 参数：frameReady — 可选的新画面通知；调用方只应发送轻量通知，勿阻塞生产线程。
     * 参数：startSeconds — 播放起点，秒。
     * 参数：paused — true表示暂停，false表示继续。
     * 返回：无返回值。
     */
    void Start(const std::wstring& file, std::function<void()> frameReady = {}, double startSeconds = 0, bool paused = false);

    /**
     * 功能：发布暂停或继续请求，由播放线程操作设备。
     * 参数：paused — true表示暂停，false表示继续。
     * 返回：无返回值。
     */
    void SetPaused(bool paused);

    /**
     * 功能：请求跳转并更新代次，使旧队列和画面失效。
     * 参数：seconds — 时间位置或时长，秒。
     * 返回：新请求的代次编号；跳转由后台继续完成。
     */
    uint64_t Seek(double seconds);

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
     * 返回：VideoPlaybackSnapshot状态副本，不借用可变的内部状态。
     */
    VideoPlaybackSnapshot Snapshot() const;

    /**
     * 功能：取得最新画面的共享所有权，不借用临时像素地址。
     * 参数：无。
     * 返回：当前可用画面的共享智能指针；无可用画面或代次不符时为空。
     * 注意：像素由共享智能指针保活，调用方不要另行释放裸地址。
     */
    std::shared_ptr<const PreviewPicture> TakePicture();

    /**
     * 功能：读取当前播放请求的代次编号。
     * 参数：无。
     * 返回：当前请求代次，供丢弃旧结果。
     */
    uint64_t Generation() const { return generation_.load(); }

    /**
     * 功能：记录当前代画面实际完成绘制的次数和迟到量。
     * 参数：generation — 画面所属的播放请求代次。
     * 参数：ptsUs — 画面显示时间，微秒。
     * 参数：durationUs — 画面持续时间，微秒。
     * 返回：无返回值。
     */
    void ReportPainted(uint64_t generation, int64_t ptsUs, int64_t durationUs);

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
     * 功能：独立解码视频，按代次交付到有界画面队列。
     * 参数：source — 自有预览源信息，包含所选轨道和共同时间原点。
     * 返回：无返回值。
     */
    void ProduceVideo(PreviewSource source);

    /**
     * 功能：独立解码音轨，按代次交付到有界PCM队列。
     * 参数：source — 自有预览源信息，包含所选轨道和共同时间原点。
     * 返回：无返回值。
     */
    void ProduceAudio(PreviewSource source);

    /**
     * 功能：发布当前代画面，合并通知并记录时钟观测。
     * 参数：picture — 共享拥有像素的画面；发布后由智能指针管理寿命。
     * 参数：clockUs — 当前播放时钟位置，微秒。
     * 返回：无返回值。
     */
    void Publish(std::shared_ptr<const PreviewPicture> picture, int64_t clockUs);
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::shared_ptr<const PreviewPicture>> video_;
    std::deque<PreviewAudioBlock> audio_;
    std::shared_ptr<const PreviewPicture> picture_;
    VideoPlaybackSnapshot snapshot_;
    std::atomic<bool> stop_{false}, noticePending_{false};
    std::atomic<uint64_t> generation_{0};
    std::atomic<float> volume_{0.5f};
    int64_t targetUs_ = 0, videoEndUs_ = 0, audioEndUs_ = 0;
    uint64_t videoDone_ = 0, audioDone_ = 0;
    bool paused_ = false;
    std::string failure_;
    std::wstring lastFile_;
    std::function<void()> frameReady_;
    std::thread worker_;
};
}
