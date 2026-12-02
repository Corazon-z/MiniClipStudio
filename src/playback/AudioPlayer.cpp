// 用途：管理音频解码队列、播放线程和设备输出。
#define NOMINMAX
#include "AudioPlayer.h"
#include "../platform/windows/output/WasapiOutput.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace miniclip {

/**
 * 功能：判断播放状态是否属于成功、停止或失败等终态。
 * 参数：state — 待检查的播放状态或探测控制信息。
 * 返回：该状态属于终态时为true。
 */
bool PlaybackFinished(PlaybackState state) {
    return state == PlaybackState::Completed || state == PlaybackState::Stopped || state == PlaybackState::Failed;
}

/**
 * 功能：将播放状态转换为固定的状态文字。
 * 参数：state — 待检查的播放状态或探测控制信息。
 * 返回：固定UTF-8状态文字的借用指针，不可释放。
 */
const char* PlaybackStateText(PlaybackState state) {
    switch (state) {
    case PlaybackState::Idle: return "空闲";
    case PlaybackState::Opening: return "正在打开";
    case PlaybackState::Playing: return "正在播放";
    case PlaybackState::Paused: return "已暂停";
    case PlaybackState::Stopping: return "正在停止";
    case PlaybackState::Completed: return "播放结束";
    case PlaybackState::Stopped: return "已停止";
    case PlaybackState::Failed: return "播放失败";
    }
    return "未知";
}

/**
 * 功能：停止播放并回收工作线程。
 * 参数：无。
 * 返回：无（析构函数）。
 */
AudioPlayer::~AudioPlayer() { Shutdown(); }

/**
 * 功能：初始化新播放请求，并启动后台播放线程。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void AudioPlayer::Start(const std::wstring& file) {
    if (worker_.joinable()) throw std::logic_error("Join previous playback before restarting");
    {
        std::lock_guard lock(mutex_);
        queue_.clear(); snapshot_ = {}; snapshot_.state = PlaybackState::Opening;
        paused_ = false; producerDone_ = false; producerError_.clear(); stop_.store(false);
    }
    try { worker_ = std::thread(&AudioPlayer::Run, this, file); }
    catch (...) { std::lock_guard lock(mutex_); snapshot_.state = PlaybackState::Failed; throw; }
}

/**
 * 功能：发布暂停或继续请求，由播放线程操作设备。
 * 参数：paused — true表示暂停，false表示继续。
 * 返回：无返回值。
 */
void AudioPlayer::SetPaused(bool paused) {
    {
        std::lock_guard lock(mutex_);
        if (PlaybackFinished(snapshot_.state) || snapshot_.state == PlaybackState::Idle || stop_.load()) return;
        paused_ = paused;
    }
    changed_.notify_all();
}

/**
 * 功能：发出合作停止请求，实际退出由工作线程完成。
 * 参数：无。
 * 返回：无返回值。
 * 注意：只提出请求，不保证线程已退出；销毁前还须真实join。
 */
void AudioPlayer::Stop() {
    {
        std::lock_guard lock(mutex_);
        if (snapshot_.state == PlaybackState::Idle || PlaybackFinished(snapshot_.state)) return;
        stop_.store(true);
        snapshot_.state = PlaybackState::Stopping;
    }
    // 无论生产者等“队列有空位”还是消费者等“继续”，停止都必须把它们唤醒。
    changed_.notify_all();
}

/**
 * 功能：设置后续提交样本的音量，不修改系统总音量。
 * 参数：volume — 音量增益，0为静音、1为原音量。
 * 返回：无返回值。
 */
void AudioPlayer::SetVolume(float volume) {
    if (!std::isfinite(volume) || volume < 0 || volume > 1) throw std::invalid_argument("Playback volume must be 0..1");
    volume_.store(volume);
}

/**
 * 功能：在锁保护下复制一份一致的会话状态。
 * 参数：无。
 * 返回：PlaybackSnapshot状态副本，不借用可变的内部状态。
 */
PlaybackSnapshot AudioPlayer::Snapshot() const { std::lock_guard lock(mutex_); return snapshot_; }

