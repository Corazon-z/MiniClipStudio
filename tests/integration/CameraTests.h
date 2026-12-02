// 用途：验证采集会话的像素、停止、文件收尾和线程回收。
#pragma once
#include <string>
namespace miniclip {

/**
 * 功能：检查预览像素、停止、失败以及会话重启和回收。
 * 参数：source — 已知测试素材的输入路径。
 * 参数：output — 新输出文件的路径；不得覆盖已有文件。
 * 返回：无返回值。
 */
void TestCameraSession(const std::wstring& source, const std::wstring& output);

/**
 * 功能：在独立控制台中触发中断，并核对录制已正确收尾。
 * 参数：source — 已知测试素材的输入路径。
 * 参数：output — 新输出文件的路径；不得覆盖已有文件。
 * 参数：controlBreak — true发送Ctrl+Break，false发送Ctrl+C。
 * 返回：无返回值。
 */
void TestConsoleRecordingStop(const std::wstring& source, const std::wstring& output, bool controlBreak);
}
