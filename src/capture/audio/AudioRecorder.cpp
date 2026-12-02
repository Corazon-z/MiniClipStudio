// 用途：打开音频输入，解码后交给WavWriter转换并保存。
#include "AudioRecorder.h"
#include "../../media/ffmpeg/FfmpegSupport.h"
#include "../../media/mux/WavWriter.h"
namespace miniclip {
namespace {

/**
 * 功能：供FFmpeg查询停止、取消或超时请求；不直接释放资源。
 * 参数：opaque — 登记回调时附带的借用上下文指针；回调不能释放它。
 * 返回：非0表示应中断输入，0表示继续。
 */
int Interrupt(void* opaque) {
    return static_cast<const std::atomic<bool>*>(opaque)->load() ? 1 : 0;
}
}

/**
 * 功能：打开音频输入，解码、重采样并保存WAV。
 * 参数：options — 采集配置，包括来源、输出、帧率及倒计时。
 * 参数：cancel — 共享的取消标志；为true时结束输入，由本函数完成保存收尾。
 * 参数：progress — 输出参数：累计写入的音频帧数，以原子方式供界面读取。
 * 返回：成功、取消或失败状态，以及实际写入音频帧数和说明。
 * 注意：同步在调用线程执行耗时工作；GUI应交给后台会话调用。
 * 注意：停止输入后仍尝试保存已取得的有效录音；预取消或无样本可能不生成成品。
 */
CaptureResult RunAudioCapture(const CaptureOptions& options,
    const std::atomic<bool>& cancel, std::atomic<int64_t>& progress) {
    CaptureResult result;
    try {
        // 启动前已取消就不碰设备；每次任务有独立标志，worker不会重置用户的停止请求。
        if (cancel.load()) { result.cancelled = true; result.message = "Cancelled before opening input"; return result; }
        avdevice_register_all();
        InputResources input;
        input.format = avformat_alloc_context();
        if (!input.format) throw std::bad_alloc();
        // opaque借用cancel到函数返回；const_cast仅适配C回调形状，不改变只读约定。
        input.format->interrupt_callback = {Interrupt, const_cast<std::atomic<bool>*>(&cancel)};
        // 同一处理链路兼容设备与文件实验；live为true时使用DirectShow，文件则自动识别输入格式。
        bool live = options.inputFile.empty();
        const AVInputFormat* format = live ? av_find_input_format("dshow") : nullptr;
        if (live && !format) throw std::runtime_error("DirectShow input unavailable");
        // 非阻塞设备读取：暂时没有数据返回EAGAIN，允许循环检查取消，而不是无限等一包。
        if (live) input.format->flags |= AVFMT_FLAG_NONBLOCK;
        // 目标设备缓冲为50ms；实际参数与退出延迟仍须在真实驱动上测量。
        if (live) Check(av_dict_set_int(&input.options, "audio_buffer_size", 50, 0), "Set device buffer");
        std::string url = live ? "audio=" + options.device : options.inputFile;
        // 选好设备或文件路径后调用avformat_open_input，它会写回输入上下文及未消费的选项。
        Check(avformat_open_input(&input.format, url.c_str(), format, &input.options), "Open input");
        // 剩余选项表明输入没有接受它们，当前不悄悄忽略用户以为已生效的参数。
        if (av_dict_count(input.options)) throw std::runtime_error("Input did not accept device options");
        // 文件输入额外探测流信息；实时设备已有参数，避免在此新增阻塞探测。
        if (!live) Check(avformat_find_stream_info(input.format, nullptr), "Read stream information");
        // 设备打开可能耗时，返回后再次检查，处理“启动过程中点击停止”的情况。
        if (cancel.load()) { result.cancelled = true; result.message = "Cancelled while opening input"; return result; }
        // 输入打开后，先挑出第一条音轨，再按它的真实codec_id建立解码器，不能把任意包都视为PCM。
        int streamIndex = -1;
        for (unsigned i = 0; i < input.format->nb_streams; ++i)
            if (input.format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) { streamIndex = static_cast<int>(i); break; }
        if (streamIndex < 0) throw std::runtime_error("No audio stream");
        const AVCodecParameters* parameters = input.format->streams[streamIndex]->codecpar;
        std::printf("Input codec: %s, declared sample rate: %d, channels: %d\n",
            avcodec_get_name(parameters->codec_id), parameters->sample_rate, parameters->ch_layout.nb_channels);
        // 以实际codec_id找解码器；PCM也统一经过对应解码器，得到后续可统一处理的AVFrame。
        const AVCodec* codec = avcodec_find_decoder(parameters->codec_id);
        if (!codec) throw std::runtime_error("Audio decoder unavailable");
        input.decoder = avcodec_alloc_context3(codec);
        if (!input.decoder) throw std::bad_alloc();
        // avcodec_parameters_to_context复制描述，avcodec_open2才初始化可工作的解码器。
        Check(avcodec_parameters_to_context(input.decoder, parameters), "Set decoder parameters");
        Check(avcodec_open2(input.decoder, codec, nullptr), "Open decoder");
        // 解码器准备好后再打开WavWriter；它拥有转换/编码/封装资源，后续先Push声音，最后Finish发布。
        WavWriter writer(options.outputFile);
        writer.Open();
        Packet packet = NewPacket();
        Frame frame = NewFrame();
        // send每送完一个包会调用这个lambda，把解码器当前可给的帧全部取出，交writer.Push后更新进度。
        // 一包不一定对应一帧，必须取到EAGAIN/EOF才停；帧处理完就unref，引用不会逃出本次调用。
        auto receive =
        /**
         * 功能：取尽当前可用的解码帧，交给后续处理。
         * 参数：无；外部状态由捕获列表提供。
         * 返回：无返回值。
         */
        [&]() {
            for (;;) {
                int ret = avcodec_receive_frame(input.decoder, frame.get());
                if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) return;
                Check(ret, "Decode audio");
                writer.Push(frame.get());
                // 只通过atomic更新GUI可并发读取的进度；帧处理完成后解除本次数据引用。
                progress.store(writer.Samples());
                av_frame_unref(frame.get());
            }
        };
        // 主循环和结尾排空都会通过这个lambda送包；解码器返回EAGAIN时，先receive取走结果再重送原包。
        // 送入成功后继续receive，把本轮声音交给writer；不能直接跳过原包，否则会丢失内容。
        auto send =
        /**
         * 功能：送入编码包；先接收已有结果，再处理需要重送的情况。
         * 参数：p — 借用的编码包，只在本次处理期间有效。
         * 返回：无返回值。
         */
        [&](const AVPacket* p) {
            int ret = avcodec_send_packet(input.decoder, p);
            if (ret == AVERROR(EAGAIN)) { receive(); ret = avcodec_send_packet(input.decoder, p); }
            Check(ret, "Send decoder packet");
            receive();
        };
        // steady_clock用于耗时/无数据超时，避免系统日历时间调整影响；音频时长另用样本数。
        auto started = std::chrono::steady_clock::now();
        auto lastData = started;
        // 每轮先检查停止和录音时限，再用av_read_frame取包，只将所选音轨交给send，处理后解除包引用。
        // 设备暂时无数据就短等并检查超时；跳出读取循环还不等于WAV已经保存，后面仍须排空收尾。
        while (!cancel.load()) {
            if (live && options.durationSeconds > 0 &&
                std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() >= options.durationSeconds) break;
            int ret = av_read_frame(input.format, packet.get());
            // 设备暂时无包时短等；这与上面解码器要求推进接收端的EAGAIN不同。
            if (ret == AVERROR(EAGAIN)) {
                if (live && std::chrono::steady_clock::now() - lastData > std::chrono::seconds(10))
                    throw std::runtime_error("No audio data for 10 seconds; check device");
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            // 普通文件EOF是正常结束；设备异常与未取消的其他错误仍需报告。
            if (ret == AVERROR_EOF && !live) break;
            if (ret < 0 && cancel.load()) break;
            Check(ret, "Read audio packet");
            // 只发送已选中的音频流；处理后unref包内容，保留包对象继续读。
            if (packet->stream_index == streamIndex) { send(packet.get()); lastData = std::chrono::steady_clock::now(); }
            av_packet_unref(packet.get());
        }
        // 不再读取输入后，send(nullptr)取完解码尾部，writer.Finish再排转换/编码、补文件信息并发布。
        send(nullptr);
        writer.Finish();
        result.samples = writer.Samples();
        progress.store(result.samples);
        // 仅Finish正常返回后记录成功；最终样本数可能比循环中进度多出排空的尾部样本。
        result.success = true;
        result.message = "WAV saved: " + Utf8(options.outputFile);
    // 无样本单独分类；若用户确实请求取消，则返回取消而不发布空WAV。
    } catch (const NoSamples& error) {
        result.cancelled = cancel.load();
        result.message = error.what();
    } catch (const std::exception& error) {
        // 即使已经按下停止，写入/收尾失败仍是失败，不能伪装成正常取消。
        result.message = error.what();
    }
    return result;
}

/**
 * 功能：生成已知测试声音，并保存为WAV。
 * 参数：outputFile — 输出路径或输出前缀；成品文件不得覆盖已有文件。
 * 参数：stereo — true生成左右不同的测试声音，false生成默认测试音。
 * 返回：WAV生成结果及实际写入音频帧数。
 */
CaptureResult WriteSyntheticAudio(const std::wstring& outputFile, bool stereo) {
    CaptureResult result;
    try {
        WavWriter writer(outputFile);
        writer.Open();
        Frame frame = NewFrame();
        // 明确输入格式后才允许按float访问平面；441样本×100块/44100Hz=1秒。
        frame->format = AV_SAMPLE_FMT_FLTP;
        frame->sample_rate = 44100;
        frame->nb_samples = 441;
        av_channel_layout_default(&frame->ch_layout, stereo ? 2 : 1);
        Check(av_frame_get_buffer(frame.get(), 0), "Allocate test samples");
        for (int block = 0; block < 100; ++block) {
            // 写入前确保缓冲可写，防止共享引用条件下覆盖仍被其他对象使用的数据。
            Check(av_frame_make_writable(frame.get()), "Make test frame writable");
            for (int channel = 0; channel < frame->ch_layout.nb_channels; ++channel) {
                // 左右分别440/880Hz；测试可发现漏掉第二平面、复制或交换声道的问题。
                float* samples = reinterpret_cast<float*>(frame->extended_data[channel]);
                for (int i = 0; i < frame->nb_samples; ++i)
                    samples[i] = 0.2f * static_cast<float>(std::sin(2 * 3.141592653589793 *
                        (channel == 0 ? 440 : 880) * (block * 441 + i) / 44100));
            }
            writer.Push(frame.get());
        }
        writer.Finish();
        result.success = true;
        result.samples = writer.Samples();
        result.message = "Synthetic planar conversion complete";
    } catch (const std::exception& error) { result.message = error.what(); }
    return result;
}

}
