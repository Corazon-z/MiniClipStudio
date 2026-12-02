// 用途：按媒体时间解码、重采样音轨，支持预览跳转和取消。
#pragma once
#include "../../playback/PreviewTypes.h"
namespace miniclip {
/**
 * 功能：从目标位置解码音轨，交付带时间位置的预览PCM块。
 * 参数：source — 自有预览源信息，包含所选轨道和共同时间原点。
 * 参数：targetUs — 相对媒体起点的目标位置，微秒。
 * 参数：control — 借用停止标志和代次号的读取控制信息，不能比会话活得更久。
 * 参数：consume — 同步接收自有PCM块或画面的回调；抛异常可终止处理。
 * 返回：解码末尾位置等结果；停止或旧代取消时抛PreviewInterrupted。
 * 注意：同步在调用线程执行耗时工作；GUI应交给后台会话调用。
 */
PreviewDecodeResult DecodePreviewAudio(const PreviewSource& source, int64_t targetUs,
    PreviewReadControl control, const std::function<void(PreviewAudioBlock)>& consume);
}
