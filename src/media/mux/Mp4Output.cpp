// 用途：写入MP4草稿，完成收尾后安全发布正式文件。
#define NOMINMAX
#include "Mp4Output.h"
#include <cerrno>
#include <filesystem>

namespace miniclip {

/**
 * 功能：独占创建MP4草稿，并连接FFmpeg自定义文件IO。
 * 参数：destination — 新输出文件的路径；不得覆盖已有文件。
 * 返回：无（构造函数）。
 */
Mp4Output::Mp4Output(const std::wstring& destination) : destination_(destination) {
    static std::atomic<uint64_t> sequence{0};
    temporary_ = destination + L".part-" + std::to_wstring(GetCurrentProcessId()) + L"-"
        + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(sequence.fetch_add(1));
    try {
        file_ = CreateFileW(temporary_.c_str(), GENERIC_WRITE | GENERIC_READ, 0, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) throw std::runtime_error("Create export temporary file failed");
        owned_ = true;
        Check(avformat_alloc_output_context2(&format_, nullptr, "mp4", nullptr), "Create MP4 output");
        if (!format_) throw std::bad_alloc();
        auto* buffer = static_cast<unsigned char*>(av_malloc(128 * 1024));
        if (!buffer) throw std::bad_alloc();
        io_ = avio_alloc_context(buffer, 128 * 1024, 1, this, nullptr, Write, Seek);
        if (!io_) { av_free(buffer); throw std::bad_alloc(); }
        format_->pb = io_; // 借用；Cleanup负责释放，format不拥有自定义IO
        format_->flags |= AVFMT_FLAG_CUSTOM_IO;
    } catch (...) { Cleanup(); throw; }
}

/**
 * 功能：释放文件和封装资源，删除尚未发布的草稿。
 * 参数：无。
 * 返回：无（析构函数）。
 */
Mp4Output::~Mp4Output() { Cleanup(); }

/**
 * 功能：释放已取得的资源；允许部分初始化状态，不向外抛异常。
 * 参数：无。
 * 返回：无返回值。
 */
void Mp4Output::Cleanup() noexcept {
    if (format_) { format_->pb = nullptr; avformat_free_context(format_); format_ = nullptr; }
    if (io_) { av_freep(&io_->buffer); avio_context_free(&io_); }
    if (file_ != INVALID_HANDLE_VALUE) { CloseHandle(file_); file_ = INVALID_HANDLE_VALUE; }
    if (owned_ && !published_ && !DeleteFileW(temporary_.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
        std::fprintf(stderr, "Export cleanup failed: %lu\n", GetLastError());
    owned_ = false;
}

/**
 * 功能：将FFmpeg给出的字节写入自有草稿文件。
 * 参数：opaque — 登记回调时附带的借用上下文指针；回调不能释放它。
 * 参数：data — 待写入的字节缓冲，只在本次回调中借用。
 * 参数：size — 本次写入字节数。
 * 返回：写入字节数；短写或失败返回AVERROR(EIO)。
 */
int Mp4Output::Write(void* opaque, const uint8_t* data, int size) {
    auto* self = static_cast<Mp4Output*>(opaque);
    DWORD written = 0;
    if (size < 0 || !WriteFile(self->file_, data, static_cast<DWORD>(size), &written, nullptr)
        || written != static_cast<DWORD>(size)) return AVERROR(EIO);
    return size;
}

/**
 * 功能：为FFmpeg文件IO移动字节位置，或查询文件大小。
 * 参数：opaque — 登记回调时附带的借用上下文指针；回调不能释放它。
 * 参数：offset — 文件定位的字节偏移。
 * 参数：whence — 定位基准，或AVSEEK_SIZE大小查询标志。
 * 返回：新字节位置或文件大小；失败返回负FFmpeg错误码。
 */
int64_t Mp4Output::Seek(void* opaque, int64_t offset, int whence) {
    auto* self = static_cast<Mp4Output*>(opaque);
    LARGE_INTEGER value{}, position{};
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) return GetFileSizeEx(self->file_, &value) ? value.QuadPart : AVERROR(EIO);
    DWORD method;
    if (whence == SEEK_SET) method = FILE_BEGIN;
    else if (whence == SEEK_CUR) method = FILE_CURRENT;
    else if (whence == SEEK_END) method = FILE_END;
    else return AVERROR(EINVAL);
    value.QuadPart = offset;
    return SetFilePointerEx(self->file_, value, &position, method) ? position.QuadPart : AVERROR(EIO);
}

/**
 * 功能：将已配置的输出轨道写入MP4文件头。
 * 参数：无。
 * 返回：无返回值。
 */
void Mp4Output::WriteHeader() {
    if (header_) throw std::logic_error("MP4 header already written");
    Check(avformat_write_header(format_, nullptr), "Write MP4 header");
    header_ = true;
}

/**
 * 功能：把编码包按轨道时间交错写入MP4。
 * 参数：packet — 包对象归调用方；封装器会消费其中的内容引用。
 * 返回：无返回值。
 */
void Mp4Output::WritePacket(AVPacket* packet) {
    if (!header_ || finished_) throw std::logic_error("MP4 packet outside output session");
    Check(av_interleaved_write_frame(format_, packet), "Mux MP4 packet");
}

/**
 * 功能：写MP4尾部、刷新缓冲并关闭草稿，等待Publish。
 * 参数：无。
 * 返回：无返回值。
 */
void Mp4Output::Finish() {
    if (!header_ || finished_) throw std::logic_error("MP4 finish outside output session");
    Check(av_write_trailer(format_), "Write MP4 trailer");
    avio_flush(io_);
    Check(io_->error, "Flush MP4 IO");
    if (!FlushFileBuffers(file_)) throw std::runtime_error("Flush export file failed");
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file_, &size)) throw std::runtime_error("Read export size failed");
    bytes_ = static_cast<uint64_t>(size.QuadPart);
    if (!CloseHandle(file_)) throw std::runtime_error("Close export file failed");
    file_ = INVALID_HANDLE_VALUE;
    finished_ = true;
}

/**
 * 功能：将已完成的草稿改为目标文件名，拒绝覆盖已有文件。
 * 参数：无。
 * 返回：无返回值。
 */
void Mp4Output::Publish() {
    if (!finished_ || published_) throw std::logic_error("MP4 publish outside output session");
    if (!MoveFileExW(temporary_.c_str(), destination_.c_str(), MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Publish MP4 failed / 目标可能已存在");
    published_ = true;
}
}
