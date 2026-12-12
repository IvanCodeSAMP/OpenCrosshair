// SPDX-License-Identifier: MIT
#pragma once

#include <windows.h>

#include <filesystem>
#include <string_view>

int runApp(HINSTANCE instance, const std::filesystem::path& base,
           std::wstring_view profile, bool openSettings);
void reportCurrentError(HWND owner, std::wstring_view action);
