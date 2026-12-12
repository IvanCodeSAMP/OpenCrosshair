// SPDX-License-Identifier: MIT
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "crosshair.h"

#include <objidl.h>
#include <gdiplus.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace {

constexpr wchar_t kOverlayClass[] = L"OpenCrosshairOverlay";
constexpr UINT kBaseDpi = 96;
constexpr UINT kKeepWindowBounds = SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE;

void hideOverlay(HWND hwnd) {
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kKeepWindowBounds | SWP_HIDEWINDOW | SWP_NOZORDER);
}

struct Geometry {
    double x = 0, y = 0;
    double length = 0, gap = 0, thickness = 0;
    double circleRadius = 0, circleThickness = 0, dotRadius = 0;
    double outlineWidth = 0;
    COLORREF color = 0, outlineColor = 0;
};

Geometry makeGeometry(const Config& config, const RECT& area, UINT dpi) {
    const double scale = (dpi ? dpi : kBaseDpi) / static_cast<double>(kBaseDpi);
    const auto offset = [scale](double value) {
        return std::clamp(std::isnan(value) ? 0.0 : value,
                          static_cast<double>(kOffsetMin), static_cast<double>(kOffsetMax)) * scale;
    };

    Geometry result;
    result.x = (static_cast<double>(area.left) + area.right) / 2.0 + offset(config.offsetX);
    result.y = (static_cast<double>(area.top) + area.bottom) / 2.0 + offset(config.offsetY);
    result.color = config.color;
    result.outlineColor = config.outlineColor;
    result.outlineWidth = std::max(0, config.outlineWidth) * scale;
    if (config.style == Style::Cross || config.style == Style::CrossDot) {
        result.length = std::max(0, config.size) * scale;
        result.gap = std::max(0, config.gap) * scale;
        result.thickness = std::max(1, config.thickness) * scale;
    }
    if (config.style == Style::Circle || config.style == Style::CircleDot) {
        result.circleRadius = std::max(0, config.circleRadius) * scale;
        result.circleThickness = std::max(1, config.circleThickness) * scale;
    }
    if (config.style == Style::Dot || config.style == Style::CrossDot ||
        config.style == Style::CircleDot) {
        const double diameter = std::isfinite(config.dotSize) ? config.dotSize : 0.0;
        constexpr double maxDiameter = static_cast<double>(std::numeric_limits<int>::max());
        result.dotRadius = std::clamp(diameter, 0.0, maxDiameter) * scale / 2.0;
    }
    return result;
}

bool renderArea(const Geometry& shape, const RECT& clip, RECT& area) {
    const double extent = std::max({
        shape.length > 0 ? std::max(shape.length + shape.gap,
                                    shape.thickness / 2.0 + shape.outlineWidth) : 0.0,
        shape.circleRadius > 0 ? shape.circleRadius + shape.circleThickness / 2.0 +
                                     shape.outlineWidth : 0.0,
        shape.dotRadius > 0 ? shape.dotRadius + shape.outlineWidth : 0.0,
    });
    if (extent <= 0) return false;

    // Запас для сглаживания; обрезаем до границ монитора или предпросмотра.
    const double radius = extent + 1.0;
    const double left = std::max<double>(clip.left, std::floor(shape.x - radius));
    const double top = std::max<double>(clip.top, std::floor(shape.y - radius));
    const double right = std::min<double>(clip.right, std::ceil(shape.x + radius));
    const double bottom = std::min<double>(clip.bottom, std::ceil(shape.y + radius));
    if (left >= right || top >= bottom) return false;
    area = {static_cast<LONG>(left), static_cast<LONG>(top),
            static_cast<LONG>(right), static_cast<LONG>(bottom)};
    return true;
}

Gdiplus::Color opaqueColor(COLORREF color) {
    return Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color));
}

