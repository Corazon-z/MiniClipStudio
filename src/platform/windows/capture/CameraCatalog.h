// 用途：通过DirectShow查询摄像头及真实采集模式。
#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace miniclip {
struct CameraDevice { std::string name, description; };
struct CameraMode {
    int width = 0, height = 0;
    int64_t frameInterval = 0; // DirectShow单位100ns，保留分数帧率而不擅自取整。
    std::string codec, pixelFormat, description;
    bool supported = false;
};

/**
 * 功能：枚举摄像头，复制唯一标识及显示名称。
 * 参数：无。
 * 返回：自有摄像头列表，含唯一标识及显示名称。
 */
std::vector<CameraDevice> ListCameraDevices();

/**
 * 功能：查询指定摄像头的尺寸、格式和帧间隔范围。
 * 参数：deviceName — 摄像头唯一设备标识。
 * 返回：真实模式列表，含尺寸、格式及是否受支持。
 */
std::vector<CameraMode> ListCameraModes(const std::string& deviceName);
}
