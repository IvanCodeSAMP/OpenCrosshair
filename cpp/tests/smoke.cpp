// SPDX-License-Identifier: MIT
#include "crosshair.h"
#include "hotkeys.h"
#include "profiles.h"

#include <objidl.h>
#include <gdiplus.h>
#include <winrt/base.h>

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct TempDirectory {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        (L"OpenCrosshairTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    TempDirectory() { require(std::filesystem::create_directory(path), "temp directory"); }
    ~TempDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

void testProfiles() {
    const TempDirectory temp;
    const ProfileStore store(temp.path);
    require(store.activeName() == L"default", "default active profile");

    Config written;
    written.style = Style::CircleDot;
    written.color = RGB(32, 44, 60);
    written.dotSize = 7.5;
    written.offsetX = -12.5;
    written.monitor = 0;
    written.visible = false;
    written.hotkeys[0] = L"<ctrl>+k";
    const std::wstring name = L"Тест точки";
    store.save(name, written, false);
    store.setActiveName(name);
    require(store.activeName() == name, "UTF-8 active profile");
    require(store.exists(name) && store.list() == std::vector<std::wstring>{name}, "UTF-8 filename");
    const auto read = store.read(name);
    require(read.style == written.style && read.color == written.color && !read.visible &&
        read.dotSize == written.dotSize && read.offsetX == written.offsetX && read.monitor == 0 &&
        read.hotkeys == written.hotkeys, "profile round trip");
    require(colorText(read.color) == L"#202c3c", "color serialization");

    bool rejected = false;
    try { store.save(name, Config{}, false); } catch (...) { rejected = true; }
    require(rejected && store.read(name).style == written.style, "no replacement when forbidden");
    rejected = false;
    try { store.save(L"../escape", Config{}); } catch (...) { rejected = true; }
    require(rejected, "reject path traversal");
    rejected = false;
    try { store.save(L"NUL", Config{}); } catch (...) { rejected = true; }
    require(rejected, "reject Windows device names");

    {
        std::ofstream legacy(temp.path / "profiles" / "legacy.json", std::ios::binary);
        legacy << R"({"style":"dot","monitor":"primary","opacity":0,"hotkeys":{"next_color":"<f8>"}})";
    }
    const auto legacy = store.read(L"legacy");
    require(legacy.style == Style::Dot && legacy.monitor == -1 && legacy.opacity == 0 &&
        legacy.gap == 5 && legacy.hotkeys[0] == L"<f9>" && legacy.hotkeys[3] == L"<f8>",
        "Python profile format and defaults");
    {
        std::ofstream malformed(temp.path / "profiles" / "malformed.json", std::ios::binary);
        malformed << "{bad";
    }
    require(store.read(L"malformed").style == Style::CrossDot, "invalid JSON fallback");
    store.remove(name);
    require(!store.exists(name), "remove only the selected profile");
}

void testHotkeys() {
    const auto f12 = parseHotkey(L"<f12>");
    const auto ctrlF12 = parseHotkey(L"<Ctrl>+<F12>");
    require(f12.key == VK_F12 && ctrlF12.key == VK_F12 && !(f12 == ctrlF12), "F12 and Ctrl+F12");
    require(formatHotkey(ctrlF12) == L"<ctrl>+<f12>", "function key round trip");
    const auto letter = parseHotkey(L" <ctrl> + <a> ");
    require(letter.key == 'A' && formatHotkey(letter) == L"<ctrl>+a", "legacy letter binding");
    require(!parseHotkey(L"<ctrl>+<f12>+garbage").key && !parseHotkey(L"<f25>").key, "invalid bindings");
}

struct Surface {
    static constexpr int kSize = 160;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;

    Surface() {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = kSize;
        info.bmiHeader.biHeight = -kSize;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bitmap) previous = SelectObject(dc, bitmap);
    }
    ~Surface() {
        if (previous) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
};

void testRendering() {
    Surface surface;
    require(surface.dc && surface.bitmap && surface.previous, "test drawing surface");
    const RECT area{0, 0, Surface::kSize, Surface::kSize};
    constexpr auto bg = RGB(30, 30, 46);
    Config config;
    config.style = Style::Dot;
    config.visible = false;
    config.opacity = 1;
    config.offsetX = 20;
    config.offsetY = -16;
    config.dotSize = 14;
    config.outlineWidth = 3;
    drawPreview(surface.dc, area, config, 96);
    require(GetPixel(surface.dc, 100, 64) == config.color && GetPixel(surface.dc, 80, 80) == bg,
            "dot center and offset");
    require(GetPixel(surface.dc, 108, 64) == config.outlineColor, "dot outline");
    drawPreview(surface.dc, area, config, 144);
    require(GetPixel(surface.dc, 110, 56) == config.color, "DPI-scaled offset");
    config.opacity = 0;
    drawPreview(surface.dc, area, config, 96);
    require(GetPixel(surface.dc, 100, 64) == bg, "zero opacity");

    config = Config{};
    config.style = Style::Cross;
    config.opacity = 1;
    drawPreview(surface.dc, area, config, 96);
    require(GetPixel(surface.dc, 70, 80) == config.color && GetPixel(surface.dc, 80, 80) == bg,
            "cross arms and central gap");
    config.style = Style::None;
    drawPreview(surface.dc, area, config, 96);
    require(GetPixel(surface.dc, 70, 80) == bg, "none clears the preview");
}

}  // namespace

int main() {
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        struct ApartmentGuard { ~ApartmentGuard() { winrt::uninit_apartment(); } } apartment;
        const Gdiplus::GdiplusStartupInput input;
        struct GdiGuard {
            ULONG_PTR token = 0;
            ~GdiGuard() { if (token) Gdiplus::GdiplusShutdown(token); }
        } gdip;
        require(Gdiplus::GdiplusStartup(&gdip.token, &input, nullptr) == Gdiplus::Ok, "GDI+ startup");
        testProfiles();
        testHotkeys();
        testRendering();
        std::cout << "OK: profiles, hotkeys, rendering\n";
        return 0;
    } catch (const winrt::hresult_error& error) {
        std::cerr << winrt::to_string(error.message()) << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return 1;
}
