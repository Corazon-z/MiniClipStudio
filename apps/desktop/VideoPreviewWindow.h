// 用途：视频预览界面，负责播放控制、画面绘制和安全关窗。
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <memory>
#include <optional>
#include <string>

namespace miniclip {
class TimelinePreviewFile;

/**
 * 功能：选择文件后打开或激活视频预览窗口。
 * 参数：owner — 所属窗口句柄；空句柄表示独立窗口。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 参数：initialSeconds — 可选的源文件定位，传入时先显示该位置并暂停。
 * 返回：预览窗口句柄；取消选文件时为空，创建失败时抛异常。
 */
HWND OpenVideoPreviewWindow(HWND owner, const std::wstring& file = L"", std::optional<double> initialSeconds = std::nullopt);

/// 功能：播放已准备好的作品；参数：owner — 所属窗口；file — 播放期间保活的临时文件；返回：预览窗口句柄。
HWND OpenTimelinePreviewWindow(HWND owner, std::shared_ptr<const TimelinePreviewFile> file);

/**
 * 功能：运行独立视频预览窗口的消息循环。
 * 参数：file — 本地输入文件路径（Windows宽字符串）。
 * 返回：预览窗口退出码；播放失败时非0。
 */
int RunVideoPreviewWindow(const std::wstring& file);

/**
 * 功能：处理视频预览窗口的键盘导航消息。
 * 参数：message — 输入/输出参数：消息循环取得的Windows消息。
 * 返回：true表示消息已处理，false表示调用方继续分发。
 */
bool ProcessVideoPreviewMessage(MSG& message);

/**
 * 功能：检查视频预览窗口是否仍存在。
 * 参数：无。
 * 返回：窗口仍存在时为true。
 */
bool IsVideoPreviewWindowOpen();
/**
 * 功能：向视频预览窗口投递正常关闭请求。
 * 参数：无。
 * 返回：无返回值。
 */
void RequestVideoPreviewClose();
}
