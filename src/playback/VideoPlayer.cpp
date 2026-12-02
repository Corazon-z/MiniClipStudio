// 用途：按共同时间协调音视频预览、暂停、跳转和停止。
#define NOMINMAX
#include "VideoPlayer.h"
#include "../media/ffmpeg/PreviewInput.h"
#include "../media/video/VideoPreview.h"
#include "../media/audio/AudioPreview.h"
#include "../platform/windows/output/WasapiOutput.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace miniclip {
namespace {

/**
 * 功能：检查秒数范围，并换算为整数微秒。
 * 参数：seconds — 时间位置或时长，秒。
 * 返回：校验后的整数微秒位置。
 */
int64_t Microseconds(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0 || seconds > 86400)
        throw std::invalid_argument("Preview time must be finite and within 0..86400 seconds");
    return static_cast<int64_t>(std::llround(seconds * 1000000));
}

/**
 * 功能：把微秒位置向上取整为48kHz音频帧位置。
 * 参数：us — 时间位置，微秒。
 * 返回：向上取整的48kHz音频帧位置。
 */
int64_t SamplesAt(int64_t us) { return av_rescale_rnd(us, PreviewRate, 1000000, AV_ROUND_UP); }

/**
 * 功能：把48kHz音频帧位置换算为微秒。
 * 参数：samples — 48kHz音频帧数。
 * 返回：对应的微秒位置。
 */
int64_t TimeAt(int64_t samples) { return av_rescale_q(samples, AVRational{1, PreviewRate}, AVRational{1, 1000000}); }
}

/**
 * 功能：停止预览并回收全部工作线程。
 * 参数：无。
 * 返回：无（析构函数）。
 */
VideoPlayer::~VideoPlayer() { Shutdown(); }

/**
 * 功能：初始化新播放请求，并启动后台播放线程。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 参数：frameReady — 可选的新画面通知；调用方只应发送轻量通知，勿阻塞生产线程。
 * 参数：seconds — 时间位置或时长，秒。
 * 参数：paused — true表示暂停，false表示继续。
 * 返回：无返回值。
 */
void VideoPlayer::Start(const std::wstring& file, std::function<void()> frameReady, double seconds, bool paused) {
    const int64_t target = Microseconds(seconds);
    if (worker_.joinable()) throw std::logic_error("Join previous video playback before restarting");
    {
        std::lock_guard lock(mutex_);
        stop_.store(false); noticePending_.store(false);
        const uint64_t gen = generation_.fetch_add(1) + 1;
        targetUs_ = target; paused_ = paused; lastFile_ = file; frameReady_ = std::move(frameReady);
        video_.clear(); audio_.clear(); picture_.reset(); failure_.clear();
        videoDone_ = audioDone_ = 0; videoEndUs_ = audioEndUs_ = target;
        snapshot_ = {}; snapshot_.state = PlaybackState::Opening; snapshot_.generation = gen;
        snapshot_.positionUs = snapshot_.requestedUs = target; snapshot_.seeking = true;
    }
    try { worker_ = std::thread(&VideoPlayer::Run, this, file); }
    catch (...) { std::lock_guard lock(mutex_); snapshot_.state = PlaybackState::Failed; throw; }
}

/**
 * 功能：发布暂停或继续请求，由播放线程操作设备。
 * 参数：paused — true表示暂停，false表示继续。
 * 返回：无返回值。
 */
void VideoPlayer::SetPaused(bool paused) {
    { std::lock_guard lock(mutex_); paused_ = paused; }
    changed_.notify_all();
}

/**
 * 功能：请求跳转并更新代次，使旧队列和画面失效。
 * 参数：seconds — 时间位置或时长，秒。
 * 返回：新请求的代次编号；跳转由后台继续完成。
 */
