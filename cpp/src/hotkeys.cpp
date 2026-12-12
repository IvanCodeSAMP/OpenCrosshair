// SPDX-License-Identifier: MIT
#include "hotkeys.h"

#include <algorithm>
#include <cwctype>

namespace {

constexpr unsigned kCtrl = 1;
constexpr unsigned kAlt = 2;
constexpr unsigned kShift = 4;
constexpr unsigned kWin = 8;

struct NamedKey {
    int code;
    std::wstring_view name;
    std::wstring_view label;
};

constexpr NamedKey kNamedKeys[]{
    {VK_BACK, L"backspace", L"Backspace"}, {VK_TAB, L"tab", L"Tab"},
    {VK_RETURN, L"enter", L"Enter"}, {VK_PAUSE, L"pause", L"Pause"},
    {VK_CAPITAL, L"caps_lock", L"Caps Lock"}, {VK_ESCAPE, L"esc", L"Esc"},
    {VK_SPACE, L"space", L"Пробел"}, {VK_PRIOR, L"page_up", L"Page Up"},
    {VK_NEXT, L"page_down", L"Page Down"}, {VK_END, L"end", L"End"},
    {VK_HOME, L"home", L"Home"}, {VK_LEFT, L"left", L"←"},
    {VK_UP, L"up", L"↑"}, {VK_RIGHT, L"right", L"→"}, {VK_DOWN, L"down", L"↓"},
    {VK_SNAPSHOT, L"print_screen", L"Print Screen"}, {VK_INSERT, L"insert", L"Insert"},
    {VK_DELETE, L"delete", L"Delete"}, {VK_APPS, L"menu", L"Menu"},
    {VK_NUMLOCK, L"num_lock", L"Num Lock"}, {VK_SCROLL, L"scroll_lock", L"Scroll Lock"},
    {VK_OEM_MINUS, L"-", L"-"}, {VK_OEM_PLUS, L"equals", L"="},
    {VK_OEM_COMMA, L",", L","}, {VK_OEM_PERIOD, L".", L"."},
    {VK_OEM_1, L";", L";"}, {VK_OEM_2, L"/", L"/"}, {VK_OEM_3, L"`", L"`"},
    {VK_OEM_4, L"[", L"["}, {VK_OEM_5, L"\\", L"\\"},
    {VK_OEM_6, L"]", L"]"}, {VK_OEM_7, L"'", L"'"},
};

constexpr NamedKey kModifiers[]{
    {kCtrl, L"ctrl", L"Ctrl"}, {kAlt, L"alt", L"Alt"},
    {kShift, L"shift", L"Shift"}, {kWin, L"cmd", L"Win"},
};

bool keyDown(int key) {
    return (GetAsyncKeyState(key) & 0x8000) != 0;
}

std::wstring_view trim(std::wstring_view text) {
    while (!text.empty() && std::iswspace(text.front())) text.remove_prefix(1);
    while (!text.empty() && std::iswspace(text.back())) text.remove_suffix(1);
    return text;
}

unsigned modifierBit(std::wstring_view token) {
    if (token == L"ctrl" || token == L"ctrl_l" || token == L"ctrl_r" || token == L"control") return kCtrl;
    if (token == L"alt" || token == L"alt_l" || token == L"alt_r") return kAlt;
    if (token == L"alt_gr") return kAlt | kCtrl;
    if (token == L"shift" || token == L"shift_l" || token == L"shift_r") return kShift;
    if (token == L"cmd" || token == L"cmd_l" || token == L"cmd_r" || token == L"win") return kWin;
    return 0;
}

int keyCode(std::wstring_view text) {
    if (text.size() == 1) {
        const wchar_t c = text.front();
        if (c >= L'a' && c <= L'z') return c - L'a' + 'A';
        if (c >= L'0' && c <= L'9') return c - L'0' + '0';
    }
    if ((text.size() == 2 || text.size() == 3) && text.front() == L'f') {
        int number = 0;
        for (const wchar_t c : text.substr(1)) {
            if (c < L'0' || c > L'9') return 0;
            number = number * 10 + (c - L'0');
        }
        if (number >= 1 && number <= 24) return VK_F1 + number - 1;
    }
    for (const auto& item : kNamedKeys) if (item.name == text) return item.code;
    return 0;
}

std::wstring describe(Hotkey hotkey, bool label) {
    if (!hotkey.key) return L"";
    std::wstring key;
    if ((hotkey.key >= 'A' && hotkey.key <= 'Z') || (hotkey.key >= '0' && hotkey.key <= '9')) {
        const wchar_t c = static_cast<wchar_t>(hotkey.key);
        key.assign(1, label ? c : static_cast<wchar_t>(std::towlower(c)));
    } else if (hotkey.key >= VK_F1 && hotkey.key <= VK_F24) {
        key = (label ? L"F" : L"f") + std::to_wstring(hotkey.key - VK_F1 + 1);
    } else {
        for (const auto& item : kNamedKeys) {
            if (item.code == hotkey.key) {
                key = label ? item.label : item.name;
                break;
            }
        }
    }
    if (key.empty()) return L"";
    std::wstring result;
    for (const auto& mod : kModifiers) {
        if (!(hotkey.modifiers & static_cast<unsigned>(mod.code))) continue;
        if (label) result.append(mod.label).append(L" + ");
        else result.append(L"<").append(mod.name).append(L">+");
    }
    if (label || key.size() == 1) return result + key;
    return result + L"<" + key + L">";
}

}  // namespace

