// SPDX-License-Identifier: MIT
#pragma once

#include "settings.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

class ProfileStore {
public:
    explicit ProfileStore(std::filesystem::path base);
    static std::wstring validateName(std::wstring_view name);
    std::wstring activeName() const;
    void setActiveName(std::wstring_view name) const;
    std::vector<std::wstring> list() const;
    bool exists(std::wstring_view name) const;
    Config read(std::wstring_view name) const;
    void save(std::wstring_view name, const Config& config, bool replace = true) const;
    void remove(std::wstring_view name) const;

private:
    std::filesystem::path profilePath(std::wstring_view name) const;
    std::filesystem::path base_;
};

std::wstring colorText(COLORREF color);
