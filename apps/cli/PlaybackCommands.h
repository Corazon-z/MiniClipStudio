// 用途：解析音频播放命令，处理暂停、音量和停止。
#pragma once
namespace miniclip {

/**
 * 功能：按命令行选项播放音频，处理暂停、停止及状态输出。
 * 参数：argc — 启动参数个数，包含程序名。
 * 参数：argv — 启动参数数组，Windows宽字符串。
 * 返回：0表示完成，3表示停止，2表示用法不正确；失败向外抛异常。
 */
int RunPlaybackCommand(int argc, wchar_t** argv);
}
