// 这个模块建立整部作品的编码器，再逐段打开源文件、裁剪、转换和提交。
#define NOMINMAX
#include "TimelineExport.h"
#include "TranscodeTiming.h"
#include "../media/encode/TranscodeTrack.h"
#include <array>
extern "C" {
#include <libavutil/audio_fifo.h>
}

namespace miniclip {
namespace {
constexpr int SampleRate = 48000;
constexpr int SamplesPerVideoFrame = SampleRate / TimelineFps;
constexpr AVRational VideoFrameTime{1, TimelineFps};

/// 功能：检查后台取消；参数：flag — 借用标志或 nullptr；返回：无，取消时抛异常。
void CheckCancelled(const std::atomic<bool>* flag) { if (flag && flag->load()) throw TranscodeCancelled(); }

/// 功能：将取消标志提供给 FFmpeg 阻塞输入；参数：state — 注册的标志；返回：非零表示中断。
int InterruptTimeline(void* state) {
    const auto* flag = static_cast<const std::atomic<bool>*>(state);
    return flag && flag->load();
}

/// 功能：找到动态视频轨和首音轨；参数：format — 借用的输入；返回：借用轨道，缺失项为空。
std::pair<const AVStream*, const AVStream*> SelectStreams(const AVFormatContext* format) {
    const AVStream* video = nullptr;
    const AVStream* audio = nullptr;
    for (unsigned i = 0; i < format->nb_streams; ++i) {
        const auto* stream = format->streams[i];
        if (!video && stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC))
            video = stream;
        if (!audio && stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) audio = stream;
    }
    return {video, audio};
}

/// 功能：查询片段使用的动态视频信息；参数：asset — 项目中的素材；返回：借用的轨道，缺失时为空。
const MediaStreamInfo* VideoMetadata(const EditorAsset& asset) {
    if (!asset.media) return nullptr;
    for (const auto& stream : asset.media->streams)
        if (stream.type == "video" && !stream.attachedPicture) return &stream;
    return nullptr;
}

// AAC 一块通常需要 1024 个样本。队列跨片段保留不足一块的尾巴，让整片只启动一次 AAC 编码器。
class TimelineAudio {
public:
    /// 功能：分配短音频队列、工作帧和静音帧；参数：encoder、metrics — 借用的编码器与统计；返回：无。
    TimelineAudio(Mp4TrackEncoder& encoder, TranscodeMetrics& metrics)
        : encoder_(encoder), metrics_(metrics), block_(NewAudioBlock()), silence_(NewAudioBlock()),
          fifo_(av_audio_fifo_alloc(encoder.Context().sample_fmt, 2, encoder.Context().frame_size * 2), av_audio_fifo_free) {
        if (!fifo_) throw std::bad_alloc();
        Check(av_samples_set_silence(silence_->extended_data, 0, silence_->nb_samples, 2, encoder.Context().sample_fmt),
            "Clear timeline silence samples");
    }

    /// 功能：设置本片段应占用的样本数；参数：frames — 片段的作品帧数；返回：无。
    void BeginClip(int64_t frames) { clipSamples_ = 0; clipLimit_ = frames * SamplesPerVideoFrame; }

    /// 功能：按片段内 PTS 写入规范化声音、填间隙并处理重叠；参数：frame — 借用的 FLTP 音频帧；返回：无。
    void Append(const AVFrame* frame) {
        ExtendTo(frame->pts);
        const auto skipped = (std::max)(int64_t{0}, clipSamples_ - frame->pts);
        const auto count = (std::min)(int64_t{frame->nb_samples} - skipped, clipLimit_ - clipSamples_);
        if (count > 0) WriteSamples(frame, static_cast<int>(skipped), static_cast<int>(count));
    }

    /// 功能：按目标补静音，最多补至本段长度；参数：relativeSample — 片段内样本位置；返回：无。
    void ExtendTo(int64_t relativeSample) {
        const auto end = (std::min)(relativeSample, clipLimit_);
        while (clipSamples_ < end) {
            const auto count = (std::min)(int64_t{silence_->nb_samples}, end - clipSamples_);
            WriteSamples(silence_.get(), 0, static_cast<int>(count));
        }
    }

    /// 功能：补齐此段音轨；参数：无；返回：无。
    void EndClip() { ExtendTo(clipLimit_); }

