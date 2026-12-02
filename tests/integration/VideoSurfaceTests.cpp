// 用途：用内存画布检查绘图、像素方向和双缓冲行为。
#include "VideoSurfaceTests.h"
#include "../../src/platform/windows/output/VideoSurface.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#pragma comment(lib, "Gdi32.lib")
using namespace miniclip;
namespace {

/**
 * 功能：验证测试条件，不成立时抛出带说明的异常。
 * 参数：good — 待验证的条件。
 * 参数：reason — 条件不成立时抛出的错误说明。
 * 返回：无返回值。
 */
void RequireSurface(bool good, const char* reason) {
    if (!good) throw std::runtime_error(reason);
}

// 测试拥有一张自上向下的32位DIB，并把它选入内存DC；离开作用域时恢复原对象后释放。
struct SurfaceCanvas {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ original = nullptr;
    uint32_t* pixels = nullptr;
    int width, height;

    /**
     * 功能：创建测试用内存DC与像素画布。
     * 参数：w — 宽度，像素。
     * 参数：h — 高度，像素。
     * 返回：无（构造函数）。
     */
    SurfaceCanvas(int w, int h) : width(w), height(h) {
        try {
            dc = CreateCompatibleDC(nullptr);
            if (!dc) throw std::runtime_error("Create surface test DC failed");
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height;
            info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
            void* memory = nullptr;
            bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &memory, nullptr, 0);
            if (!bitmap || !memory) throw std::runtime_error("Create surface test DIB failed");
            pixels = static_cast<uint32_t*>(memory);
            original = SelectObject(dc, bitmap);
            if (!original || original == HGDI_ERROR) throw std::runtime_error("Select surface test bitmap failed");
            std::fill_n(pixels, width * height, 0x00555555U);
        } catch (...) { Release(); throw; }
    }

    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    SurfaceCanvas(const SurfaceCanvas&) = delete;
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    SurfaceCanvas& operator=(const SurfaceCanvas&) = delete;

    /**
     * 功能：恢复原GDI对象，释放测试画布。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~SurfaceCanvas() { Release(); }

    /**
     * 功能：恢复原GDI对象，并释放自有位图和内存DC。
     * 参数：无。
     * 返回：无返回值。
     */
    void Release() {
        if (dc && original && original != HGDI_ERROR) SelectObject(dc, original);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        bitmap = nullptr; dc = nullptr; original = nullptr;
    }

    /**
     * 功能：读取测试画布指定位置的像素。
     * 参数：x — 横坐标，像素。
     * 参数：y — 纵坐标，像素。
     * 返回：该位置的32位BGRA像素值。
     */
    uint32_t At(int x, int y) const { return pixels[y * width + x] & 0x00FFFFFFU; }

    /**
     * 功能：读取测试画布的矩形范围。
     * 参数：无。
     * 返回：覆盖测试画布的RECT。
     */
    RECT Bounds() const { return {0, 0, width, height}; }
};

/**
 * 功能：按给定颜色构造自有BGRA测试画面。
 * 参数：width — 宽度，像素。
 * 参数：height — 高度，像素。
 * 参数：colors — 按像素排列的测试颜色值。
 * 返回：独占BGRA像素的测试画面。
 */
PreviewPicture Picture(int width, int height, const std::vector<uint32_t>& colors) {
    RequireSurface(colors.size() == static_cast<size_t>(width) * height, "Invalid test color count");
    PreviewPicture picture;
    picture.width = width; picture.height = height; picture.bgra.resize(colors.size() * 4);
    std::memcpy(picture.bgra.data(), colors.data(), picture.bgra.size());
    return picture;
}

/**
 * 功能：刷新GDI批处理，保证后续像素读取可观察到绘制结果。
 * 参数：无。
 * 返回：无返回值。
 */
void FlushSurface() { RequireSurface(GdiFlush() != FALSE, "Flush surface test GDI writes failed"); }
}

/**
 * 功能：检查画面比例、方向、双缓冲和异常输入处理。
 * 参数：无。
 * 返回：无返回值。
 */
