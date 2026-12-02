// 用途：拍摄与区域录屏界面，负责参数选择、预览绘图和安全退出。
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
namespace miniclip {

/**
 * 功能：打开或激活拍摄与区域录屏窗口。
 * 参数：owner — 所属窗口句柄；空句柄表示独立窗口。
 * 返回：拍摄窗口句柄；创建失败时抛异常。
 */
HWND OpenCameraWindow(HWND owner);

/**
 * 功能：运行独立拍摄窗口的消息循环。
 * 参数：无。
 * 返回：窗口消息循环的退出码；消息读取失败时抛异常。
 */
int RunCameraWindow();
/**
 * 功能：检查拍摄窗口是否仍存在。
 * 参数：无。
 * 返回：窗口仍存在时为true。
 */
bool IsCameraWindowOpen();
/**
 * 功能：向拍摄窗口投递正常关闭请求。
 * 参数：无。
 * 返回：无返回值。
 */
void RequestCameraClose();
/**
 * 功能：处理拍摄窗口内的Tab等键盘导航消息。
 * 参数：message — 输入/输出参数：消息循环取得的Windows消息。
 * 返回：true表示消息已处理，false表示调用方继续分发。
 */
bool ProcessCameraMessage(MSG& message);
}
