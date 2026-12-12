// SPDX-License-Identifier: MIT
#pragma once

#include <windows.h>

#include <array>
#include <string>

inline constexpr wchar_t kAppName[] = L"OpenCrosshair";
inline constexpr int kOffsetMin = -200;
inline constexpr int kOffsetMax = 200;

enum class Style { Cross, CrossDot, Dot, Circle, CircleDot, None };
inline constexpr std::array<const wchar_t*, 6> kStyles{
    L"cross", L"cross_dot", L"dot", L"circle", L"circle_dot", L"none",
};
inline constexpr std::array<COLORREF, 7> kColors{
    RGB(0, 255, 0), RGB(255, 0, 0), RGB(0, 255, 255), RGB(255, 0, 255),
    RGB(255, 255, 0), RGB(255, 255, 255), RGB(0, 0, 0),
};

enum class Action { Toggle, OpenSettings, NextStyle, NextColor, Exit };
inline constexpr std::array<const wchar_t*, 5> kActionKeys{
    L"toggle", L"open_settings", L"next_style", L"next_color", L"exit",
};
inline constexpr std::array<const wchar_t*, 5> kActionTitles{
    L"Показать / скрыть прицел", L"Открыть настройки", L"Следующий стиль",
    L"Следующий цвет", L"Выход из программы",
};

struct Config {
    bool visible = true;
    Style style = Style::CrossDot;
    COLORREF color = RGB(0, 255, 0);
    COLORREF outlineColor = RGB(0, 0, 0);
    double opacity = 0.95;
    int size = 10;
    int thickness = 2;
    int gap = 5;
    double dotSize = 3;
    int outlineWidth = 1;
    int circleRadius = 10;
    int circleThickness = 2;
    double offsetX = 0;
    double offsetY = 0;
    int monitor = -1;
    std::array<std::wstring, kActionKeys.size()> hotkeys{
        L"<f9>", L"<f10>", L"<f11>", L"<f12>", L"<ctrl>+<f12>",
    };
};
