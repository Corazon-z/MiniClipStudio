// 用途：写入MP4草稿，完成收尾后安全发布正式文件。
#pragma once
#include "../ffmpeg/FfmpegSupport.h"

namespace miniclip {
// 独占临时文件+自定义AVIO，使MP4封装器可写包/回填文件说明。
// Context仅借用；编码轨道不能释放它或pb。必须先销毁轨道，再销毁本对象。
class Mp4Output {
public:

    /**
     * 功能：独占创建MP4草稿，并连接FFmpeg自定义文件IO。
     * 参数：destination — 新输出文件的路径；不得覆盖已有文件。
     * 返回：无（构造函数）。
     */
    explicit Mp4Output(const std::wstring& destination);

    /**
     * 功能：释放文件和封装资源，删除尚未发布的草稿。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~Mp4Output();

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    Mp4Output(const Mp4Output&) = delete;

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    Mp4Output& operator=(const Mp4Output&) = delete;

    /**
     * 功能：取得MP4封装上下文，供编码轨道借用。
     * 参数：无。
     * 返回：借用的输出上下文，不能释放其自身或pb。
     */
    AVFormatContext* Context() const { return format_; }

    /**
     * 功能：将已配置的输出轨道写入MP4文件头。
     * 参数：无。
     * 返回：无返回值。
     */
    void WriteHeader();

    /**
     * 功能：把编码包按轨道时间交错写入MP4。
     * 参数：packet — 包对象归调用方；封装器会消费其中的内容引用。
     * 返回：无返回值。
     */
    void WritePacket(AVPacket* packet);

    /**
     * 功能：写MP4尾部、刷新缓冲并关闭草稿，等待Publish。
     * 参数：无。
     * 返回：无返回值。
     */
    void Finish();

    /**
     * 功能：将已完成的草稿改为目标文件名，拒绝覆盖已有文件。
     * 参数：无。
     * 返回：无返回值。
     */
    void Publish();

    /**
     * 功能：读取收尾后记录的最终文件字节数。
     * 参数：无。
     * 返回：已Finish的临时文件字节数，尚未Finish时为0。
     */
    uint64_t Bytes() const { return bytes_; }
private:

    /**
     * 功能：将FFmpeg给出的字节写入自有草稿文件。
     * 参数：opaque — 登记回调时附带的借用上下文指针；回调不能释放它。
     * 参数：data — 待写入的字节缓冲，只在本次回调中借用。
     * 参数：size — 本次写入字节数。
     * 返回：写入字节数；短写或失败返回AVERROR(EIO)。
     */
    static int Write(void* opaque, const uint8_t* data, int size);

    /**
     * 功能：为FFmpeg文件IO移动字节位置，或查询文件大小。
     * 参数：opaque — 登记回调时附带的借用上下文指针；回调不能释放它。
     * 参数：offset — 文件定位的字节偏移。
     * 参数：whence — 定位基准，或AVSEEK_SIZE大小查询标志。
     * 返回：新字节位置或文件大小；失败返回负FFmpeg错误码。
     */
    static int64_t Seek(void* opaque, int64_t offset, int whence);

    /**
     * 功能：释放已取得的资源；允许部分初始化状态，不向外抛异常。
     * 参数：无。
     * 返回：无返回值。
     */
    void Cleanup() noexcept;
    std::wstring destination_, temporary_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    AVFormatContext* format_ = nullptr;
    AVIOContext* io_ = nullptr;
    bool owned_ = false, header_ = false, finished_ = false, published_ = false;
    uint64_t bytes_ = 0;
};
}