uint64_t VideoPlayer::Seek(double seconds) {
    int64_t target = Microseconds(seconds);
    if (!worker_.joinable()) {
        std::wstring file; std::function<void()> callback; bool paused;
        {
            std::lock_guard lock(mutex_);
            if (snapshot_.state != PlaybackState::Completed) throw std::logic_error("Open a video before seeking");
            file = lastFile_; callback = frameReady_; paused = paused_;
            if (snapshot_.durationUs) target = std::min(target, std::max<int64_t>(0, *snapshot_.durationUs - 1));
        }
        Start(file, std::move(callback), target / 1000000.0, paused);
        return generation_.load();
    }
    uint64_t gen;
    {
        std::lock_guard lock(mutex_);
        if (stop_.load() || PlaybackFinished(snapshot_.state)) throw std::logic_error("Wait for video thread cleanup before seeking again");
        if (snapshot_.durationUs) target = std::min(target, std::max<int64_t>(0, *snapshot_.durationUs - 1));
        gen = generation_.fetch_add(1) + 1;
        targetUs_ = target; video_.clear(); audio_.clear(); picture_.reset();
        videoDone_ = audioDone_ = 0; videoEndUs_ = audioEndUs_ = target; failure_.clear();
        snapshot_.generation = gen; snapshot_.requestedUs = snapshot_.positionUs = target;
        snapshot_.seeking = true; snapshot_.state = PlaybackState::Opening;
        snapshot_.lastPictureUs = -1;
    }
    changed_.notify_all();
    return gen;
}

/**
 * 功能：发出合作停止请求，实际退出由工作线程完成。
 * 参数：无。
 * 返回：无返回值。
 * 注意：只提出请求，不保证线程已退出；销毁前还须真实join。
 */
void VideoPlayer::Stop() {
    {
        std::lock_guard lock(mutex_);
        stop_.store(true);
        if (snapshot_.state != PlaybackState::Idle && !PlaybackFinished(snapshot_.state)) snapshot_.state = PlaybackState::Stopping;
    }
    changed_.notify_all();
}

/**
 * 功能：设置后续提交样本的音量，不修改系统总音量。
 * 参数：volume — 音量增益，0为静音、1为原音量。
 * 返回：无返回值。
 */
void VideoPlayer::SetVolume(float volume) {
    if (!std::isfinite(volume) || volume < 0 || volume > 1) throw std::invalid_argument("Video volume must be 0..1");
    volume_.store(volume);
}

/**
 * 功能：在锁保护下复制一份一致的会话状态。
 * 参数：无。
 * 返回：VideoPlaybackSnapshot状态副本，不借用可变的内部状态。
 */
VideoPlaybackSnapshot VideoPlayer::Snapshot() const { std::lock_guard lock(mutex_); return snapshot_; }

/**
 * 功能：取得最新画面的共享所有权，不借用临时像素地址。
 * 参数：无。
 * 返回：当前可用画面的共享智能指针；无可用画面或代次不符时为空。
 * 注意：像素由共享智能指针保活，调用方不要另行释放裸地址。
 */
std::shared_ptr<const PreviewPicture> VideoPlayer::TakePicture() {
    std::lock_guard lock(mutex_); noticePending_.store(false);
    return picture_ && picture_->generation == generation_.load() ? picture_ : nullptr;
}

/**
 * 功能：记录当前代画面实际完成绘制的次数和迟到量。
 * 参数：gen — 画面所属的播放请求代次。
 * 参数：ptsUs — 画面显示时间，微秒。
 * 参数：durationUs — 画面持续时间，微秒。
 * 返回：无返回值。
 */
void VideoPlayer::ReportPainted(uint64_t gen, int64_t ptsUs, int64_t durationUs) {
    std::lock_guard lock(mutex_);
    if (gen != generation_.load() || !picture_ || picture_->ptsUs != ptsUs) return;
    ++snapshot_.paintedFrames;
    if (!picture_->finalFrame) snapshot_.maxPaintLatenessUs = std::max(snapshot_.maxPaintLatenessUs,
        std::max<int64_t>(0, snapshot_.positionUs - ptsUs - durationUs));
}

/**
 * 功能：零等待检查工作线程，确认退出后再回收。
 * 参数：无。
 * 返回：线程已退出并回收时为true；否则为false。
 */
