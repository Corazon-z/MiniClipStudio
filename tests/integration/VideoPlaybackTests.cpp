// 用途：验证音视频预览的解码、同步、跳转和停止。
#define NOMINMAX
#include "VideoPlaybackTests.h"
#include "../../src/playback/VideoPlayer.h"
#include "../../src/media/ffmpeg/PreviewInput.h"
#include "../../src/media/video/VideoPreview.h"
#include "../../src/media/audio/AudioPreview.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <thread>
using namespace miniclip;
namespace {

/**
 * 功能：验证测试条件，不成立时抛出带说明的异常。
 * 参数：value — 待验证的测试条件。
 * 参数：text — 待显示、转换或校验的文字；UTF-8与宽字符串按声明区分。
 * 返回：无返回值。
 */
void RequirePreview(bool value, const char* text) { if (!value) throw std::runtime_error(text); }
// 截止时间只管测试等待；超时后对象仍必须停止并真实join，不能把超时当退出。
template<class Predicate>
/**
 * 功能：等待预览测试条件成立，超时则失败。
 * 参数：done — 返回true表示测试条件已满足的函数。
 * 参数：text — 待显示、转换或校验的文字；UTF-8与宽字符串按声明区分。
 * 返回：无返回值。
 */
void AwaitPreview(Predicate done, const char* text) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!done()) {
        if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error(text);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

/**
 * 功能：检查视频会话是否已报告失败。
 * 参数：player — 被观察的播放会话；不转移所有权。
 * 返回：无返回值。
 */
void CheckVideoFailure(const VideoPlayer& player) {
    const auto status = player.Snapshot();
    if (status.state == PlaybackState::Failed) throw std::runtime_error(status.message);
}

/**
 * 功能：等待视频播放线程回收，并检查最终状态。
 * 参数：player — 被观察的播放会话；不转移所有权。
 * 返回：无返回值。
 */
void JoinVideo(VideoPlayer& player) {
    AwaitPreview(
    /**
     * 功能：检查并回收已结束的线程。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
     */
    [&] { CheckVideoFailure(player); return player.TryJoin(); }, "Video thread did not exit");
}
}

/**
 * 功能：分别解码预览音视频，输出可独立核对的数据。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 参数：seconds — 时间位置或时长，秒。
 * 参数：prefix — 输出路径或输出前缀；成品文件不得覆盖已有文件。
 * 返回：无返回值。
 */
void InspectPreviewDecoders(const std::wstring& file, double seconds, const std::wstring& prefix) {
    const std::filesystem::path jsonPath(prefix + L".json"), pcmPath(prefix + L".f32");
    RequirePreview(!std::filesystem::exists(jsonPath) && !std::filesystem::exists(pcmPath), "Preview inspection output already exists");
    std::atomic<bool> stop{false}; std::atomic<uint64_t> generation{7};
    PreviewReadControl control{stop, generation, 7};
    const PreviewSource source = ReadPreviewSource(file, control);
    const int64_t target = static_cast<int64_t>(std::llround(seconds * 1000000));
    std::ofstream json(jsonPath), pcm(pcmPath, std::ios::binary);
    RequirePreview(bool(json) && bool(pcm), "Cannot create preview inspection files");
    json.imbue(std::locale::classic());
    json << "{\"origin_us\":" << source.originUs << ",\"duration_us\":" << source.durationUs.value_or(-1)
        << ",\"video_stream\":" << source.videoStream << ",\"audio_stream\":" << source.audioStream << ",\"pictures\":[";
    bool first = true;
    const auto video = DecodePreviewVideo(source, target, control,
    /**
     * 功能：检查回调收到的数据，并记录测试观测。
     * 参数：picture — 本次交付的自有BGRA画面。
     * 返回：无返回值。
     */
    [&](PreviewPicture picture) {
        RequirePreview(picture.generation == 7 && !picture.bgra.empty(), "Invalid decoded preview picture");
        if (!first) json << ',';
        first = false;
        json << "{\"pts_us\":" << picture.ptsUs << ",\"duration_us\":" << picture.durationUs
            << ",\"width\":" << picture.width << ",\"height\":" << picture.height << ",\"blue\":" << int(picture.bgra[0]) << '}';
    });
    json << "],\"video_frames\":" << video.frames << ",\"video_end_us\":" << video.endUs;
    int64_t samples = 0, firstSample = -1, previousEnd = -1;
    if (source.audioStream >= 0) {
        const auto audio = DecodePreviewAudio(source, target, control,
        /**
         * 功能：接收PCM块，写入队列或测试输出。
         * 参数：block — 带样本位置及代次的自有PCM块。
         * 返回：无返回值。
         */
        [&](PreviewAudioBlock block) {
            RequirePreview(block.generation == 7 && block.frames > 0 && block.frames <= PreviewBlockFrames, "Invalid preview audio block");
            if (firstSample < 0) firstSample = block.startSample;
            RequirePreview(previousEnd < 0 || previousEnd == block.startSample, "PCM output timeline is discontinuous");
            previousEnd = block.startSample + block.frames;
            samples += block.frames;
            pcm.write(reinterpret_cast<const char*>(block.samples.data()), block.frames * PreviewChannels * sizeof(float));
            RequirePreview(bool(pcm), "Write inspected PCM failed");
        });
        json << ",\"audio_end_us\":" << audio.endUs;
    }
    json << ",\"audio_frames\":" << samples << ",\"first_sample\":" << firstSample << '}';
    json.close(); pcm.close();
    RequirePreview(bool(json) && bool(pcm), "Close preview inspection output failed");
    // 代次过期必须在碰不存在输入前就返回专用中断，不当成文件损坏。
    generation.store(8);
    bool interrupted = false;
    try { ReadPreviewSource(L"does-not-exist.nut", control); } catch (const PreviewInterrupted&) { interrupted = true; }
    RequirePreview(interrupted, "Superseded preview request was not rejected before input access");
    std::puts("PASS: actual preview decoder pixels/timestamps/PCM written for independent verification");
}