    /// 功能：写掉最后不足整块的真实样本；参数：无；返回：无。
    void Finish() {
        const int remaining = av_audio_fifo_size(fifo_.get());
        if (remaining) EncodeBlock(remaining);
    }

private:
    /// 功能：申请一个 FLTP 双声道工作帧；参数：无；返回：独占帧。
    Frame NewAudioBlock() const {
        auto frame = NewFrame();
        const auto& config = encoder_.Context();
        frame->format = config.sample_fmt;
        frame->sample_rate = config.sample_rate;
        frame->nb_samples = config.frame_size;
        Check(av_channel_layout_copy(&frame->ch_layout, &config.ch_layout), "Set timeline audio layout");
        Check(av_frame_get_buffer(frame.get(), 0), "Allocate timeline audio samples");
        return frame;
    }

    /// 功能：把帧中的指定样本送入短队列；参数：frame、offset、count — 借用帧、起点和数量；返回：无。
    void WriteSamples(const AVFrame* frame, int offset, int count) {
        const auto bytes = static_cast<std::size_t>(offset) * sizeof(float);
        std::array<void*, 2> planes{frame->extended_data[0] + bytes, frame->extended_data[1] + bytes};
        const int written = av_audio_fifo_write(fifo_.get(), planes.data(), count);
        Check(written, "Queue timeline audio samples");
        if (written != count) throw std::runtime_error("时间轴声音写入不完整。");
        clipSamples_ += count;
        const int blockSize = encoder_.Context().frame_size;
        while (av_audio_fifo_size(fifo_.get()) >= blockSize) EncodeBlock(blockSize);
    }

    /// 功能：从队列编码一块连续音频；参数：count — 每声道样本数；返回：无。
    void EncodeBlock(int count) {
        block_->nb_samples = count;
        Check(av_frame_make_writable(block_.get()), "Make timeline audio frame writable");
        std::array<void*, 2> planes{block_->extended_data[0], block_->extended_data[1]};
        const int read = av_audio_fifo_read(fifo_.get(), planes.data(), count);
        Check(read, "Read timeline audio queue");
        if (read != count) throw std::runtime_error("时间轴声音读取不完整。");
        block_->pts = metrics_.audioSamples;
        block_->duration = count;
        encoder_.WriteFrame(block_.get());
        metrics_.audioSamples += count;
    }

    Mp4TrackEncoder& encoder_;
    TranscodeMetrics& metrics_;
    Frame block_, silence_;
    std::unique_ptr<AVAudioFifo, decltype(&av_audio_fifo_free)> fifo_;
    int64_t clipSamples_ = 0, clipLimit_ = 0;
};

/// 功能：解码并裁剪一个输入片段，写入共用的作品轨；参数：asset、clip、video、audio、options、metrics、cancel、progress — 素材、范围及借用的输出状态；返回：无。
void RenderClip(const EditorAsset& asset, const TimelineClip& clip, Mp4TrackEncoder& video, Mp4TrackEncoder& audioEncoder,
                TimelineAudio& audio, TranscodeOptions options, TranscodeMetrics& metrics, const std::atomic<bool>* cancel,
                const std::function<void(int64_t)>& progress) {
    CheckCancelled(cancel);
    InputResources input;
    input.format = avformat_alloc_context();
    if (!input.format) throw std::bad_alloc();
    input.format->interrupt_callback = {InterruptTimeline, const_cast<std::atomic<bool>*>(cancel)};
    Check(av_dict_set(&input.options, "protocol_whitelist", "file", 0), "Set timeline input file protocol");
    auto result = avformat_open_input(&input.format, Utf8(asset.reference.path.native()).c_str(), nullptr, &input.options);
    CheckCancelled(cancel);
    Check(result, "Open timeline input");
    result = avformat_find_stream_info(input.format, nullptr);
    CheckCancelled(cancel);
    Check(result, "Probe timeline input");
    const auto [videoStream, audioStream] = SelectStreams(input.format);
    if (!videoStream) throw std::runtime_error("素材中没有可用的视频轨。");

    const auto count = clip.sourceOut - clip.sourceIn;
    const SourceFrameRange range{TranscodeSourceOrigin(input.format, videoStream, audioStream), clip.sourceIn, clip.sourceOut};
    audio.BeginClip(count);
    auto lastPicture = NewFrame();
    int64_t written = 0;

    // 视频 PTS 来自作品帧数。片段之间不会重置输出时钟。
    const auto writePicture = [&](AVFrame* frame) {
        CheckCancelled(cancel);
        if (written == count) return;
        const auto timeBase = video.Context().time_base;
        frame->pts = av_rescale_q(metrics.videoFrames, VideoFrameTime, timeBase);
        frame->duration = av_rescale_q(1, VideoFrameTime, timeBase);
        video.WriteFrame(frame);
        ++metrics.videoFrames;
        ++written;
        if (!audioStream) audio.ExtendTo(written * SamplesPerVideoFrame);
        if (progress) progress(metrics.videoFrames);
    };
    const auto receivePicture = [&](AVFrame* frame) {
        if (written == count) return;
        av_frame_unref(lastPicture.get());
        Check(av_frame_ref(lastPicture.get(), frame), "Keep timeline tail picture");
        writePicture(frame);
    };

    TranscodeTrack videoInput(videoStream, video.Context(), options, range, metrics, cancel, receivePicture);
    std::unique_ptr<TranscodeTrack> audioInput;
    if (audioStream) {
        audioInput = std::make_unique<TranscodeTrack>(audioStream, audioEncoder.Context(), options, range, metrics, cancel,
            [&](AVFrame* frame) { audio.Append(frame); });
    }
    auto packet = NewPacket();
    while (!videoInput.FilterEnded() || (audioInput && !audioInput->FilterEnded())) {
        CheckCancelled(cancel);
        result = av_read_frame(input.format, packet.get());
        CheckCancelled(cancel);
        if (result == AVERROR_EOF) break;
        if (result == AVERROR(EAGAIN)) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
        Check(result, "Read timeline packet");
        if (!videoInput.FilterEnded() && packet->stream_index == videoStream->index) videoInput.PushPacket(packet.get());
        else if (audioInput && !audioInput->FilterEnded() && packet->stream_index == audioStream->index) audioInput->PushPacket(packet.get());
        av_packet_unref(packet.get());
    }
    if (input.format->pb) Check(input.format->pb->error, "Timeline input IO");
    videoInput.Finish();
    if (audioInput) audioInput->Finish();
    if (!written || count - written > TimelineFps) throw std::runtime_error("所选范围内缺少足够的视频画面。");
    // 文件尾部的帧率换算可短几格，最多沿用最后画面一秒，超过则报告输入不完整。
    while (written < count) writePicture(lastPicture.get());
    audio.EndClip();
}
}

