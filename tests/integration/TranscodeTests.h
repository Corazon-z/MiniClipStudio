// 用途：生成已知素材，重解转码结果并检查取消行为。
#pragma once
#include <string>

/**
 * 功能：生成已知亮度与音频频率的转码测试素材。
 * 参数：path — 新测试素材的输出路径，不应已存在。
 * 参数：audioOffset — 是否为测试音轨增加已知时间偏移。
 * 参数：benchmark — 是否生成更大的性能实验素材。
 * 返回：无返回值。
 */
void MakeTranscodeFixture(const std::wstring& path, bool audioOffset = false, bool benchmark = false);

/**
 * 功能：重新读取导出文件，打印帧数、内容及时间的JSON检查结果。
 * 参数：path — 本地输入文件路径（Windows宽字符串）。
 * 返回：无返回值。
 */
void InspectTranscode(const std::wstring& path);

/**
 * 功能：检查预取消及处理中取消，不应发布半成品。
 * 参数：input — 本地输入文件路径（Windows宽字符串）。
 * 参数：output — 新输出文件的路径；不得覆盖已有文件。
 * 返回：无返回值。
 */
void TestTranscodeCancellation(const std::wstring& input, const std::wstring& output);