/**
 * 功能：零等待检查工作线程，确认退出后再回收。
 * 参数：无。
 * 返回：线程已退出并回收时为true；否则为false。
 */
bool AudioPlayer::TryJoin() {
    if (!worker_.joinable()) return false;
    const DWORD result = WaitForSingleObject(worker_.native_handle(), 0);
    if (result == WAIT_TIMEOUT) return false;
    if (result != WAIT_OBJECT_0) throw std::runtime_error("Cannot inspect playback thread");
    worker_.join();
    return true;
}

/**
 * 功能：请求停止并等待线程真正退出，完成退出兜底。
 * 参数：无。
 * 返回：无返回值。
 */
void AudioPlayer::Shutdown() { Stop(); if (worker_.joinable()) worker_.join(); }

/**
 * 功能：解码音频并写入有界队列，供输出线程消费。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void AudioPlayer::Produce(const std::wstring& file) {
    try {
        // DecodeAudioFile每交一块就进入这个回调；等未暂停且有空位后入队，更新帧数/峰值，再通知消费者。
        DecodeAudioFile(file, stop_,
        /**
         * 功能：检查队列是否可写，或停止/换代是否需要打破等待。
         * 参数：block — 本次交付的自有PCM音频块。
         * 返回：无返回值。
         */
        [&](PcmBlock block) {
            std::unique_lock lock(mutex_);
            // 停止也必须能打破等待，否则消费者已停，生产者却可能永远等不到新的空位。
            changed_.wait(lock,
            /**
             * 功能：检查队列是否可写，或停止/换代是否需要打破等待。
             * 参数：无；外部状态由捕获列表提供。
             * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
             */
            [&] { return stop_.load() || (!paused_ && queue_.size() < QueueCapacity); });
            if (stop_.load()) throw PlaybackCancelled();
            snapshot_.decodedFrames += block.frames;
            queue_.push_back(std::move(block));
            snapshot_.queueHighWater = std::max(snapshot_.queueHighWater, queue_.size());
            lock.unlock();
            changed_.notify_all();
        });
    } catch (const PlaybackCancelled&) {
        // 明确的协作式停止；真正解码异常保留为失败，不能因同时停止就吞掉错误。
    } catch (const std::exception& error) {
        std::lock_guard lock(mutex_); producerError_ = error.what();
    } catch (...) {
        std::lock_guard lock(mutex_); producerError_ = "Unknown audio decoder failure";
    }
    { std::lock_guard lock(mutex_); producerDone_ = true; }
    changed_.notify_all();
}