void TestVideoSurface() {
    constexpr uint32_t red = 0x00FF0000, green = 0x0000FF00, blue = 0x000000FF, white = 0x00FFFFFF;
    SurfaceCanvas canvas(8, 8);
    auto picture = Picture(2, 2, {red, green, blue, white});
    const auto original = picture.bgra;
    RequireSurface(DrawPreviewPicture(canvas.dc, canvas.Bounds(), &picture), "Draw BGRA test picture failed");
    FlushSurface();
    RequireSurface(canvas.At(0, 0) == red && canvas.At(7, 0) == green &&
        canvas.At(0, 7) == blue && canvas.At(7, 7) == white, "BGRA channel order or top-down orientation is wrong");
    RequireSurface(picture.bgra == original, "Surface renderer modified source pixels");

    // 横画面放进正方形：有效区域在中间四行，上下各两行必须是黑边。
    picture = Picture(4, 2, {red, red, red, red, blue, blue, blue, blue});
    RequireSurface(DrawPreviewPicture(canvas.dc, canvas.Bounds(), &picture), "Draw landscape letterbox failed");
    FlushSurface();
    RequireSurface(canvas.At(4, 0) == 0 && canvas.At(4, 1) == 0 && canvas.At(4, 6) == 0 && canvas.At(4, 7) == 0,
        "Landscape picture lost top/bottom black bars");
    RequireSurface(canvas.At(4, 2) == red && canvas.At(4, 5) == blue, "Landscape aspect fit changed picture orientation");

    picture = Picture(2, 4, {green, green, green, green, white, white, white, white});
    RequireSurface(DrawPreviewPicture(canvas.dc, canvas.Bounds(), &picture), "Draw portrait letterbox failed");
    FlushSurface();
    RequireSurface(canvas.At(0, 4) == 0 && canvas.At(1, 4) == 0 && canvas.At(6, 4) == 0 && canvas.At(7, 4) == 0,
        "Portrait picture lost left/right black bars");
    RequireSurface(canvas.At(2, 0) == green && canvas.At(5, 7) == white, "Portrait aspect fit changed picture orientation");

    RequireSurface(DrawPreviewPicture(canvas.dc, canvas.Bounds(), nullptr), "Clear empty preview failed");
    FlushSurface();
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x)
        RequireSurface(canvas.At(x, y) == 0, "Empty preview did not clear old picture");
    picture.bgra.resize(4);
    RequireSurface(!DrawPreviewPicture(canvas.dc, canvas.Bounds(), &picture), "Undersized picture buffer was accepted");
    RequireSurface(!DrawPreviewPicture(nullptr, canvas.Bounds(), nullptr), "Null target DC was accepted");
    RequireSurface(DrawPreviewPicture(canvas.dc, RECT{0, 0, 0, 0}, nullptr), "Empty viewport should be a successful no-op");
    FlushSurface();

    // 绘制只影响调用者给定的矩形，不能擦掉旁边的控件或其他面板。
    std::fill_n(canvas.pixels, 64, 0x00555555U);
    RequireSurface(DrawPreviewPicture(canvas.dc, RECT{2, 2, 6, 6}, nullptr), "Clear inset preview failed");
    FlushSurface();
    RequireSurface(canvas.At(0, 0) == 0x00555555 && canvas.At(7, 7) == 0x00555555 && canvas.At(3, 3) == 0,
        "Surface renderer painted outside supplied bounds");
    // 双缓冲必须保留相同颜色/黑边；非法源不能把窗口上的上一幅图清掉。
    BufferedVideoSurface buffered;
    picture = Picture(2, 2, {red, green, blue, white});
    RequireSurface(buffered.Draw(canvas.dc, canvas.Bounds(), &picture), "Buffered draw failed");
    FlushSurface();
    RequireSurface(canvas.At(0, 0) == red && canvas.At(7, 7) == white, "Buffered pixel orientation changed");
    auto invalid = picture; invalid.bgra.clear();
    RequireSurface(!buffered.Draw(canvas.dc, canvas.Bounds(), &invalid), "Buffered invalid picture accepted");
    FlushSurface();
    RequireSurface(canvas.At(0, 0) == red, "Failed draw exposed a cleared intermediate frame");
    for (int i = 0; i < 100; ++i) {
        const RECT bounds = (i % 2) ? RECT{2, 2, 6, 6} : canvas.Bounds();
        RequireSurface(buffered.Draw(canvas.dc, bounds, &picture), "Buffered resize/reuse failed");
    }
    RequireSurface(buffered.Draw(canvas.dc, RECT{}, nullptr), "Buffered zero size failed");
    const RECT inset{2,2,6,6};
    RequireSurface(ClearAroundPreview(canvas.dc, canvas.Bounds(), inset, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH))), "Clear panel surround failed");
    FlushSurface();
    RequireSurface(canvas.At(0,0) == white && canvas.At(3,3) != white, "Panel background erased the video viewport");
    std::puts("PASS: GDI BGRA pixels, top-down orientation, aspect-fit black bars, clear and input bounds");
}