/**
 * 功能：验证播放、暂停、跳转及停止后的线程回收。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void TestVideoPlayback(const std::wstring& file) {
    VideoPlayer player;
    player.SetVolume(0);
    player.Start(file);
    AwaitPreview(
    /**
     * 功能：检查播放进度是否达到测试要求。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
     */
    [&] { CheckVideoFailure(player); return player.Snapshot().positionUs > 150000 && bool(player.TakePicture()); }, "Preview did not start");
    player.SetPaused(true);
    AwaitPreview(
    /**
     * 功能：检查播放是否进入暂停状态，或是否应结束等待。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
     */
    [&] { CheckVideoFailure(player); return player.Snapshot().state == PlaybackState::Paused; }, "Preview pause was not acknowledged");
    const auto paused = player.Snapshot();
    std::this_thread::sleep_for(std::chrono::milliseconds(180));
    RequirePreview(player.Snapshot().positionUs == paused.positionUs, "Paused master clock advanced");
    auto seekAndCheck =
    /**
     * 功能：检查回调收到的数据，并记录测试观测。
     * 参数：target — 测试跳转位置，秒。
     * 返回：无返回值。
     */
    [&](double target) {
        const uint64_t gen = player.Seek(target);
        RequirePreview(!player.TakePicture(), "Seek left an old picture visible");
        std::shared_ptr<const PreviewPicture> picture;
        AwaitPreview(
        /**
         * 功能：检查队列、暂停或停止状态，判断是否可以继续。
         * 参数：无；外部状态由捕获列表提供。
         * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
         */
        [&] {
            CheckVideoFailure(player);
            picture = player.TakePicture();
            const auto state = player.Snapshot();
            return state.acknowledgedGeneration == gen && !state.seeking && picture && picture->generation == gen;
        }, "Paused seek did not publish target generation");
        const int64_t targetUs = static_cast<int64_t>(std::llround(target * 1000000));
        RequirePreview(picture->ptsUs <= targetUs && targetUs < picture->ptsUs + picture->durationUs, "Seek did not choose the picture covering target");
        RequirePreview(player.Snapshot().state == PlaybackState::Paused, "Paused seek unexpectedly resumed");
        std::printf("SEEK generation=%llu target=%lld picture=%lld duration=%lld\n", static_cast<unsigned long long>(gen),
            static_cast<long long>(targetUs), static_cast<long long>(picture->ptsUs), static_cast<long long>(picture->durationUs));
    };
    seekAndCheck(1.10);
    // 连续替换时只允许最后一个目标成为当前图；旧EOF、旧帧、旧读取均须失效。
    player.Seek(0.4); player.Seek(2.3); seekAndCheck(1.7);
    player.SetPaused(false);
    AwaitPreview(
    /**
     * 功能：检查播放进度是否达到测试要求。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
     */
    [&] { CheckVideoFailure(player); player.TakePicture(); return player.Snapshot().positionUs > 1800000; }, "Preview resume did not advance");
    player.Stop(); JoinVideo(player);
    RequirePreview(player.Snapshot().state == PlaybackState::Stopped, "Preview stop failed");
    // 从结尾前播放到EOF，检查时钟/双轨尾部都能收完，再从自然结束状态跳回前面。
    const double duration = paused.durationUs.value_or(4000000) / 1000000.0;
    player.Start(file, {}, std::max(0.0, duration - 0.6));
    JoinVideo(player);
    const auto ended = player.Snapshot();
    RequirePreview(ended.state == PlaybackState::Completed, "Preview natural EOF failed");
    RequirePreview(ended.durationUs && ended.positionUs >= *ended.durationUs - 1000, "Preview completed before device clock covered media tail");
    RequirePreview(ended.videoQueueHighWater <= VideoPlayer::VideoCapacity && ended.audioQueueHighWater <= VideoPlayer::AudioCapacity, "Unbounded preview queues");
    player.Seek(0.6);
    AwaitPreview(
    /**
     * 功能：检查播放进度是否达到测试要求。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
     */
    [&] { CheckVideoFailure(player); player.TakePicture(); return player.Snapshot().positionUs > 700000; }, "Seek after EOF failed");
    player.Stop(); JoinVideo(player);
    // 在打开输入时连续seek再停止，检查metadata读取被代次中断时会重试最新请求，而非结束新会话。
    player.Start(file); player.Seek(2.0); player.Seek(0.3); player.Stop(); JoinVideo(player);
    RequirePreview(player.Snapshot().state == PlaybackState::Stopped, "Seek/stop during opening failed");
    // 消费端发布回调失败时，也必须唤醒满队列生产者并真实回收。
    player.Start(file,
    /**
     * 功能：故意抛出测试异常，验证调用方的资源回收。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：无返回值。
     */
    [] { throw std::runtime_error("Intentional preview callback failure"); });
    AwaitPreview(
    /**
     * 功能：检查并回收已结束的线程。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
     */
    [&] { return player.TryJoin(); }, "Preview failure did not join workers");
    RequirePreview(player.Snapshot().state == PlaybackState::Failed, "Preview callback failure was hidden");
    std::printf("PASS video playback; audio_master=%d; scheduled=%lld; schedule_lateness_us=%lld; queues=%zu/%zu; position_us=%lld\n",
        ended.audioMaster, static_cast<long long>(ended.scheduledFrames), static_cast<long long>(ended.maxScheduleLatenessUs),
        ended.videoQueueHighWater, ended.audioQueueHighWater, static_cast<long long>(ended.positionUs));
}

