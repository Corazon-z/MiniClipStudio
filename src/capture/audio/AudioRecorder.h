// 用途：打开音频输入，解码后交给WavWriter转换并保存。
#pragma once
#include "../DeviceCatalog.h"
#include <atomic>
#include <cstdint>
namespace miniclip {
struct CaptureOptions {
    // device是UTF-8设备标识；inputFile为空表示麦克风，非空表示文件转换实验。
    std::string device, inputFile;
    // Windows宽字符输出路径，支持中文；交给FFmpeg前显式转成UTF-8。
    std::wstring outputFile;
    // 单位为秒；0表示不自动计时停止，等用户发出取消请求。
    double durationSeconds = 0;
};
// 一次任务的结果。GUI必须在线程退出并join后再读取这些普通成员。
struct CaptureResult {
    // success只在WAV正常收尾并发布后置true；cancelled用于尚无有效录音的取消。
    bool success = false, cancelled = false;
    int64_t samples = 0; // 每声道样本数
    // 成功路径或可读错误说明；不保存FFmpeg指针，避免结果带出失效资源。
    std::string message;
};

/**
 * 功能：打开音频输入，解码、重采样并保存WAV。
 * 参数：第1项（未命名） — 采集配置，包括输入、输出路径和目标格式。
 * 参数：cancel — 共享的取消标志；为true时结束输入，由本函数完成保存收尾。
 * 参数：progress — 输出参数：累计写入的音频帧数，以原子方式供界面读取。
 * 返回：成功、取消或失败状态，以及实际写入音频帧数和说明。
 * 注意：同步在调用线程执行耗时工作；GUI应交给后台会话调用。
 * 注意：停止输入后仍尝试保存已取得的有效录音；预取消或无样本可能不生成成品。
 */
CaptureResult RunAudioCapture(const CaptureOptions&, const std::atomic<bool>& cancel,
    std::atomic<int64_t>& progress);

/**
 * 功能：生成已知测试声音，并保存为WAV。
 * 参数：outputFile — 输出路径或输出前缀；成品文件不得覆盖已有文件。
 * 参数：stereo — true生成左右不同的测试声音，false生成默认测试音。
 * 返回：WAV生成结果及实际写入音频帧数。
 */
CaptureResult WriteSyntheticAudio(const std::wstring& outputFile, bool stereo = false);

}
