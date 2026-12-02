// 用途：验证音视频预览的解码、同步、跳转和停止。
#pragma once
#include <string>

/**
 * 功能：分别解码预览音视频，输出可独立核对的数据。
 * 参数：input — 本地输入文件路径（Windows宽字符串）。
 * 参数：targetSeconds — 相对媒体起点的目标位置，秒。
 * 参数：outputPrefix — 输出路径或输出前缀；成品文件不得覆盖已有文件。
 * 返回：无返回值。
 */
void InspectPreviewDecoders(const std::wstring& input, double targetSeconds, const std::wstring& outputPrefix);

/**
 * 功能：验证播放、暂停、跳转及停止后的线程回收。
 * 参数：input — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void TestVideoPlayback(const std::wstring& input);

/**
 * 功能：播放已知素材并打印队列、时钟和绘制统计。
 * 参数：input — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void MeasureVideoPlayback(const std::wstring& input);
