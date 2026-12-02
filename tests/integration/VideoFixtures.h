// 用途：生成带B帧延迟的素材，检查编解码是否完整收尾。
#pragma once
#include <string>

/**
 * 功能：生成8帧带B帧延迟的视频，检查解码收尾。
 * 参数：path — 新测试素材的输出路径，不应已存在。
 * 返回：无返回值。
 */
void MakeDelayedVideoFixture(const std::wstring& path);