TranscodeMetrics ExportTimelineMp4(const EditorProject& project, const std::filesystem::path& path,
    const std::atomic<bool>* cancel, const std::function<void(int64_t)>& progress) {
    CheckCancelled(cancel);
    const auto start = std::chrono::steady_clock::now();
    const auto totalFrames = TimelineLength(project.clips);
    if (!totalFrames) throw std::runtime_error("请先将至少一个片段加入时间轴。");
    if (!IsEditorFilePath(path) || _wcsicmp(path.extension().c_str(), L".mp4") != 0 || std::filesystem::exists(path))
        throw std::runtime_error("请选择一个尚不存在的 .mp4 文件路径。");
    TranscodeOptions options;
    options.framesPerSecond = TimelineFps;
    options.sampleRate = SampleRate;
    for (const auto& clip : project.clips) {
        CheckCancelled(cancel);
        const auto* asset = FindEditorAsset(project, clip.assetId);
        if (!asset || !std::filesystem::is_regular_file(asset->reference.path)) throw std::runtime_error("有片段的源素材已缺失。");
        const auto* video = VideoMetadata(*asset);
        const auto length = EditorVideoLength(*asset);
        if (!video || !length || clip.sourceOut > *length) throw std::runtime_error("有片段超出可用的视频时长，请重新设置出点。");
        if (!options.width) {
            const auto width = video->width.value_or(0), height = video->height.value_or(0);
            if (width <= 0 || height <= 0 || width > 8192 || height > 8192) throw std::runtime_error("第一段素材没有有效画面尺寸。");
            options.width = width + width % 2;
            options.height = height + height % 2;
        }
    }
    TranscodeMetrics metrics;
    Mp4Output output(path.native());
    Mp4TrackEncoder video(output, options, true, options.width, options.height, metrics, cancel);
    Mp4TrackEncoder audioEncoder(output, options, false, 0, 0, metrics, cancel);
    metrics.audioTracks = 1;
    { ScopedSeconds timer(metrics.muxSeconds); output.WriteHeader(); }
    TimelineAudio audio(audioEncoder, metrics);
    for (const auto& clip : project.clips)
        RenderClip(*FindEditorAsset(project, clip.assetId), clip, video, audioEncoder, audio, options, metrics, cancel, progress);
    CheckCancelled(cancel);
    audio.Finish();
    video.Finish();
    audioEncoder.Finish();
    if (metrics.videoFrames != totalFrames || metrics.audioSamples != totalFrames * SamplesPerVideoFrame)
        throw std::runtime_error("导出时长与时间轴不一致。");
    { ScopedSeconds timer(metrics.muxSeconds); output.Finish(); }
    metrics.outputBytes = output.Bytes();
    CheckCancelled(cancel);
    output.Publish();
    metrics.totalSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return metrics;
}
}
