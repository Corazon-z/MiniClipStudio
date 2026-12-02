// 用途：验证区域坐标和测试色块窗口的真实采集。
#pragma once
#include <string>
namespace miniclip {
/**
 * 功能：检查反向拖动、负坐标、裁边及尺寸限制。
 * 参数：无。
 * 返回：无返回值。
 */
void TestScreenRegion();
/**
 * 功能：录制测试自己的色块窗口，并检查实际采集像素。
 * 参数：output — 新输出文件的路径；不得覆盖已有文件。
 * 返回：无返回值。
 */
void TestScreenCapture(const std::wstring& output);
/** 发布测试自有色块并检查停止及发送统计。参数：无。返回：无，失败抛异常。 */
void TestScreenStream();
}