bool VideoPlayer::TryJoin() {
    if (!worker_.joinable()) return false;
    const DWORD state = WaitForSingleObject(worker_.native_handle(), 0);
    if (state == WAIT_TIMEOUT) return false;
    if (state != WAIT_OBJECT_0) throw std::runtime_error("Cannot inspect video playback thread");
    worker_.join(); return true;
}

/**
 * 功能：请求停止并等待线程真正退出，完成退出兜底。
 * 参数：无。
 * 返回：无返回值。
 */
void VideoPlayer::Shutdown() { Stop(); if (worker_.joinable()) worker_.join(); }

/**
 * 功能：独立解码视频，按代次交付到有界画面队列。
 * 参数：source — 自有预览源信息，包含所选轨道和共同时间原点。
 * 返回：无返回值。
 */
void VideoPlayer::ProduceVideo(PreviewSource source) {
    while (!stop_.load()) {
        uint64_t gen; int64_t target;
        { std::lock_guard lock(mutex_); gen = generation_.load(); target = targetUs_; }
        try {
            const auto result = DecodePreviewVideo(source, target, {stop_, generation_, gen},
            /**
             * 功能：检查队列是否可写，或停止/换代是否需要打破等待。
             * 参数：value — 本次交付的自有BGRA画面。
             * 返回：无返回值。
             */
            [&](PreviewPicture value) {
                auto picture = std::make_shared<const PreviewPicture>(std::move(value));
                std::unique_lock lock(mutex_);
                changed_.wait(lock,
                /**
                 * 功能：检查队列是否可写，或停止/换代是否需要打破等待。
                 * 参数：无；外部状态由捕获列表提供。
                 * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
                 */
                [&] { return stop_.load() || generation_.load() != gen || video_.size() < VideoCapacity; });
                if (stop_.load() || generation_.load() != gen) throw PreviewInterrupted();
                videoEndUs_ = std::max(videoEndUs_, picture->ptsUs + picture->durationUs);
                video_.push_back(std::move(picture)); ++snapshot_.decodedVideoFrames;
                snapshot_.videoQueueHighWater = std::max(snapshot_.videoQueueHighWater, video_.size());
                lock.unlock(); changed_.notify_all();
            });
            std::lock_guard lock(mutex_);
            if (gen == generation_.load()) { videoDone_ = gen; videoEndUs_ = std::max(videoEndUs_, result.endUs); }
        } catch (const PreviewInterrupted&) {
        } catch (const std::exception& error) {
            std::lock_guard lock(mutex_);
            if (gen == generation_.load() && !stop_.load()) failure_ = error.what();
        } catch (...) { std::lock_guard lock(mutex_); if (gen == generation_.load() && !stop_.load()) failure_ = "Unknown video decoder failure"; }
        changed_.notify_all();
        std::unique_lock lock(mutex_);
        changed_.wait(lock,
        /**
         * 功能：检查停止、跳转换代或失败是否需要打破等待。
         * 参数：无；外部状态由捕获列表提供。
         * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
         */
        [&] { return stop_.load() || generation_.load() != gen || !failure_.empty(); });
        if (!failure_.empty()) return;
    }
}

/**
 * 功能：独立解码音轨，按代次交付到有界PCM队列。
 * 参数：source — 自有预览源信息，包含所选轨道和共同时间原点。
 * 返回：无返回值。
 */
