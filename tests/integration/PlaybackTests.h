// 用途：验证音频解码、播放控制和真实设备回收。
#pragma once
#include <string>

/**
 * 功能：把测试音轨解码为原始PCM文件，供数值检查。
 * 参数：input — 本地输入文件路径（Windows宽字符串）。
 * 参数：output — 新输出文件的路径；不得覆盖已有文件。
 * 返回：无返回值。
 */
void DecodePlaybackFixture(const std::wstring& input, const std::wstring& output);

/**
 * 功能：用真实默认输出设备静音测试播放、暂停及重启。
 * 参数：input — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void TestPlaybackDevice(const std::wstring& input);
