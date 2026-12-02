// 用途：用GDI绘制BGRA画面，并通过内存双缓冲减少闪白。
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "../../../playback/PreviewTypes.h"

namespace miniclip {

/**
 * 功能：清黑底并保持比例绘制BGRA画面。
 * 参数：target — 借用的目标绘图DC。
 * 参数：bounds — 目标绘制矩形。
 * 参数：picture — 待显示或检查的自有BGRA画面；指针形式为空时仅清背景。
 * 返回：绘制成功或零面积无需绘制时为true，否则false。
 */
bool DrawPreviewPicture(HDC target, const RECT& bounds, const PreviewPicture* picture);

/**
 * 功能：只填充视频区以外的窗口背景，保留视频区内容。
 * 参数：target — 借用的目标绘图DC。
 * 参数：client — 窗口客户区矩形。
 * 参数：viewport — 需要保留的视频区域矩形。
 * 参数：background — 背景画刷，函数只借用，不释放。
 * 返回：绘制及恢复DC状态均成功时为true，否则false。
 */
bool ClearAroundPreview(HDC target, const RECT& client, const RECT& viewport, HBRUSH background);
// 窗口独占一份可复用的内存画布：黑边和图像先画完，再一次BitBlt呈现，避免中间清屏闪白/闪黑。
// 仅GUI线程使用，大小不变时复用DC/位图；不可复制GDI资源所有权。
class BufferedVideoSurface {
public:
    /**
     * 功能：初始化BufferedVideoSurface，建立空闲状态。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    BufferedVideoSurface() = default;
    /**
     * 功能：恢复原GDI对象，释放内存DC和位图。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~BufferedVideoSurface();
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    BufferedVideoSurface(const BufferedVideoSurface&) = delete;
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    BufferedVideoSurface& operator=(const BufferedVideoSurface&) = delete;

    /**
     * 功能：在内存中画完整视频，再一次性复制到窗口。
     * 参数：target — 借用的目标绘图DC。
     * 参数：bounds — 目标绘制矩形。
     * 参数：picture — 待显示或检查的自有BGRA画面；指针形式为空时仅清背景。
     * 返回：绘制成功或零面积无需绘制时为true，输入或GDI失败时为false。
     */
    bool Draw(HDC target, const RECT& bounds, const PreviewPicture* picture);
private:

    /**
     * 功能：按目标尺寸创建或复用内存绘图缓冲。
     * 参数：target — 借用的目标绘图DC。
     * 参数：width — 宽度，像素。
     * 参数：height — 高度，像素。
     * 返回：缓冲区可用时为true，创建失败时为false。
     */
    bool Resize(HDC target, int width, int height);
    /**
     * 功能：恢复原GDI对象，并释放自有位图和内存DC。
     * 参数：无。
     * 返回：无返回值。
     */
    void Release();
    HDC memory_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ original_ = nullptr;
    int width_ = 0, height_ = 0;
};
}
