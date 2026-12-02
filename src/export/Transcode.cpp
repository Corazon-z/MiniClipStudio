// 用途：组织文件转码：读包、处理轨道、更新进度并发布MP4。
#define NOMINMAX
#include "Transcode.h"
#include "TranscodeTiming.h"
#include "../media/encode/TranscodeTrack.h"
#include <filesystem>
#include <psapi.h>
#include <limits>

namespace miniclip {
namespace {

/**
 * 功能：检查取消请求，收到请求时抛出取消异常。
 * 参数：cancel — 借用的取消标志；为true时取消；空指针表示不监听。
 * 返回：无返回值。
 */
void CheckCancel(const std::atomic<bool>* cancel) {
    if (cancel && cancel->load()) throw TranscodeCancelled();
}

/**
 * 功能：供FFmpeg查询导出取消请求，不在回调中清理资源。
 * 参数：opaque — 登记回调时附带的借用上下文指针；回调不能释放它。
 * 返回：非0表示应中断输入，0表示继续。
 */
int InterruptExport(void* opaque) {
    const auto* cancel = static_cast<const std::atomic<bool>*>(opaque);
    return cancel && cancel->load();
}

/**
 * 功能：读取本进程累计使用的CPU时间。
 * 参数：无。
 * 返回：本进程用户态与内核态累计CPU秒数。
 */
double ProcessCpuSeconds() {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        throw std::runtime_error("Read process CPU time failed");
    const uint64_t ticks = (uint64_t{kernel.dwHighDateTime} << 32 | kernel.dwLowDateTime)
        + (uint64_t{user.dwHighDateTime} << 32 | user.dwLowDateTime);
    return ticks / 10000000.0;
}

/**
 * 功能：检查导出路径、编码参数、尺寸及裁剪范围。
 * 参数：options — 转码配置，包括路径、裁剪区间、尺寸和编码参数。
 * 返回：无返回值。
 */
void ValidateOptions(const TranscodeOptions& options) {
    if (!std::filesystem::is_regular_file(options.inputFile)) throw std::runtime_error("Input is not a local regular file");
    if (options.outputFile.empty() || _wcsicmp(std::filesystem::path(options.outputFile).extension().c_str(), L".mp4") != 0)
        throw std::runtime_error("Export output must use .mp4 extension");
    if (std::filesystem::exists(options.outputFile)) throw std::runtime_error("Export output already exists / 不覆盖已有文件");
    if (!std::isfinite(options.startSeconds) || !std::isfinite(options.durationSeconds)
        || options.startSeconds < 0 || options.durationSeconds < 0
        || options.startSeconds + options.durationSeconds > 86400)
        throw std::runtime_error("Clip time must be finite and within 24 hours");
    if (options.framesPerSecond < 1 || options.framesPerSecond > 120
        || options.processingThreads < 1 || options.processingThreads > 32)
        throw std::runtime_error("FPS must be 1..120; codec/filter threads must be 1..32");
    if (options.width < 0 || options.height < 0 || ((options.width == 0) != (options.height == 0)))
        throw std::runtime_error("Specify both output width and height, or neither");
    if ((options.sampleRate != 44100 && options.sampleRate != 48000) || (options.channels != 1 && options.channels != 2))
        throw std::runtime_error("Audio output: 44100/48000 Hz and mono/stereo only");
}
}

/**
 * 功能：解码所选音视频轨道，处理后重新编码并发布MP4。
 * 参数：options — 转码配置，包括路径、裁剪区间、尺寸和编码参数。
 * 参数：cancel — 借用的取消标志；为true时取消；空指针表示不监听。
 * 参数：onProgress — 可选的同步进度回调，在导出线程执行。
 * 返回：导出统计，包括帧数、音频帧数、字节数及耗时。
 * 注意：同步在调用线程执行耗时工作；GUI应交给后台会话调用。
 */
TranscodeMetrics ExportMp4(const TranscodeOptions& options, const std::atomic<bool>* cancel,
    const std::function<void(const TranscodeProgress&)>& onProgress) {
    const auto started = std::chrono::steady_clock::now();
    const double cpuStarted = ProcessCpuSeconds();
    CheckCancel(cancel);
    ValidateOptions(options);
    // 先限定file协议并设置取消回调，再调用open_input/find_stream_info识别轨道，选择首条非封面视频和可选首音轨。
    TranscodeMetrics result;
    InputResources input;
    input.format = avformat_alloc_context();
    if (!input.format) throw std::bad_alloc();
    input.format->interrupt_callback = {InterruptExport, const_cast<std::atomic<bool>*>(cancel)};
    Check(av_dict_set(&input.options, "protocol_whitelist", "file", 0), "Set export local-file protocol");
    int status = avformat_open_input(&input.format, Utf8(std::filesystem::absolute(options.inputFile).wstring()).c_str(), nullptr, &input.options);
    CheckCancel(cancel);
    Check(status, "Open export input");
    status = avformat_find_stream_info(input.format, nullptr);
    CheckCancel(cancel);
    Check(status, "Read export streams");
    const AVStream* video = nullptr;
    const AVStream* audio = nullptr;
    for (unsigned i = 0; i < input.format->nb_streams; ++i) {
        const AVStream* stream = input.format->streams[i];
        if (!video && stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC)) video = stream;
        if (!audio && options.includeAudio && stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) audio = stream;
    }
    if (!video) throw std::runtime_error("MP4 export requires a non-cover video stream; use --convert for audio WAV");
    // 两轨必须共用同一时间原点：优先取容器起点，未提供时取选中轨道的最早起点，避免抹掉原有的音画偏移。
    const int64_t origin = TranscodeSourceOrigin(input.format, video, audio);
    const int64_t offset = static_cast<int64_t>(std::llround(options.startSeconds * AV_TIME_BASE));
    if (origin > (std::numeric_limits<int64_t>::max)() - offset)
        throw std::runtime_error("Source time origin is too large");
    const int64_t clipStart = origin + offset;
    // 先建MP4输出，再建借用它的逐轨处理器，最后WriteHeader；C++反向析构会先清轨道，后释放输出流。
    Mp4Output output(options.outputFile);
    auto videoTrack = std::make_unique<TranscodeTrack>(video, output, options, clipStart, result, cancel);
    std::unique_ptr<TranscodeTrack> audioTrack;
    if (audio) { audioTrack = std::make_unique<TranscodeTrack>(audio, output, options, clipStart, result, cancel); result.audioTracks = 1; }
    { ScopedSeconds time(result.muxSeconds); output.WriteHeader(); }
    Packet packet = NewPacket();
    int64_t lastReportedFrames = -1;
    auto lastReport = started;
    // 主循环用这个回调隔一段时间报告进度，收尾时强制报一次；调用方可在回调内请求取消，返回后立即检查。
    auto report =
    /**
     * 功能：按时间节流发布当前转码进度。
     * 参数：force — 是否忽略节流立即上报进度。
     * 返回：无返回值。
     */
    [&](bool force) {
        const auto now = std::chrono::steady_clock::now();
        if (onProgress && (force || (result.videoFrames != lastReportedFrames
            && (lastReportedFrames < 0 || now - lastReport >= std::chrono::milliseconds(250))))) {
            onProgress({result.videoFrames, result.audioSamples, result.videoFrames / double(options.framesPerSecond)});
            lastReportedFrames = result.videoFrames;
            lastReport = now;
            CheckCancel(cancel); // 回调可同步提出取消，不能在此之后继续假成功
        }
    };
    // read_frame可能读到任意轨道的包，用stream_index找到对应PushPacket；其他轨道跳过，每轮解除包引用并报告进度。
    for (;;) {
        CheckCancel(cancel);
        status = av_read_frame(input.format, packet.get());
        CheckCancel(cancel);
        if (status == AVERROR_EOF) break;
        if (status == AVERROR(EAGAIN)) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
        Check(status, "Read export packet");
        if (packet->stream_index == videoTrack->SourceIndex()) videoTrack->PushPacket(packet.get());
        else if (audioTrack && packet->stream_index == audioTrack->SourceIndex()) audioTrack->PushPacket(packet.get());
        av_packet_unref(packet.get());
        report(false);
    }
    // 文件结束不等于编码完成：先检查输入I/O，再让两轨Finish取完各级缓存中的尾部，最后确认确实产出了内容。
    if (input.format->pb) Check(input.format->pb->error, "Export input IO");
    videoTrack->Finish();
    if (audioTrack) audioTrack->Finish();
    report(true);
    if (result.videoFrames == 0 || (audioTrack && result.audioSamples == 0))
        throw std::runtime_error("Selected clip has no output video/audio samples");
    CheckCancel(cancel);
    { ScopedSeconds time(result.muxSeconds); output.Finish(); }
    // output.Finish已写完文件尾并关闭临时文件；接着采集指标、检查取消，再Publish改成正式文件名。
    // totalSeconds统计到发布成功，不包含函数返回时随后发生的局部对象析构。
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)))
        throw std::runtime_error("Read process memory counters failed");
    result.peakWorkingSetBytes = memory.PeakWorkingSetSize;
    result.outputBytes = output.Bytes();
    result.cpuSeconds = ProcessCpuSeconds() - cpuStarted;
    CheckCancel(cancel);
    output.Publish();
    result.totalSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    return result;
}
}