Hotkey parseHotkey(std::wstring_view text) {
    Hotkey hotkey;
    while (!text.empty()) {
        const auto separator = text.find(L'+');
        auto token = trim(text.substr(0, separator));
        if (token.size() > 2 && token.front() == L'<' && token.back() == L'>') {
            token = token.substr(1, token.size() - 2);
        }
        std::wstring lower(token);
        std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(std::towlower(c));
        });
        if (const unsigned modifier = modifierBit(lower)) {
            hotkey.modifiers |= modifier;
        } else if (!hotkey.key) {
            hotkey.key = keyCode(lower);
            if (!hotkey.key) return {};
        } else {
            return {};
        }
        if (separator == std::wstring_view::npos) break;
        text.remove_prefix(separator + 1);
        if (text.empty()) return {};
    }
    return hotkey.key ? hotkey : Hotkey{};
}

std::wstring formatHotkey(Hotkey hotkey) {
    return describe(hotkey, false);
}

std::wstring hotkeyLabel(std::wstring_view text) {
    if (text.empty()) return L"—";
    const auto hotkey = parseHotkey(text);
    return hotkey.key ? describe(hotkey, true) : std::wstring(text) + L" (не поддерживается)";
}

unsigned pressedModifiers() {
    unsigned modifiers = 0;
    if (keyDown(VK_CONTROL)) modifiers |= kCtrl;
    if (keyDown(VK_MENU)) modifiers |= kAlt;
    if (keyDown(VK_SHIFT)) modifiers |= kShift;
    if (keyDown(VK_LWIN) || keyDown(VK_RWIN)) modifiers |= kWin;
    return modifiers;
}

bool isModifierKey(int key) {
    return key == VK_CONTROL || key == VK_MENU || key == VK_SHIFT ||
        key == VK_LWIN || key == VK_RWIN || (key >= VK_LSHIFT && key <= VK_RMENU);
}

void Hotkeys::bind(const Config& config) {
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        bindings_[i] = parseHotkey(config.hotkeys[i]);
        wasDown_[i] = bindings_[i].key && keyDown(bindings_[i].key);
    }
}

std::optional<Action> Hotkeys::poll() {
    // RegisterHotKey резервирует F12. Проверяем только настроенные клавиши,
    // не устанавливая хук и не подавляя ввод в других приложениях.
    const unsigned modifiers = pressedModifiers();
    std::optional<Action> action;
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        const auto binding = bindings_[i];
        const bool down = binding.key && keyDown(binding.key);
        if (!action && down && !wasDown_[i] && binding.modifiers == modifiers) {
            action = static_cast<Action>(i);
        }
        wasDown_[i] = down;
    }
    return action;
}
