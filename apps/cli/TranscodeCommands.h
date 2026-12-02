// 用途：解析MP4导出命令，显示进度并处理取消。
#pragma once
namespace miniclip {

/**
 * 功能：解析转码选项，执行MP4导出并打印指标。
 * 参数：argc — 启动参数个数，包含程序名。
 * 参数：argv — 启动参数数组，Windows宽字符串。
 * 返回：0表示导出完成，3表示取消，2表示用法不正确；失败向外抛异常。
 */
int RunTranscodeCommand(int argc, wchar_t** argv);
}
