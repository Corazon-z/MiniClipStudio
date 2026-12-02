// 用途：解析摄像头与区域录屏命令，处理停止和结果输出。
#pragma once
namespace miniclip {

/**
 * 功能：解析摄像头或录屏参数，完成采集并打印结果。
 * 参数：argc — 启动参数个数，包含程序名。
 * 参数：argv — 启动参数数组，Windows宽字符串。
 * 返回：0表示成片已保存，3表示未发布或选择取消，2表示用法不正确；运行错误向外抛异常。
 */
int RunCameraCommand(int argc, wchar_t** argv);
}