/**
 * 功能：消费有限队列，驱动设备输出并更新播放状态。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void AudioPlayer::Run(std::wstring file) {
    std::thread producer;
    PlaybackState finalState = PlaybackState::Completed;
    std::string error;
    try {
        // 设备与COM都在消费者线程内创建、使用和销毁；GUI只发送请求。
        WasapiOutput output;
        if (stop_.load()) throw PlaybackCancelled();
        output.Open();
        { std::lock_guard lock(mutex_); snapshot_.deviceBufferFrames = output.Capacity(); }
        producer = std::thread(&AudioPlayer::Produce, this, std::cref(file));
        PcmBlock current;
        int offset = 0;
        bool deviceStarted = false;
        bool starving = false;
        auto lastAdvance = std::chrono::steady_clock::now();
        int64_t lastPlayed = 0;
        // 先读设备消费量，再持短锁检查生产错误、暂停和队列；调用设备API时不占共享锁。
        for (;;) {
            if (stop_.load()) throw PlaybackCancelled();
            const UINT32 padding = output.Padding();
            {
                std::unique_lock lock(mutex_);
                snapshot_.playedFrames = snapshot_.submittedFrames - padding;
                if (!producerError_.empty()) throw std::runtime_error(producerError_);
                if (paused_) {
                    // 不持有共享锁调用设备API，GUI的Snapshot/Stop不必等驱动操作。
                    // 此处IAudioClient::Stop暂停消费并保留待播缓冲；继续不会从头解码。
                    lock.unlock();
                    output.Pause(); deviceStarted = false;
                    const UINT32 pausedPadding = output.Padding();
                    lock.lock();
                    if (stop_.load()) throw PlaybackCancelled();
                    snapshot_.playedFrames = snapshot_.submittedFrames - pausedPadding;
                    snapshot_.state = PlaybackState::Paused;
                    // 暂停保留当前块和设备缓冲；继续、停止或生产错误都能唤醒，不能只等“继续”。
                    changed_.wait(lock,
                    /**
                     * 功能：检查队列、暂停或停止状态，判断是否可以继续。
                     * 参数：无；外部状态由捕获列表提供。
                     * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
                     */
                    [&] { return stop_.load() || !paused_ || !producerError_.empty(); });
                    lastAdvance = std::chrono::steady_clock::now();
                    continue;
                }
                if (stop_.load()) throw PlaybackCancelled();
                snapshot_.state = PlaybackState::Playing;
                if (offset == current.frames && !queue_.empty()) {
                    current = std::move(queue_.front()); queue_.pop_front(); offset = 0;
                    changed_.notify_all();
                }
                // 自然结束需四项同时满足：生产结束、当前块用完、队列空、设备也已消费完。
                if (offset == current.frames && queue_.empty() && producerDone_ && padding == 0) break;
                const bool empty = deviceStarted && padding == 0 && offset == current.frames && queue_.empty() && !producerDone_;
                if (empty && !starving) ++snapshot_.starvationCount;
                starving = empty;
                if (!deviceStarted && offset == current.frames && padding == 0) {
                    // 首块尚未到就释放mutex等待数据、完成或控制请求，别在空队列上持续空转。
                    changed_.wait_for(lock, std::chrono::milliseconds(10),
                    /**
                     * 功能：检查队列、暂停或停止状态，判断是否可以继续。
                     * 参数：无；外部状态由捕获列表提供。
                     * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
                     */
                    [&] {
                        return stop_.load() || paused_ || producerDone_ || !queue_.empty();
                    });
                    continue;
                }
            }
            // 当前块可能比设备空位大，只交空位能容纳的部分；offset记住余下位置，下轮继续。
            const UINT32 available = output.Capacity() - padding;
            if (available && offset < current.frames) {
                const UINT32 count = std::min(available, static_cast<UINT32>(current.frames - offset));
                output.Write(current.samples.data() + offset * PlaybackChannels, count, volume_.load());
                offset += count;
                std::lock_guard lock(mutex_); snapshot_.submittedFrames += count;
            }
            if (!deviceStarted) { output.Start(); deviceStarted = true; }
            // 当前块已写完或设备无空位时等待事件/短超时，让出CPU并在下轮重新读取padding。
            if (available == 0 || offset == current.frames) output.Wait();
            const auto now = std::chrono::steady_clock::now();
            const int64_t played = Snapshot().playedFrames;
            if (played != lastPlayed) { lastPlayed = played; lastAdvance = now; }
            if (now - lastAdvance > std::chrono::seconds(10)) throw std::runtime_error("Playback made no progress for 10 seconds");
        }
        output.Pause(); // 自然结束必须先等padding=0；停止/异常则直接销毁并丢弃待播缓冲。
    } catch (const PlaybackCancelled&) { finalState = PlaybackState::Stopped; }
    catch (const std::exception& failure) { finalState = PlaybackState::Failed; error = failure.what(); }
    catch (...) { finalState = PlaybackState::Failed; error = "Unknown playback failure"; }
    // 消费端失败也要通知生产者退出，否则它可能永远堵在已满的队列上。
    // 条件变量的判定状态也必须在同一mutex下修改：即使stop是atomic，
    // 不加锁仍可能在“检查条件→真正睡眠”的间隙通知，导致漏唤醒。
    { std::lock_guard lock(mutex_); stop_.store(true); }
    changed_.notify_all();
    if (producer.joinable()) producer.join();
    {
        std::lock_guard lock(mutex_);
        if (!producerError_.empty()) { finalState = PlaybackState::Failed; error = producerError_; }
        queue_.clear(); snapshot_.state = finalState; snapshot_.message = error;
    }
}
}
