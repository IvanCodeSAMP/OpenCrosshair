// SPDX-License-Identifier: MIT
#pragma once

#include "settings.h"

#include <string>
#include <vector>

struct Monitor {
    RECT bounds;
    std::wstring name;
    UINT dpi;
    bool isPrimary;
};

std::vector<Monitor> enumerateMonitors();

class Overlay {
public:
    explicit Overlay(HINSTANCE instance);
    ~Overlay();

    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    void apply(const Config& config, const Monitor& monitor);
    void reassertTopmost() const;

private:
    HWND hwnd_ = nullptr;
};

void drawPreview(HDC dc, const RECT& bounds, const Config& config, UINT dpi);

// При успехе вызывающая сторона освобождает иконку через DestroyIcon.
HICON createCrosshairIcon(int size);
