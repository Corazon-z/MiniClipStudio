// 用途：分发命令行媒体功能，并运行录音、WAV转换等小实验。
#pragma once
namespace miniclip {

/**
 * 功能：解析命令行参数，调用对应的媒体功能。
 * 参数：argc — 启动参数个数，包含程序名。
 * 参数：argv — 启动参数数组，Windows宽字符串。
 * 返回：进程退出码；各子命令约定见对应入口。
 */
int RunAudioCommands(int argc, wchar_t** argv);
}
