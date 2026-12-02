// 用途：生成内容和时间已知的音视频预览素材。
#pragma once
#include <string>

enum class PreviewFixtureKind { AudioVideo, DelayedAudio, SilentVideo, VariableRate, ShortAudio };

/**
 * 功能：生成多GOP、可变帧率或音轨延迟等预览测试素材。
 * 参数：file — 新测试素材的输出路径，不应已存在。
 * 参数：kind — 需要生成的测试素材类型。
 * 返回：无返回值。
 */
void MakePreviewFixture(const std::wstring& file, PreviewFixtureKind kind);
