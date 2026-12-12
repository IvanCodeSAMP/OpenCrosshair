// SPDX-License-Identifier: MIT
#pragma once

#include "settings.h"

#include <optional>
#include <string_view>

struct Hotkey {
    int key = 0;
    unsigned modifiers = 0;

    bool operator==(const Hotkey& other) const {
        return key == other.key && modifiers == other.modifiers;
    }
};

Hotkey parseHotkey(std::wstring_view text);
std::wstring formatHotkey(Hotkey hotkey);
std::wstring hotkeyLabel(std::wstring_view text);
unsigned pressedModifiers();
bool isModifierKey(int key);

class Hotkeys {
public:
    void bind(const Config& config);
    std::optional<Action> poll();

private:
    std::array<Hotkey, kActionKeys.size()> bindings_{};
    std::array<bool, kActionKeys.size()> wasDown_{};
};