void VideoPlayer::ProduceAudio(PreviewSource source) {
    while (!stop_.load()) {
        uint64_t gen; int64_t target;
        { std::lock_guard lock(mutex_); gen = generation_.load(); target = targetUs_; }
        try {
            const auto result = DecodePreviewAudio(source, target, {stop_, generation_, gen},
            /**
             * 功能：检查队列是否可写，或停止/换代是否需要打破等待。
             * 参数：block — 带样本位置及代次的自有PCM块。
             * 返回：无返回值。
             */
            [&](PreviewAudioBlock block) {
                std::unique_lock lock(mutex_);
                changed_.wait(lock,
                /**
                 * 功能：检查队列是否可写，或停止/换代是否需要打破等待。
                 * 参数：无；外部状态由捕获列表提供。
                 * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
                 */
                [&] { return stop_.load() || generation_.load() != gen || audio_.size() < AudioCapacity; });
                if (stop_.load() || generation_.load() != gen) throw PreviewInterrupted();
                audioEndUs_ = std::max(audioEndUs_, TimeAt(block.startSample + block.frames));
                audio_.push_back(std::move(block));
                snapshot_.audioQueueHighWater = std::max(snapshot_.audioQueueHighWater, audio_.size());
                lock.unlock(); changed_.notify_all();
            });
            std::lock_guard lock(mutex_);
            if (gen == generation_.load()) { audioDone_ = gen; audioEndUs_ = std::max(audioEndUs_, result.endUs); }
        } catch (const PreviewInterrupted&) {
        } catch (const std::exception& error) {
            std::lock_guard lock(mutex_);
            if (gen == generation_.load() && !stop_.load()) failure_ = error.what();
        } catch (...) { std::lock_guard lock(mutex_); if (gen == generation_.load() && !stop_.load()) failure_ = "Unknown audio decoder failure"; }
        changed_.notify_all();
        std::unique_lock lock(mutex_);
        changed_.wait(lock,
        /**
         * 功能：检查停止、跳转换代或失败是否需要打破等待。
         * 参数：无；外部状态由捕获列表提供。
         * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
         */
        [&] { return stop_.load() || generation_.load() != gen || !failure_.empty(); });
        if (!failure_.empty()) return;
    }
}

/**
 * 功能：发布当前代画面，合并通知并记录时钟观测。
 * 参数：picture — 共享拥有像素的画面；发布后由智能指针管理寿命。
 * 参数：clockUs — 当前播放时钟位置，微秒。
 * 返回：无返回值。
 */
void VideoPlayer::Publish(std::shared_ptr<const PreviewPicture> picture, int64_t clockUs) {
    bool notify = false;
    {
        std::lock_guard lock(mutex_);
        if (picture->generation != generation_.load() || stop_.load()) return;
        picture_ = std::move(picture); snapshot_.lastPictureUs = picture_->ptsUs; ++snapshot_.scheduledFrames;
        if (!picture_->finalFrame) snapshot_.maxScheduleLatenessUs = std::max(snapshot_.maxScheduleLatenessUs,
            std::max<int64_t>(0, clockUs - picture_->ptsUs - picture_->durationUs));
        notify = !noticePending_.exchange(true);
    }
    if (notify && frameReady_) frameReady_();
}

