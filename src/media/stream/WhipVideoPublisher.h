// 将后台线程交来的桌面画面转换、编码并发布到本机 MediaMTX。
#pragma once
#include "../ffmpeg/FfmpegSupport.h"

struct SwsContext;

namespace miniclip {
inline constexpr char LocalWhipEndpoint[] = "http://127.0.0.1:18889/miniclip-screen/whip";
inline constexpr wchar_t LocalWatchPage[] = L"http://127.0.0.1:18889/miniclip-screen/";
inline constexpr int LocalStreamMaxFps = 30;

struct WhipVideoStats {
    int width = 0, height = 0;
    int64_t frames = 0, packets = 0, bytes = 0;
    double connectMs = 0, convertMs = 0, encodeMs = 0, sendMs = 0;
};

// 由采集工作线程独占。拥有编码器、封装器、颜色转换器和可复用帧包。
class WhipVideoPublisher {
public:
    /** 建立空的发布对象。参数：无。返回：无。 */
    WhipVideoPublisher() = default;
    /** 关闭仍在使用的会话并释放 FFmpeg 资源。参数：无。返回：无。 */
    ~WhipVideoPublisher() noexcept;
    WhipVideoPublisher(const WhipVideoPublisher&) = delete;
    WhipVideoPublisher& operator=(const WhipVideoPublisher&) = delete;

    /** 准备编码器并连接本机服务器。参数：源区宽、高和采集 fps。返回：无，失败抛异常。 */
    void Open(int sourceWidth, int sourceHeight, int fps);
    /** 转换、编码并发送。参数：借用的源帧、相对采集起点的微秒。返回：无。 */
    void Publish(const AVFrame& source, int64_t ptsUs);
    /** 排空编码器并关闭输出。参数：无。返回：无，失败抛异常。 */
    void Finish();
    /** 读取累计耗时与计数。参数：无。返回：统计副本。 */
    WhipVideoStats Stats() const { return stats_; }

private:
    /** 取出当前可用包并发送。参数：无。返回：EAGAIN 或 EOF。 */
    int SendAvailablePackets();

    AVCodecContext* encoder_ = nullptr;
    AVFormatContext* output_ = nullptr;
    AVStream* stream_ = nullptr;
    SwsContext* converter_ = nullptr;
    AVDictionary* options_ = nullptr;
    Frame frame_;
    Packet packet_;
    WhipVideoStats stats_;
    int64_t lastPts_ = AV_NOPTS_VALUE;
    int sourceWidth_ = 0, sourceHeight_ = 0;
    AVPixelFormat sourceFormat_ = AV_PIX_FMT_NONE;
    bool headerWritten_ = false;
};
}
