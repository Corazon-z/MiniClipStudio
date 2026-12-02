// 用途：用 FFmpeg 编码合成画面，通过 WHIP 发布到本机 MediaMTX，并记录耗时。
#define NOMINMAX
#include "../../src/media/ffmpeg/FfmpegSupport.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using miniclip::Check;
constexpr int Width = 640, Height = 360, Fps = 30;
constexpr char Endpoint[] = "http://127.0.0.1:18889/miniclip/whip";

struct PublishingResources {
    AVCodecContext* encoder = nullptr;
    AVFormatContext* output = nullptr;
    AVDictionary* options = nullptr;

    /** 功能：归还本次编码和发布资源。参数：无。返回：无。 */
    ~PublishingResources() {
        av_dict_free(&options);
        avformat_free_context(output);
        avcodec_free_context(&encoder);
    }
};

/** 功能：把经过时间换成毫秒。参数：start — 单调时钟起点。返回：经过的毫秒数。 */
double MillisecondsSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

/** 功能：绘制带移动亮条的 YUV420P 测试图。参数：frame — 可写帧；index — 帧号。返回：无。 */
void FillTestFrame(AVFrame& frame, int index) {
    const int bar = (index * 7) % (Width - 64);
    for (int y = 0; y < Height; ++y) {
        auto* row = frame.data[0] + y * frame.linesize[0];
        std::fill_n(row, Width, static_cast<uint8_t>(64 + (y / 24) * 4));
        std::fill_n(row + bar, 64, uint8_t{220});
    }
    for (int y = 0; y < Height / 2; ++y) {
        std::fill_n(frame.data[1] + y * frame.linesize[1], Width / 2, uint8_t{152});
        std::fill_n(frame.data[2] + y * frame.linesize[2], Width / 2, uint8_t{102});
    }
    frame.pts = index;
}

/** 功能：计算观测值的 P95。参数：samples — 耗时副本。返回：最近秩法得到的毫秒数，空样本为 0。 */
double P95(std::vector<double> samples) {
    if (samples.empty()) return 0;
    std::sort(samples.begin(), samples.end());
    return samples[(samples.size() * 95 + 99) / 100 - 1];
}