/**
 * 功能：播放已知素材并打印队列、时钟和绘制统计。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void MeasureVideoPlayback(const std::wstring& file) {
    VideoPlayer player; player.SetVolume(0); player.Start(file);
    int64_t observations = 0, maxMailboxLate = 0;
    const auto started = std::chrono::steady_clock::now();
    AwaitPreview(
    /**
     * 功能：检查并回收已结束的线程。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：true表示满足本次继续或结束等待的条件，false表示继续等待。
     */
    [&] {
        CheckVideoFailure(player);
        const auto picture = player.TakePicture();
        const auto status = player.Snapshot();
        if (picture && picture->generation == status.generation && !status.seeking) {
            ++observations;
            if (!picture->finalFrame) maxMailboxLate = std::max(maxMailboxLate,
                std::max<int64_t>(0, status.positionUs - picture->ptsUs - picture->durationUs));
        }
        return player.TryJoin();
    }, "Complete preview did not finish within deadline");
    const auto ended = player.Snapshot();
    RequirePreview(ended.state == PlaybackState::Completed, "Measured preview did not complete");
    RequirePreview(ended.durationUs && ended.positionUs >= *ended.durationUs - 1000, "Hardware clock did not cover submitted tail");
    RequirePreview(ended.videoQueueHighWater <= VideoPlayer::VideoCapacity && ended.audioQueueHighWater <= VideoPlayer::AudioCapacity, "Preview buffering exceeded capacity");
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("PREVIEW_MEASURE_BEGIN\n{\"audio_master\":%d,\"duration_us\":%lld,\"position_us\":%lld,\"prepared_frames\":%lld,"
        "\"scheduled_frames\":%lld,\"dropped_frames\":%lld,\"submitted_audio_frames\":%lld,\"silence_frames\":%lld,"
        "\"late_audio_frames\":%lld,\"video_queue\":%zu,\"audio_queue\":%zu,\"schedule_lateness_us\":%lld,"
        "\"mailbox_lateness_us\":%lld,\"observations\":%lld,\"starvation_intervals\":%llu,\"wall_seconds\":%.6f}\nPREVIEW_MEASURE_END\n",
        ended.audioMaster, static_cast<long long>(ended.durationUs.value_or(-1)), static_cast<long long>(ended.positionUs),
        static_cast<long long>(ended.decodedVideoFrames), static_cast<long long>(ended.scheduledFrames), static_cast<long long>(ended.droppedFrames),
        static_cast<long long>(ended.submittedAudioFrames), static_cast<long long>(ended.insertedSilenceFrames), static_cast<long long>(ended.lateAudioFrames),
        ended.videoQueueHighWater, ended.audioQueueHighWater, static_cast<long long>(ended.maxScheduleLatenessUs),
        static_cast<long long>(maxMailboxLate), static_cast<long long>(observations), static_cast<unsigned long long>(ended.starvationIntervals), wall);
}