void drawCrosshair(Gdiplus::Graphics& graphics, const Geometry& shape, const RECT& area) {
    using namespace Gdiplus;
    const auto x = static_cast<REAL>(shape.x - area.left);
    const auto y = static_cast<REAL>(shape.y - area.top);
    const Color color = opaqueColor(shape.color);
    const Color outline = opaqueColor(shape.outlineColor);

    const auto drawArms = [&](double width, const Color& ink) {
        const auto gap = static_cast<REAL>(shape.gap);
        const auto reach = static_cast<REAL>(shape.gap + shape.length);
        Pen pen(ink, static_cast<REAL>(width));
        pen.SetLineCap(LineCapFlat, LineCapFlat, DashCapFlat);
        graphics.DrawLine(&pen, x - reach, y, x - gap, y);
        graphics.DrawLine(&pen, x + gap, y, x + reach, y);
        graphics.DrawLine(&pen, x, y - reach, x, y - gap);
        graphics.DrawLine(&pen, x, y + gap, x, y + reach);
    };
    const auto drawDisk = [&](double radius, const Color& ink) {
        const auto r = static_cast<REAL>(radius);
        SolidBrush brush(ink);
        graphics.FillEllipse(&brush, x - r, y - r, 2 * r, 2 * r);
    };
    const auto drawRing = [&](double width, const Color& ink) {
        if (width >= 2 * shape.circleRadius) {
            drawDisk(shape.circleRadius + width / 2.0, ink);
            return;
        }
        const auto r = static_cast<REAL>(shape.circleRadius);
        Pen pen(ink, static_cast<REAL>(width));
        graphics.DrawEllipse(&pen, x - r, y - r, 2 * r, 2 * r);
    };

    if (shape.length > 0) {
        if (shape.outlineWidth > 0) drawArms(shape.thickness + 2 * shape.outlineWidth, outline);
        drawArms(shape.thickness, color);
    }
    if (shape.circleRadius > 0) {
        if (shape.outlineWidth > 0) drawRing(shape.circleThickness + 2 * shape.outlineWidth, outline);
        drawRing(shape.circleThickness, color);
    }
    if (shape.dotRadius > 0) {
        if (shape.outlineWidth > 0) drawDisk(shape.dotRadius + shape.outlineWidth, outline);
        drawDisk(shape.dotRadius, color);
    }
}

class Surface {
public:
    explicit Surface(const RECT& area) {
        const auto width = static_cast<std::int64_t>(area.right) - area.left;
        const auto height = static_cast<std::int64_t>(area.bottom) - area.top;
        constexpr int limit = std::numeric_limits<int>::max();
        if (width <= 0 || width > limit / 4 || height <= 0 || height > limit) return;
        width_ = static_cast<int>(width);
        height_ = static_cast<int>(height);

        // DIB сверху вниз: GDI+ пишет premultiplied BGRA прямо в буфер Win32.
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width_;
        info.bmiHeader.biHeight = -height_;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bitmap_ = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        bits_ = static_cast<BYTE*>(bits);
    }

    ~Surface() {
        if (dc_) {
            if (oldBitmap_) SelectObject(dc_, oldBitmap_);
            DeleteDC(dc_);
        }
        if (bitmap_) DeleteObject(bitmap_);
    }

    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;

    bool render(const Geometry& shape, const RECT& area) const {
        using namespace Gdiplus;
        if (!bitmap_ || !bits_) return false;
        Bitmap bitmap(width_, height_, 4 * width_, PixelFormat32bppPARGB, bits_);
        if (bitmap.GetLastStatus() != Ok) return false;
        Graphics graphics(&bitmap);
        if (graphics.GetLastStatus() != Ok) return false;
        graphics.SetPageUnit(UnitPixel);
        graphics.SetSmoothingMode(SmoothingModeAntiAlias);
        graphics.SetPixelOffsetMode(PixelOffsetModeHalf);
        if (graphics.Clear(Color(0, 0, 0, 0)) != Ok) return false;
        drawCrosshair(graphics, shape, area);
        graphics.Flush(FlushIntentionSync);
        return graphics.GetLastStatus() == Ok;
    }

    HDC sourceDc() {
        if (dc_ || !bitmap_) return dc_;
        dc_ = CreateCompatibleDC(nullptr);
        if (!dc_) return nullptr;
        oldBitmap_ = SelectObject(dc_, bitmap_);
        if (!oldBitmap_ || oldBitmap_ == HGDI_ERROR) {
            DeleteDC(dc_);
            dc_ = nullptr;
            oldBitmap_ = nullptr;
        }
        return dc_;
    }

    HBITMAP bitmap() const { return bitmap_; }
    const BYTE* bits() const { return bits_; }
    int width() const { return width_; }
    int height() const { return height_; }

private:
    int width_ = 0, height_ = 0;
    HBITMAP bitmap_ = nullptr;
    BYTE* bits_ = nullptr;
    HDC dc_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
};

BLENDFUNCTION blendFor(const Config& config) {
    // Применяем общую непрозрачность после композиции обводки и фигур.
    const double opacity = std::isnan(config.opacity) ? 1.0 : std::clamp(config.opacity, 0.0, 1.0);
    return {AC_SRC_OVER, 0, static_cast<BYTE>(std::lround(opacity * 255.0)), AC_SRC_ALPHA};
}

UINT monitorDpi(HMONITOR monitor) {
    UINT x = 0, y = 0;
    if (monitor && SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)) && x != 0) {
        return x;
    }
    const UINT systemDpi = GetDpiForSystem();
    return systemDpi ? systemDpi : kBaseDpi;
}

BOOL CALLBACK collectMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        auto& monitors = *reinterpret_cast<std::vector<Monitor>*>(data);
        monitors.push_back({info.rcMonitor, info.szDevice, monitorDpi(monitor),
                            (info.dwFlags & MONITORINFOF_PRIMARY) != 0});
    }
    return TRUE;
}

LRESULT CALLBACK overlayProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    default: return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

} // namespace