/** 功能：以固定帧率编码、发布测试视频。参数：seconds — 发布秒数；preset — x264 档位。返回：无，失败抛异常。 */
void PublishTestVideo(int seconds, const char* preset) {
    PublishingResources resources;
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    if (!codec) throw std::runtime_error("libx264 encoder is missing from this FFmpeg build");
    Check(avformat_alloc_output_context2(&resources.output, nullptr, "whip", Endpoint), "Create WHIP output");
    if (!resources.output || !(resources.output->oformat->flags & AVFMT_NOFILE))
        throw std::runtime_error("This lab requires a WHIP muxer that owns its network transport");
    auto& output = *resources.output;
    resources.encoder = avcodec_alloc_context3(codec);
    if (!resources.encoder) throw std::bad_alloc();
    auto& encoder = *resources.encoder;
    encoder.width = Width;
    encoder.height = Height;
    encoder.pix_fmt = AV_PIX_FMT_YUV420P;
    encoder.time_base = {1, Fps};
    encoder.framerate = {Fps, 1};
    encoder.bit_rate = 800000;
    encoder.gop_size = Fps;
    encoder.max_b_frames = 0;
    encoder.thread_count = 1;
    // WHIP 通过 SDP 宣告流参数，关键帧也携带参数集供稍后加入的读者解码。
    if (output.oformat->flags & AVFMT_GLOBALHEADER) encoder.flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    Check(av_dict_set(&resources.options, "preset", preset, 0), "Set x264 preset");
    Check(av_dict_set(&resources.options, "tune", "zerolatency", 0), "Set low latency");
    Check(av_dict_set(&resources.options, "profile", "baseline", 0), "Set H.264 profile");
    Check(av_dict_set(&resources.options, "x264-params", "repeat-headers=1:scenecut=0", 0), "Set keyframe behavior");
    Check(avcodec_open2(&encoder, codec, &resources.options), "Open H.264 encoder");
    if (resources.options) throw std::runtime_error("Unrecognized H.264 options");

    AVStream* stream = avformat_new_stream(&output, nullptr);
    if (!stream) throw std::bad_alloc();
    Check(avcodec_parameters_from_context(stream->codecpar, &encoder), "Copy encoded stream parameters");
    stream->time_base = encoder.time_base;
    stream->avg_frame_rate = encoder.framerate;
    auto frame = miniclip::NewFrame();
    auto packet = miniclip::NewPacket();
    frame->format = encoder.pix_fmt;
    frame->width = encoder.width;
    frame->height = encoder.height;
    Check(av_frame_get_buffer(frame.get(), 0), "Allocate YUV planes");

    output.strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    Check(av_dict_set(&resources.options, "handshake_timeout", "5000", 0), "Set ICE/DTLS timeout");
    Check(av_dict_set(&resources.options, "timeout", "5s", 0), "Set HTTP timeout");
    const auto connecting = Clock::now();
    Check(avformat_write_header(&output, &resources.options), "Connect to local WHIP server");
    const double handshakeMs = MillisecondsSince(connecting);

    const auto started = Clock::now();
    std::vector<double> encodeMs, sendMs;
    encodeMs.reserve(seconds * Fps);
    sendMs.reserve(seconds * Fps);
    int64_t payloadBytes = 0;
    int sentPackets = 0;
    /** 功能：取出本批编码包并发送。参数：无。返回：EAGAIN 或 EOF 状态码，以及取包的累计毫秒数。 */
    auto receive = [&] {
        double receiveMs = 0;
        while (true) {
            const auto receiving = Clock::now();
            const int status = avcodec_receive_packet(&encoder, packet.get());
            receiveMs += MillisecondsSince(receiving);
            if (status == AVERROR(EAGAIN) || status == AVERROR_EOF)
                return std::pair{status, receiveMs};
            Check(status, "Receive H.264 packet");
            av_packet_rescale_ts(packet.get(), encoder.time_base, stream->time_base);
            packet->stream_index = stream->index;
            const int bytes = packet->size;
            const auto sending = Clock::now();
            Check(av_interleaved_write_frame(&output, packet.get()), "Send WHIP packet");
            sendMs.push_back(MillisecondsSince(sending));
            payloadBytes += bytes;
            ++sentPackets;
        }
    };

    try {
        if (resources.options) throw std::runtime_error("Unrecognized WHIP options");
        for (int index = 0; index < seconds * Fps; ++index) {
            std::this_thread::sleep_until(started + std::chrono::microseconds(index * 1000000LL / Fps));
            Check(av_frame_make_writable(frame.get()), "Make test frame writable");
            FillTestFrame(*frame, index);
            const auto submitting = Clock::now();
            Check(avcodec_send_frame(&encoder, frame.get()), "Submit test frame");
            const double submitMs = MillisecondsSince(submitting);
            const auto [status, receiveMs] = receive();
            if (status != AVERROR(EAGAIN)) throw std::runtime_error("Encoder ended before the last frame");
            encodeMs.push_back(submitMs + receiveMs);
        }
        Check(avcodec_send_frame(&encoder, nullptr), "Drain H.264 encoder");
        if (receive().first != AVERROR_EOF) throw std::runtime_error("Encoder did not finish draining");
    } catch (...) {
        // 尽力结束已建立的会话，保留原始错误。
        av_write_trailer(&output);
        throw;
    }
    const double wallMs = MillisecondsSince(started);
    Check(av_write_trailer(&output), "Close WHIP session");
    std::printf("WHIP_LAB preset=%s frames=%zu packets=%d payload_bytes=%lld handshake_ms=%.3f "
        "encode_p95_ms=%.3f send_p95_ms=%.3f wall_ms=%.3f\n",
        preset, encodeMs.size(), sentPackets, static_cast<long long>(payloadBytes),
        handshakeMs, P95(encodeMs), P95(sendMs), wallMs);
}
}

/** 功能：解析实验参数并发布合成视频。参数：argc — 参数数；argv — 参数列表。返回：0 成功、1 执行失败、2 参数错误。 */
int main(int argc, char** argv) {
    if (argc != 3 || (std::string_view(argv[2]) != "ultrafast" && std::string_view(argv[2]) != "veryfast")) {
        std::fputs("Usage: WhipVideoLab SECONDS (5..120) ultrafast|veryfast\n", stderr);
        return 2;
    }
    int seconds = 0;
    try {
        size_t used = 0;
        seconds = std::stoi(argv[1], &used);
        if (used != std::string_view(argv[1]).size() || seconds < 5 || seconds > 120)
            throw std::invalid_argument("SECONDS out of range");
    } catch (const std::exception&) {
        std::fputs("SECONDS must be an integer in 5..120\n", stderr);
        return 2;
    }
    try {
        PublishTestVideo(seconds, argv[2]);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
