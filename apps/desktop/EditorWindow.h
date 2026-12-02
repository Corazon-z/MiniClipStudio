// 这个模块把素材库、项目读写和现有 S05 预览接到 Win32 编辑器窗口。
#pragma once
#include <Windows.h>

namespace miniclip {
/// 功能：打开或激活编辑器；参数：owner — 主窗口句柄；返回：无，建窗失败时抛异常。
void OpenEditorWindow(HWND owner);

/// 功能：询问编辑器是否仍存在；参数：无；返回：存在时为 true。
bool IsEditorWindowOpen();

/// 功能：发起正常关窗；参数：无；返回：无编辑器或已接受请求时为 true。
bool RequestEditorClose();

/// 功能：处理编辑器的键盘导航；参数：message — GUI 循环中的消息；返回：已处理时为 true。
bool ProcessEditorMessage(MSG& message);
}