std::vector<Monitor> enumerateMonitors() {
    std::vector<Monitor> monitors;
    EnumDisplayMonitors(nullptr, nullptr, collectMonitor, reinterpret_cast<LPARAM>(&monitors));
    if (monitors.empty()) {
        if (const HMONITOR primary = MonitorFromPoint(POINT{}, MONITOR_DEFAULTTOPRIMARY)) {
            collectMonitor(primary, nullptr, nullptr, reinterpret_cast<LPARAM>(&monitors));
        }
    }
    if (monitors.empty()) {
        const int width = GetSystemMetrics(SM_CXSCREEN);
        const int height = GetSystemMetrics(SM_CYSCREEN);
        monitors.push_back({{0, 0, width > 0 ? width : 800, height > 0 ? height : 600},
                            LR"(\\.\DISPLAY1)", monitorDpi(nullptr), true});
    }
    std::stable_partition(monitors.begin(), monitors.end(), [](const Monitor& monitor) {
        return monitor.isPrimary;
    });
    return monitors;
}

Overlay::Overlay(HINSTANCE instance) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = overlayProc;
    wc.hInstance = instance;
    wc.lpszClassName = kOverlayClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW |
                               WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                           kOverlayClass, kAppName, WS_POPUP, 0, 0, 0, 0,
                           nullptr, nullptr, instance, nullptr);
}

Overlay::~Overlay() {
    if (hwnd_) DestroyWindow(hwnd_);
}

void Overlay::apply(const Config& config, const Monitor& monitor) {
    if (!hwnd_) return;
    auto blend = blendFor(config);
    const Geometry shape = makeGeometry(config, monitor.bounds, monitor.dpi);
    RECT area{};
    if (!config.visible || blend.SourceConstantAlpha == 0 || !renderArea(shape, monitor.bounds, area)) {
        hideOverlay(hwnd_);
        return;
    }

    Surface surface(area);
    const HDC source = surface.render(shape, area) ? surface.sourceDc() : nullptr;
    POINT origin{};
    POINT position{area.left, area.top};
    SIZE size{surface.width(), surface.height()};
    if (!source || !UpdateLayeredWindow(hwnd_, nullptr, &position, &size, source, &origin,
                                        0, &blend, ULW_ALPHA)) {
        hideOverlay(hwnd_);
        return;
    }
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, kKeepWindowBounds | SWP_SHOWWINDOW);
}

void Overlay::reassertTopmost() const {
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, kKeepWindowBounds);
    }
}

void drawPreview(HDC dc, const RECT& bounds, const Config& config, UINT dpi) {
    if (!dc || bounds.right <= bounds.left || bounds.bottom <= bounds.top) return;
    if (const HBRUSH background = CreateSolidBrush(RGB(0x1e, 0x1e, 0x2e))) {
        FillRect(dc, &bounds, background);
        DeleteObject(background);
    }

    const auto blend = blendFor(config);
    const Geometry shape = makeGeometry(config, bounds, dpi);
    RECT area{};
    // Предпросмотр доступен и при выключенном оверлее.
    if (blend.SourceConstantAlpha == 0 || !renderArea(shape, bounds, area)) return;
    Surface surface(area);
    if (const HDC source = surface.render(shape, area) ? surface.sourceDc() : nullptr) {
        GdiAlphaBlend(dc, area.left, area.top, surface.width(), surface.height(),
                      source, 0, 0, surface.width(), surface.height(), blend);
    }
}

HICON createCrosshairIcon(int size) {
    if (size <= 0) return nullptr;
    const RECT area{0, 0, size, size};
    const double scale = size / 64.0;
    Geometry shape;
    shape.x = shape.y = size / 2.0;
    shape.color = RGB(0, 255, 0);
    shape.thickness = 6 * scale;
    // Компенсируем квадратные концы исходного пера Qt.
    shape.gap = 3 * scale;
    shape.length = 26 * scale;
    Surface surface(area);
    if (!surface.render(shape, area)) return nullptr;

    const auto width = static_cast<std::size_t>(size);
    const std::size_t stride = ((width + 15) / 16) * 2;
    std::vector<BYTE> mask(stride * width);
    for (std::size_t y = 0; y < width; ++y) {
        for (std::size_t x = 0; x < width; ++x) {
            if (surface.bits()[4 * (y * width + x) + 3] == 0) {
                mask[y * stride + x / 8] |= static_cast<BYTE>(0x80 >> (x % 8));
            }
        }
    }
    const HBITMAP maskBitmap = CreateBitmap(size, size, 1, 1, mask.data());
    if (!maskBitmap) return nullptr;
    ICONINFO info{};
    info.fIcon = TRUE;
    info.hbmMask = maskBitmap;
    info.hbmColor = surface.bitmap();
    const HICON icon = CreateIconIndirect(&info);
    DeleteObject(maskBitmap);
    return icon;
}
