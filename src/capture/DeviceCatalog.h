// 用途：查询音频输入设备，返回自有设备清单。
#pragma once
#include <string>
#include <vector>
namespace miniclip {
struct AudioDevice { std::string name, description; };

/**
 * 功能：查询DirectShow音频设备，并复制名称和描述。
 * 参数：无。
 * 返回：自有设备列表；字符串不依赖FFmpeg清单的寿命。
 */
std::vector<AudioDevice> ListAudioDevices();
}