/**
 * 功能：消费有限队列，驱动设备输出并更新播放状态。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void VideoPlayer::Run(std::wstring file) {
    std::thread videoProducer, audioProducer;
    PlaybackState finalState = PlaybackState::Completed;
    std::string error;
    try {
        PreviewSource source;
        for (;;) {
            const uint64_t opening = generation_.load();
            try { source = ReadPreviewSource(file, {stop_, generation_, opening}); break; }
            catch (const PreviewInterrupted&) { if (stop_.load()) throw; }
        }
        {
            std::lock_guard lock(mutex_);
            snapshot_.durationUs = source.durationUs; snapshot_.audioMaster = source.audioStream >= 0;
            if (source.durationUs) targetUs_ = std::min(targetUs_, std::max<int64_t>(0, *source.durationUs - 1));
        }
        std::unique_ptr<WasapiOutput> output;
        if (source.audioStream >= 0) { output = std::make_unique<WasapiOutput>(); output->Open(); output->EnableClock(); }
        videoProducer = std::thread(&VideoPlayer::ProduceVideo, this, source);
        if (output) audioProducer = std::thread(&VideoPlayer::ProduceAudio, this, source);
        uint64_t gen = 0;
        int64_t baseUs = 0, clockUs = 0, submittedSample = 0;
        bool running = false, ready = false;
        auto wallStarted = std::chrono::steady_clock::now();
        auto lastProgress = wallStarted;
        int64_t lastClock = -1;
        PreviewAudioBlock current;
        int offset = 0;
        std::array<float, PreviewBlockFrames * PreviewChannels> silence{};
        for (;;) {
            if (stop_.load()) throw PreviewInterrupted();
            if (generation_.load() != gen) {
                // 旧Write至此已返回；同一线程Stop/Reset后才允许新代次向设备写入。
                if (output) output->ResetStopped();
                std::lock_guard lock(mutex_);
                gen = generation_.load(); clockUs = baseUs = targetUs_; submittedSample = SamplesAt(baseUs);
                current = {}; offset = 0; running = ready = false; lastClock = -1;
                wallStarted = lastProgress = std::chrono::steady_clock::now();
            }
            bool paused, audioDone, videoDone; int64_t endUs;
            {
                std::unique_lock lock(mutex_);
                if (!failure_.empty()) throw std::runtime_error(failure_);
                if (generation_.load() != gen) continue;
                paused = paused_; audioDone = !output || audioDone_ == gen; videoDone = videoDone_ == gen;
                endUs = std::max(videoEndUs_, audioEndUs_);
                if (audioDone && videoDone && endUs > 0) snapshot_.durationUs = endUs;
                if (!ready) {
                    const bool videoReady = !video_.empty() || videoDone;
                    const bool audioReady = !output || !audio_.empty() || audioDone;
                    if (!videoReady || !audioReady) {
                        changed_.wait_for(lock, std::chrono::milliseconds(10));
                        continue;
                    }
                    ready = true; snapshot_.acknowledgedGeneration = gen; snapshot_.seeking = false;
                }
            }
            if (output) {
                if (paused && running) { output->Pause(); running = false; }
                clockUs = std::min(baseUs + static_cast<int64_t>(std::llround(output->ClockSeconds() * 1000000)), TimeAt(submittedSample));
            } else {
                const auto now = std::chrono::steady_clock::now();
                if (running) clockUs = baseUs + std::chrono::duration_cast<std::chrono::microseconds>(now - wallStarted).count();
                if (paused && running) { baseUs = clockUs; running = false; }
                if (!paused && !running) { wallStarted = now; baseUs = clockUs; running = true; }
            }
            if (generation_.load() != gen) continue;
            std::shared_ptr<const PreviewPicture> due;
            {
                std::lock_guard lock(mutex_);
                if (generation_.load() != gen) continue;
                snapshot_.positionUs = clockUs; snapshot_.state = paused ? PlaybackState::Paused : PlaybackState::Playing;
                while (!video_.empty() && video_.front()->ptsUs <= clockUs) {
                    if (due) ++snapshot_.droppedFrames;
                    due = std::move(video_.front()); video_.pop_front();
                }
                changed_.notify_all();
            }
            if (due) Publish(std::move(due), clockUs);
            if (paused) {
                std::unique_lock lock(mutex_);
                changed_.wait(lock,
                /**
                 * 功能：检查停止、跳转换代或失败是否需要打破等待。
                 * 参数：无；外部状态由捕获列表提供。
                 * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
                 */
                [&] { return stop_.load() || generation_.load() != gen || !paused_ || !failure_.empty(); });
                lastProgress = std::chrono::steady_clock::now();
                continue;
            }
            if (output) {
                UINT32 padding = output->Padding();
                {
                    std::lock_guard lock(mutex_);
                    audioDone = audioDone_ == gen; videoDone = videoDone_ == gen;
                    endUs = std::max(videoEndUs_, audioEndUs_);
                }
                // 真正断粮时先冻结/清设备再以已提交内容末尾重锚，不能把设备空转当成源内容已经播放。
                // padding归零后声音可能仍在设备管线中。必须等IAudioClock覆盖已提交内容，才能重缓冲或结束。
                if (running && padding == 0 && clockUs >= TimeAt(submittedSample) - 1000
                    && !(audioDone && videoDone && clockUs >= endUs - 1000)) {
                    output->ResetStopped(); running = false; baseUs = clockUs = TimeAt(submittedSample);
                    std::lock_guard lock(mutex_); ++snapshot_.starvationIntervals;
                }
                UINT32 available = output->Capacity() - padding;
                while (available && generation_.load() == gen && !stop_.load()) {
                    {
                        std::lock_guard lock(mutex_);
                        if (offset == current.frames && !audio_.empty()) {
                            current = std::move(audio_.front()); audio_.pop_front(); offset = 0; changed_.notify_all();
                        }
                        audioDone = audioDone_ == gen; videoDone = videoDone_ == gen;
                        endUs = std::max(videoEndUs_, audioEndUs_);
                    }
                    if (offset < current.frames && current.generation != gen) { current = {}; offset = 0; continue; }
                    const int64_t next = current.startSample + offset;
                    if (offset < current.frames && next < submittedSample) {
                        const int skip = static_cast<int>(std::min<int64_t>(current.frames - offset, submittedSample - next));
                        offset += skip; std::lock_guard lock(mutex_); snapshot_.lateAudioFrames += skip; continue;
                    }
                    bool zero = offset == current.frames || next > submittedSample;
                    int64_t count = std::min<UINT32>(available, PreviewBlockFrames);
                    if (offset < current.frames) count = std::min<int64_t>(count, zero ? next - submittedSample : current.frames - offset);
                    else if (!audioDone) break; // 暂时缺数据先等生产者，不无限填静音掩盖解码迟到。
                    // 已知声音结束后，只补到已经准备好的画面末尾，不能提前多写一整个设备缓冲的静音。
                    if (audioDone) count = std::min<int64_t>(count, std::max<int64_t>(0, SamplesAt(endUs) - submittedSample));
                    if (!count) break;
                    if (generation_.load() != gen) break;
                    output->Write(zero ? silence.data() : current.samples.data() + offset * PreviewChannels,
                        static_cast<UINT32>(count), volume_.load());
                    submittedSample += count; available -= static_cast<UINT32>(count);
                    if (!zero) offset += static_cast<int>(count);
                    {
                        std::lock_guard lock(mutex_);
                        if (generation_.load() == gen) { snapshot_.submittedAudioFrames += count; if (zero) snapshot_.insertedSilenceFrames += count; }
                    }
                }
                if (!running && output->Padding() > 0 && generation_.load() == gen && !stop_.load()) { output->Start(); running = true; }
            }
            bool complete;
            {
                std::lock_guard lock(mutex_);
                complete = generation_.load() == gen && videoDone_ == gen && (!output || audioDone_ == gen)
                    && video_.empty() && (!output || (audio_.empty() && offset == current.frames))
                    && clockUs >= std::max(videoEndUs_, audioEndUs_) - 1000;
            }
            if (complete && (!output || output->Padding() == 0)) {
                std::lock_guard lock(mutex_);
                if (gen == generation_.load() && !stop_.load()) {
                    snapshot_.state = PlaybackState::Completed; snapshot_.positionUs = clockUs;
                    snapshot_.durationUs = std::max(videoEndUs_, audioEndUs_);
                    stop_.store(true); break;
                }
            }
            const auto now = std::chrono::steady_clock::now();
            if (clockUs != lastClock) { lastClock = clockUs; lastProgress = now; }
            if (now - lastProgress > std::chrono::seconds(10)) throw std::runtime_error("Preview clock made no progress for 10 seconds");
            if (output && running) output->Wait();
            else { std::unique_lock lock(mutex_); changed_.wait_for(lock, std::chrono::milliseconds(5)); }
        }
        if (output) output->Pause();
    } catch (const PreviewInterrupted&) { finalState = PlaybackState::Stopped; }
    catch (const std::exception& failure) { finalState = PlaybackState::Failed; error = failure.what(); }
    catch (...) { finalState = PlaybackState::Failed; error = "Unknown video playback failure"; }
    // 同一mutex内置停止再通知，生产者即使正准备休眠也不会漏掉这次结束请求。
    { std::lock_guard lock(mutex_); stop_.store(true); }
    changed_.notify_all();
    if (videoProducer.joinable()) videoProducer.join();
    if (audioProducer.joinable()) audioProducer.join();
    {
        std::lock_guard lock(mutex_);
        if (!failure_.empty()) { finalState = PlaybackState::Failed; error = failure_; }
        video_.clear(); audio_.clear(); snapshot_.state = finalState; snapshot_.seeking = false; snapshot_.message = error;
    }
}
}
