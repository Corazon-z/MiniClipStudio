// 用途：生成内容和时间已知的音视频预览素材。
#define NOMINMAX
#include "PreviewFixtures.h"
#include "../../src/media/ffmpeg/FfmpegSupport.h"
#include <cstring>
#include <filesystem>
#include <map>
extern "C" {
#include <libavutil/opt.h>
}
using namespace miniclip;
namespace {
constexpr AVRational VideoTimeBase{1, 50};
constexpr AVRational AudioTimeBase{1, 44100};
constexpr AVRational Microseconds{1, 1000000};
constexpr int FrameCount = 100;

struct FixtureResources {
    AVFormatContext* output = nullptr;
    AVCodecContext* encoder = nullptr;

    /**
     * 功能：释放测试素材的编码器、文件和封装上下文。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~FixtureResources() {
        avcodec_free_context(&encoder);
        if (output) {
            if (output->pb) avio_closep(&output->pb);
            avformat_free_context(output);
        }
    }
};

/**
 * 功能：按测试帧序号计算恒定或可变帧率的画面时间。
 * 参数：index — 元素下标，从0开始。
 * 参数：variableRate — 是否使用交替帧间隔，构造可变帧率素材。
 * 返回：该测试帧的微秒时间戳。
 */
int64_t PictureTime(int index, bool variableRate) {
    if (!variableRate || index >= 98) return index * 2;
    return (index / 2) * 4 + (index % 2);
}

/**
 * 功能：向测试容器写入一块位置和内容已知的PCM。
 * 参数：output — 借用的测试素材封装上下文。
 * 参数：streamIndex — 源轨道编号；-1表示仅探测，不创建该轨解码器。
 * 参数：block — 本次写入的测试音频块编号。
 * 参数：delayFirstTrack — 是否将首音轨的起点后移。
 * 返回：无返回值。
 */
void WriteAudioFixture(AVFormatContext* output, int streamIndex, int block, bool delayFirstTrack) {
    Packet packet = NewPacket();
    Check(av_new_packet(packet.get(), 1764 * 2), "Allocate preview fixture audio packet");
    auto* samples = reinterpret_cast<int16_t*>(packet->data);
    for (int i = 0; i < 1764; ++i) {
        const int absolute = block * 1764 + i;
        const int frequency = streamIndex == 2 ? 1760 : (absolute < 88200 ? 440 : 880);
        samples[i] = static_cast<int16_t>(6000 * std::sin(2 * 3.141592653589793 * frequency * absolute / 44100));
    }
    packet->stream_index = streamIndex;
    packet->pts = packet->dts = 22050 + block * 1764 + (delayFirstTrack && streamIndex == 1 ? 8820 : 0);
    packet->duration = 1764;
    packet->flags = AV_PKT_FLAG_KEY;
    av_packet_rescale_ts(packet.get(), AudioTimeBase, output->streams[streamIndex]->time_base);
    Check(av_interleaved_write_frame(output, packet.get()), "Write preview fixture audio packet");
}
}

/**
 * 功能：生成多GOP、可变帧率或音轨延迟等预览测试素材。
 * 参数：file — 新测试素材的输出路径，不应已存在。
 * 参数：kind — 需要生成的测试素材类型。
 * 返回：无返回值。
 */
void MakePreviewFixture(const std::wstring& file, PreviewFixtureKind kind) {
    if (std::filesystem::exists(file)) throw std::runtime_error("Preview fixture already exists");
    const bool withAudio = kind != PreviewFixtureKind::SilentVideo;
    const bool variableRate = kind == PreviewFixtureKind::VariableRate;
    const bool delayedAudio = kind == PreviewFixtureKind::DelayedAudio;
    FixtureResources resources;
    Check(avformat_alloc_output_context2(&resources.output, nullptr, "nut", Utf8(file).c_str()), "Create preview NUT fixture");
    if (!resources.output) throw std::bad_alloc();
    resources.output->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    if (!codec) throw std::runtime_error("Preview fixture requires libx264");
    resources.encoder = avcodec_alloc_context3(codec);
    if (!resources.encoder) throw std::bad_alloc();
    auto* encoder = resources.encoder;
    encoder->width = 64; encoder->height = 48;
    encoder->pix_fmt = AV_PIX_FMT_YUV420P;
    encoder->time_base = VideoTimeBase; encoder->framerate = AVRational{25, 1};
    encoder->thread_count = 1; encoder->gop_size = 25; encoder->max_b_frames = 2;
    encoder->color_range = AVCOL_RANGE_MPEG; encoder->colorspace = AVCOL_SPC_BT709;
    encoder->color_primaries = AVCOL_PRI_BT709; encoder->color_trc = AVCOL_TRC_BT709;
    if (resources.output->oformat->flags & AVFMT_GLOBALHEADER) encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    Check(av_opt_set(encoder->priv_data, "preset", "veryfast", 0), "Set preview fixture preset");
    Check(av_opt_set(encoder->priv_data, "crf", "10", 0), "Set preview fixture quality");
    Check(av_opt_set(encoder->priv_data, "x264-params", "scenecut=0:keyint=25:min-keyint=25:bframes=2:b-adapt=0:open-gop=0", 0),
        "Set preview fixture GOP and B frames");
    Check(avcodec_open2(encoder, codec, nullptr), "Open preview fixture encoder");
    if (encoder->has_b_frames <= 0) throw std::runtime_error("Preview fixture encoder did not enable B-frame delay");
    AVStream* video = avformat_new_stream(resources.output, nullptr);
    if (!video) throw std::bad_alloc();
    video->time_base = VideoTimeBase; video->avg_frame_rate = AVRational{25, 1};
    Check(avcodec_parameters_from_context(video->codecpar, encoder), "Set preview fixture video parameters");
    if (withAudio) {
        for (int i = 0; i < 2; ++i) {
            AVStream* audio = avformat_new_stream(resources.output, nullptr);
            if (!audio) throw std::bad_alloc();
            auto* parameters = audio->codecpar;
            parameters->codec_type = AVMEDIA_TYPE_AUDIO; parameters->codec_id = AV_CODEC_ID_PCM_S16LE;
            parameters->sample_rate = 44100; parameters->format = AV_SAMPLE_FMT_S16;
            parameters->bits_per_coded_sample = 16; parameters->block_align = 2; parameters->bit_rate = 44100 * 16;
            av_channel_layout_default(&parameters->ch_layout, 1);
            audio->time_base = AudioTimeBase;
        }
    }
    Check(avio_open(&resources.output->pb, Utf8(file).c_str(), AVIO_FLAG_WRITE), "Open preview fixture output");
    Check(avformat_write_header(resources.output, nullptr), "Write preview fixture header");
    Frame frame = NewFrame();
    frame->format = encoder->pix_fmt; frame->width = encoder->width; frame->height = encoder->height;
    frame->color_range = encoder->color_range; frame->colorspace = encoder->colorspace;
    frame->color_primaries = encoder->color_primaries; frame->color_trc = encoder->color_trc;
    Check(av_frame_get_buffer(frame.get(), 32), "Allocate preview fixture picture");
    Packet packet = NewPacket();
    std::map<int64_t, int64_t> durations;
    int packets = 0, keyframes = 0;
    const int64_t offset = av_rescale_q(500000, Microseconds, VideoTimeBase);

    // send_frame之后反复取包；按原PTS补duration，再给PTS/DTS一起加偏移，不能破坏编码器的解码顺序。
    auto receive =
    /**
     * 功能：取尽当前编码包，换算时间后写入输出。
     * 参数：无；外部状态由捕获列表提供。
     * 返回：AVERROR(EAGAIN)或AVERROR_EOF等接收状态；其他失败抛异常。
     */
    [&]() {
        for (;;) {
            const int code = avcodec_receive_packet(encoder, packet.get());
            if (code == AVERROR(EAGAIN) || code == AVERROR_EOF) return code;
            Check(code, "Receive preview fixture encoded packet");
            const auto duration = durations.find(packet->pts);
            if (duration == durations.end() || packet->dts == AV_NOPTS_VALUE)
                throw std::runtime_error("Preview fixture encoder returned unexpected timestamps");
            packet->duration = duration->second; durations.erase(duration);
            packet->pts += offset; packet->dts += offset;
            if (packet->dts < 0) throw std::runtime_error("Preview fixture timestamp offset is insufficient");
            if (packet->flags & AV_PKT_FLAG_KEY) ++keyframes;
            ++packets;
            packet->stream_index = video->index;
            av_packet_rescale_ts(packet.get(), VideoTimeBase, video->time_base);
            Check(av_interleaved_write_frame(resources.output, packet.get()), "Write preview fixture video packet");
            av_packet_unref(packet.get());
        }
    };

    for (int i = 0; i < FrameCount; ++i) {
        Check(av_frame_make_writable(frame.get()), "Make preview fixture picture writable");
        for (int y = 0; y < frame->height; ++y)
            std::memset(frame->data[0] + y * frame->linesize[0], 32 + 2 * i, frame->width);
        for (int plane = 1; plane < 3; ++plane)
            for (int y = 0; y < frame->height / 2; ++y)
                std::memset(frame->data[plane] + y * frame->linesize[plane], 128, frame->width / 2);
        frame->pts = PictureTime(i, variableRate);
        frame->duration = (i + 1 < FrameCount ? PictureTime(i + 1, variableRate) : 200) - frame->pts;
        durations[frame->pts] = frame->duration;
        int code = avcodec_send_frame(encoder, frame.get());
        if (code == AVERROR(EAGAIN)) { receive(); code = avcodec_send_frame(encoder, frame.get()); }
        Check(code, "Send preview fixture picture");
        receive();
        if (withAudio && (kind != PreviewFixtureKind::ShortAudio || i < 50)) {
            WriteAudioFixture(resources.output, 1, i, delayedAudio);
            WriteAudioFixture(resources.output, 2, i, false);
        }
    }
    int code = avcodec_send_frame(encoder, nullptr);
    if (code == AVERROR(EAGAIN)) { receive(); code = avcodec_send_frame(encoder, nullptr); }
    Check(code, "Drain preview fixture encoder");
    if (receive() != AVERROR_EOF || packets != FrameCount || keyframes < 4 || !durations.empty())
        throw std::runtime_error("Preview fixture did not retain all pictures and keyframes");
    Check(av_write_trailer(resources.output), "Finish preview fixture NUT");
    Check(avio_closep(&resources.output->pb), "Close preview fixture output");
}
