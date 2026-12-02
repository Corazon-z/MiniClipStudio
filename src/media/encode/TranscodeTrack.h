// 用途：处理单条轨道的解码、过滤、编码及尾部排空。
#pragma once
#include "Mp4TrackEncoder.h"
extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
}

namespace miniclip {
// 时间轴先在统一的源坐标系里规范化，再按整数帧区间截取。
struct SourceFrameRange {
    int64_t originUs;
    int64_t first;
    int64_t end;
};

// 只在本次转码的调用线程使用，借用的对象必须活得更久；这里不会自行创建另一个后台线程。
class TranscodeTrack {
public:

    /**
     * 功能：准备单轨解码及编码资源，过滤器等首帧到来后创建。
     * 参数：source — 借用的源轨道，必须活到处理对象销毁之后。
     * 参数：output — 借用的MP4输出会话，必须比本轨道活得更久。
     * 参数：options — 转码配置，包括路径、裁剪区间、尺寸和编码参数。
     * 参数：clipStartUs — 片段起点，微秒。
     * 参数：metrics — 输出参数：本次处理累计的帧数、样本数及耗时。
     * 参数：cancel — 借用的取消标志；为true时取消；空指针表示不监听。
     * 参数：decodedVideo — 可选的同步预览回调；只在回调期间借用AVFrame。
     * 返回：无（构造函数）。
     * 注意：source、output、options、metrics和非空cancel均为借用，必须活到本轨道销毁后。
     */
    TranscodeTrack(const AVStream* source, Mp4Output& output, const TranscodeOptions& options,
        int64_t clipStartUs, TranscodeMetrics& metrics, const std::atomic<bool>* cancel,
        std::function<void(const AVFrame*)> decodedVideo = {});

    /// 功能：将源轨解码并转换为作品格式；参数：source、target、options、range、metrics、cancel、consume — 源轨、规格、源区间、统计、取消与同步帧回调；返回：无。
    TranscodeTrack(const AVStream* source, const AVCodecContext& target, const TranscodeOptions& options,
        SourceFrameRange range, TranscodeMetrics& metrics, const std::atomic<bool>* cancel,
        std::function<void(AVFrame*)> consume);

    /**
     * 功能：释放本轨编解码器及过滤器，不代替Finish排空。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~TranscodeTrack();

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    TranscodeTrack(const TranscodeTrack&) = delete;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    TranscodeTrack& operator=(const TranscodeTrack&) = delete;

    /**
     * 功能：向轨道解码器送入一个编码包，并推进后续处理。
     * 参数：packet — 本次借用的编码包，不转移包对象所有权。
     * 返回：无返回值。
     */
    void PushPacket(const AVPacket* packet);

    /**
     * 功能：依次排空解码器、过滤器及编码器，保留尾部数据。
     * 参数：无。
     * 返回：无返回值。
     */
    void Finish();

    /**
     * 功能：读取这条转码轨道对应的源流编号。
     * 参数：无。
     * 返回：源轨道编号，从0开始。
     */
    int SourceIndex() const { return source_->index; }

    /**
     * 功能：检查当前转码轨道是否为视频。
     * 参数：无。
     * 返回：视频轨道为true，音频轨道为false。
     */
    bool IsVideo() const { return video_; }

    /// 功能：判断裁剪过滤器是否已收完数据；参数：无；返回：已结束时为 true。
    bool FilterEnded() const { return filterEnded_; }
private:
    /// 功能：打开输入解码器；参数：source、options、clipStartUs、metrics、cancel — 源轨和借用的处理配置；返回：无。
    TranscodeTrack(const AVStream* source, const TranscodeOptions& options,
        int64_t clipStartUs, TranscodeMetrics& metrics, const std::atomic<bool>* cancel);

    /**
     * 功能：取尽当前可用的解码帧，并交给后续处理。
     * 参数：无。
     * 返回：停止接收时的AVERROR(EAGAIN)或AVERROR_EOF；其他错误抛异常。
     */
    int ReceiveDecoded();

    /**
     * 功能：检查解码帧的格式和时间戳，送入过滤器继续处理。
     * 参数：frame — 借用的原始音视频帧，本函数不接管所有权。
     * 返回：无返回值。
     */
    void ProcessDecoded(AVFrame* frame);

    /**
     * 功能：按第一帧的实际格式创建裁剪、转换及重采样过滤器。
     * 参数：first — 借用的原始音视频帧，本函数不接管所有权。
     * 返回：无返回值。
     */
    void OpenFilters(const AVFrame* first);

    /**
     * 功能：取尽过滤结果，设置有效时间并送入编码器。
     * 参数：无。
     * 返回：停止接收时的AVERROR(EAGAIN)或AVERROR_EOF；其他错误抛异常。
     */
    int ReceiveFiltered();

    /**
     * 功能：检查取消请求，收到请求时抛出取消异常。
     * 参数：无。
     * 返回：无返回值。
     */
    void CheckCancel() const;

    /**
     * 功能：释放已取得的资源；允许部分初始化状态，不向外抛异常。
     * 参数：无。
     * 返回：无返回值。
     */
    void Cleanup() noexcept;
    const AVStream* source_;
    const TranscodeOptions& options_;
    TranscodeMetrics& metrics_;
    const std::atomic<bool>* cancel_;
    // S06同步借用已解码视频做预览；回调不得保存AVFrame裸地址，S03默认不使用。
    std::function<void(const AVFrame*)> decodedVideo_;
    std::function<void(AVFrame*)> consume_;
    std::optional<SourceFrameRange> range_;
    bool video_, filterEnded_ = false;
    int64_t clipStartUs_, lastInputPts_ = AV_NOPTS_VALUE;
    AVCodecContext* decoder_ = nullptr;
    std::unique_ptr<Mp4TrackEncoder> ownedEncoder_;
    const AVCodecContext* target_ = nullptr;
    AVFilterGraph* graph_ = nullptr;
    AVFilterContext* filterSource_ = nullptr;
    AVFilterContext* filterSink_ = nullptr;
    Frame decoded_, filtered_;
    int firstWidth_ = 0, firstHeight_ = 0, firstFormat_ = -1, firstRate_ = 0;
    std::string firstLayout_;
};
}
