// SPDX-License-Identifier: MIT
#include "app.h"
#include "crosshair.h"
#include "hotkeys.h"
#include "profiles.h"
#include "resources.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <stdexcept>
#include <system_error>
#include <variant>

namespace {

constexpr wchar_t kSettingsClass[] = L"OpenCrosshairSettings";
constexpr wchar_t kPreviewClass[] = L"OpenCrosshairPreview";
constexpr DWORD kWindowStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT_PTR kHotkeyTimer = 1;
constexpr UINT_PTR kTopmostTimer = 2;
constexpr int kAlways = -1;
constexpr int kCrosshairPage = 0;
constexpr int kHotkeysPage = 1;
constexpr int kProfilesPage = 2;
constexpr std::array<const wchar_t*, 3> kPageTitles{L"Прицел", L"Хоткеи", L"Профили"};

enum ControlId {
    IdFirstPage = 997, IdVisible = 1001, IdStyle, IdColor, IdOutlineColor, IdOpacity,
    IdMonitor, IdResetOffsets, IdProfiles, IdRefresh, IdLoad, IdSaveSelected,
    IdSaveAs, IdDelete, IdSave, IdClose,
    IdNumber = 1100, IdSpin = 1200, IdCapture = 1300,
    IdTraySettings = 1400, IdTrayToggle, IdTrayExit,
};

struct NumberField {
    const wchar_t* label;
    int min;
    int max;
    std::variant<int Config::*, double Config::*> member;
};

const std::array<NumberField, 9> kNumbers{{
    {L"Длина лучей:", 0, 500, &Config::size},
    {L"Толщина лучей:", 1, 100, &Config::thickness},
    {L"Отступ от центра:", 0, 500, &Config::gap},
    {L"Размер точки:", 0, 100, &Config::dotSize},
    {L"Толщина обводки:", 0, 50, &Config::outlineWidth},
    {L"Радиус круга:", 0, 500, &Config::circleRadius},
    {L"Толщина круга:", 1, 100, &Config::circleThickness},
    {L"Смещение X (px):", kOffsetMin, kOffsetMax, &Config::offsetX},
    {L"Смещение Y (px):", kOffsetMin, kOffsetMax, &Config::offsetY},
}};

struct Control {
    HWND window;
    int page;
    int x;
    int y;
    int width;
    int height;
    bool stretch;
};

struct ModalScope {
    explicit ModalScope(unsigned& depth) : depth(depth) { ++depth; }
    ~ModalScope() { --depth; }
    unsigned& depth;
};

[[noreturn]] void failWin32(const char* operation) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
}

std::wstring windowText(HWND window) {
    const int size = GetWindowTextLengthW(window);
    std::wstring text(static_cast<std::size_t>(size) + 1, L'\0');
    text.resize(static_cast<std::size_t>(GetWindowTextW(window, text.data(), size + 1)));
    return text;
}

void addComboItem(HWND combo, const wchar_t* text) {
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
}

INT_PTR CALLBACK profileNameDialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(dialog, DWLP_USER, lParam);
        SendDlgItemMessageW(dialog, IDC_PROFILE_NAME, EM_SETLIMITTEXT, 240, 0);
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(wParam) == IDOK) {
        try {
            auto* name = reinterpret_cast<std::wstring*>(GetWindowLongPtrW(dialog, DWLP_USER));
            *name = windowText(GetDlgItem(dialog, IDC_PROFILE_NAME));
            EndDialog(dialog, IDOK);
        } catch (...) {
            reportCurrentError(dialog, L"Не удалось получить имя профиля.");
        }
        return TRUE;
    }
    if (LOWORD(wParam) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

class App {
public:
    App(HINSTANCE instance, const std::filesystem::path& base)
        : instance_(instance), profiles_(base), overlay_(instance) {}

    ~App() {
        if (settings_) {
            setTrayIcon(false);
            DestroyWindow(settings_);
        }
        if (font_) DeleteObject(font_);
        if (icon_) DestroyIcon(icon_);
        if (smallIcon_) DestroyIcon(smallIcon_);
    }

    int run(std::wstring_view profile, bool openSettings) {
        active_ = profile.empty() ? profiles_.activeName() : ProfileStore::validateName(profile);
        if (!profiles_.exists(active_)) profiles_.save(active_, config_, false);
        config_ = profiles_.read(active_);
        profiles_.setActiveName(active_);
        monitors_ = enumerateMonitors();
        hotkeys_.bind(config_);

        createSettings();
        applyConfig();
        setTrayIcon(true);
        if (!SetTimer(settings_, kHotkeyTimer, 12, nullptr) ||
            !SetTimer(settings_, kTopmostTimer, 1000, nullptr)) failWin32("SetTimer");
        if (openSettings) showSettings();

        MSG message{};
        for (;;) {
            const BOOL result = GetMessageW(&message, nullptr, 0, 0);
            if (result == -1) failWin32("GetMessageW");
            if (!result) return static_cast<int>(message.wParam);
            if (captureKey(message)) continue;
            if (IsWindowVisible(settings_) && IsDialogMessageW(settings_, &message)) continue;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

private:
    static LRESULT CALLBACK settingsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            auto* app = static_cast<App*>(create->lpCreateParams);
            app->settings_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        }
        auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!app) return DefWindowProcW(window, message, wParam, lParam);
        try {
            return app->onMessage(message, wParam, lParam);
        } catch (...) {
            const ModalScope modal(app->modalDepth_);
            reportCurrentError(window, L"Не удалось выполнить действие.");
            return 0;
        }
    }

    static LRESULT CALLBACK previewProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        } else if (message == WM_ERASEBKGND) {
            return 1;
        } else if (message == WM_PAINT) {
            auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
            PAINTSTRUCT paint{};
            const HDC dc = BeginPaint(window, &paint);
            RECT area{};
            GetClientRect(window, &area);
            if (dc && app) drawPreview(dc, area, app->config_, app->dpi_);
            EndPaint(window, &paint);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    void createSettings() {
        const auto cursor = LoadCursorW(nullptr, IDC_ARROW);
        icon_ = createCrosshairIcon(GetSystemMetrics(SM_CXICON));
        smallIcon_ = createCrosshairIcon(GetSystemMetrics(SM_CXSMICON));
        WNDCLASSEXW type{};
        type.cbSize = sizeof(type);
        type.hInstance = instance_;
        type.hCursor = cursor;
        type.hIcon = icon_ ? icon_ : LoadIconW(nullptr, IDI_APPLICATION);
        type.hIconSm = smallIcon_;
        type.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        type.lpszClassName = kSettingsClass;
        type.lpfnWndProc = settingsProc;
        if (!RegisterClassExW(&type)) failWin32("RegisterClassExW");
        type.style = CS_HREDRAW | CS_VREDRAW;
        type.hIcon = nullptr;
        type.hIconSm = nullptr;
        type.hbrBackground = nullptr;
        type.lpszClassName = kPreviewClass;
        type.lpfnWndProc = previewProc;
        if (!RegisterClassExW(&type)) failWin32("RegisterClassExW");

        dpi_ = GetDpiForSystem();
        const RECT size = windowSize(720, 532);
        if (!CreateWindowExW(0, kSettingsClass, L"OpenCrosshair — настройки", kWindowStyle,
                             CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left, size.bottom - size.top,
                             nullptr, nullptr, instance_, this)) {
            settings_ = nullptr;
            failWin32("CreateWindowExW");
        }
        dpi_ = GetDpiForWindow(settings_);
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        buildControls();
        updateFont();
        refreshControls();
        refreshProfiles();
        layout();
        showPage(kCrosshairPage);
    }

    int scaled(int value) const { return MulDiv(value, static_cast<int>(dpi_), 96); }

    RECT windowSize(int width, int height) const {
        RECT size{0, 0, scaled(width), scaled(height)};
        AdjustWindowRectExForDpi(&size, kWindowStyle, FALSE, 0, dpi_);
        return size;
    }

    HWND createControl(const wchar_t* type, const wchar_t* text, DWORD style,
                       int id, DWORD exStyle = 0) {
        const auto child = CreateWindowExW(exStyle, type, text, WS_CHILD | WS_CLIPSIBLINGS | style, 0, 0, 0, 0,
            settings_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, this);
        if (!child) failWin32("CreateWindowExW");
        return child;
    }

    HWND control(int page, const wchar_t* type, const wchar_t* text, DWORD style,
                 int id, int x, int y, int width, int height, DWORD exStyle = 0, bool stretch = false) {
        const auto child = createControl(type, text, style | (page == kAlways ? WS_VISIBLE : 0), id, exStyle);
        controls_.push_back({child, page, x, y, width, height, stretch});
        return child;
    }

    HWND label(int page, const wchar_t* text, int x, int y, int width = 150, int height = 22) {
        return control(page, L"STATIC", text, SS_NOPREFIX, 0, x, y, width, height);
    }

    HWND button(int page, const wchar_t* text, int id, int x, int y, int width) {
        return control(page, L"BUTTON", text, WS_TABSTOP | BS_PUSHBUTTON, id, x, y, width, 25);
    }

    HWND combo(int page, int id, int x, int y, int width) {
        return control(page, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
                       id, x, y, width, 240);
    }

    void buildControls() {
        for (std::size_t i = 0; i < kPageTitles.size(); ++i) {
            const DWORD style = WS_VISIBLE | WS_TABSTOP | BS_PUSHLIKE | BS_AUTORADIOBUTTON | (i == 0 ? WS_GROUP : 0);
            pageButtons_[i] = createControl(L"BUTTON", kPageTitles[i], style, IdFirstPage + static_cast<int>(i));
        }

        visible_ = control(kCrosshairPage, L"BUTTON", L"Показывать прицел", WS_GROUP | WS_TABSTOP | BS_AUTOCHECKBOX,
                           IdVisible, 12, 8, 300, 23);
        label(kCrosshairPage, L"Стиль:", 12, 37);
        style_ = combo(kCrosshairPage, IdStyle, 168, 33, 151);
        for (const auto* name : kStyles) addComboItem(style_, name);
        label(kCrosshairPage, L"Цвет:", 12, 63);
        color_ = button(kCrosshairPage, L"", IdColor, 168, 59, 151);
        label(kCrosshairPage, L"Обводка:", 12, 89);
        outlineColor_ = button(kCrosshairPage, L"", IdOutlineColor, 168, 85, 151);
        label(kCrosshairPage, L"Непрозрачность:", 12, 115);
        opacity_ = control(kCrosshairPage, TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_NOTICKS,
                           IdOpacity, 163, 109, 112, 26);
        SendMessageW(opacity_, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        opacityLabel_ = label(kCrosshairPage, L"", 278, 115, 44);

        for (std::size_t i = 0; i < kNumbers.size(); ++i) {
            const auto& field = kNumbers[i];
            const int index = static_cast<int>(i);
            const int y = 137 + 26 * index;
            label(kCrosshairPage, field.label, 12, y + 3);
            numbers_[i] = control(kCrosshairPage, L"EDIT", L"", WS_TABSTOP | ES_RIGHT | ES_AUTOHSCROLL,
                                  IdNumber + index, 168, y, 129, 22, WS_EX_CLIENTEDGE);
            SendMessageW(numbers_[i], EM_SETLIMITTEXT, 5, 0);
            spins_[i] = control(kCrosshairPage, UPDOWN_CLASSW, L"",
                UDS_SETBUDDYINT | UDS_ARROWKEYS | UDS_NOTHOUSANDS, IdSpin + index, 297, y, 22, 22);
            SendMessageW(spins_[i], UDM_SETBUDDY, reinterpret_cast<WPARAM>(numbers_[i]), 0);
            SendMessageW(spins_[i], UDM_SETRANGE32, static_cast<WPARAM>(field.min), field.max);
        }

        label(kCrosshairPage, L"Монитор:", 12, 376);
        monitor_ = combo(kCrosshairPage, IdMonitor, 168, 372, 151);
        button(kCrosshairPage, L"Сбросить смещение", IdResetOffsets, 168, 398, 151);
        label(kCrosshairPage, L"Предпросмотр", 341, 14);
        preview_ = control(kCrosshairPage, kPreviewClass, L"", 0, 0, 341, 37, 0, 0, 0, true);

        for (std::size_t i = 0; i < kActionTitles.size(); ++i) {
            const int index = static_cast<int>(i);
            const int y = 18 + index * 36;
            label(kHotkeysPage, kActionTitles[i], 16, y + 4, 240);
            captureButtons_[i] = button(kHotkeysPage, L"", IdCapture + index, 257, y, 233);
        }
        label(kHotkeysPage,
              L"Нажмите кнопку и введите сочетание клавиш. Esc — отмена.\n"
              L"Изменения применяются сразу. Чтобы оставить их после выхода, сохраните профиль.",
              16, 210, 600, 50);

        label(kProfilesPage, L"Профиль:", 16, 23, 78);
        profileCombo_ = combo(kProfilesPage, IdProfiles, 98, 19, 329);
        button(kProfilesPage, L"Обновить", IdRefresh, 436, 18, 105);
        button(kProfilesPage, L"Загрузить", IdLoad, 16, 58, 96);
        button(kProfilesPage, L"Сохранить в выбранный", IdSaveSelected, 119, 58, 171);
        button(kProfilesPage, L"Сохранить как / новый", IdSaveAs, 297, 58, 160);
        button(kProfilesPage, L"Удалить", IdDelete, 464, 58, 77);
        activeLabel_ = label(kProfilesPage, L"", 16, 101, 600);

        button(kAlways, L"Сохранить профиль", IdSave, -264, -39, 153);
        button(kAlways, L"Закрыть", IdClose, -103, -39, 91);
    }

    void updateFont() {
        const auto font = CreateFontW(-MulDiv(9, static_cast<int>(dpi_), 72), 0, 0, 0, FW_NORMAL,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        const HFONT previous = font_;
        font_ = font;
        const auto handle = reinterpret_cast<WPARAM>(font_ ? font_ : GetStockObject(DEFAULT_GUI_FONT));
        for (const auto button : pageButtons_) SendMessageW(button, WM_SETFONT, handle, TRUE);
        for (const auto& child : controls_) SendMessageW(child.window, WM_SETFONT, handle, TRUE);
        if (previous) DeleteObject(previous);
        SendMessageW(monitor_, CB_SETDROPPEDWIDTH, scaled(311), 0);
    }

    void layout() {
        if (!pageButtons_.back()) return;
        RECT client{};
        GetClientRect(settings_, &client);
        const int margin = scaled(10);
        const int frameTop = scaled(35);
        const RECT frame{margin, frameTop, std::max<LONG>(margin, client.right - margin),
                         std::max<LONG>(frameTop, client.bottom - scaled(48))};
        if (!EqualRect(&pageFrame_, &frame)) {
            InvalidateRect(settings_, &pageFrame_, TRUE);
            pageFrame_ = frame;
            InvalidateRect(settings_, &pageFrame_, TRUE);
        }
        for (std::size_t i = 0; i < pageButtons_.size(); ++i) {
            SetWindowPos(pageButtons_[i], nullptr, margin + scaled(90 * static_cast<int>(i)), scaled(7),
                         scaled(86), scaled(25), SWP_NOACTIVATE | SWP_NOZORDER);
        }
        const RECT page{frame.left + scaled(3), frame.top + scaled(2), frame.right - scaled(3), frame.bottom};

        for (const auto& child : controls_) {
            const int x = scaled(child.x) + (child.page == kAlways ? client.right : page.left);
            const int y = scaled(child.y) + (child.page == kAlways ? client.bottom : page.top);
            const int width = child.stretch ? std::max(0, static_cast<int>(page.right) - x - margin) : scaled(child.width);
            const int height = child.stretch ? std::max(0, static_cast<int>(page.bottom) - y - margin) : scaled(child.height);
            SetWindowPos(child.window, nullptr, x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
        }
    }

    void showPage(int page) {
        cancelCapture();
        for (std::size_t i = 0; i < pageButtons_.size(); ++i) {
            SendMessageW(pageButtons_[i], BM_SETCHECK, static_cast<int>(i) == page ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        for (const auto& child : controls_) {
            if (child.page != kAlways && child.page != page) ShowWindow(child.window, SW_HIDE);
        }
        for (const auto& child : controls_) {
            if (child.page == page) ShowWindow(child.window, SW_SHOWNA);
        }
        RedrawWindow(settings_, &pageFrame_, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void showSettings() const {
        ShowWindow(settings_, IsIconic(settings_) ? SW_RESTORE : SW_SHOW);
        if (!SetForegroundWindow(settings_)) {
            SetWindowPos(settings_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }

    int monitorIndex() const {
        return config_.monitor >= 0 && static_cast<std::size_t>(config_.monitor) < monitors_.size()
            ? config_.monitor : -1;
    }

    void fillMonitors() const {
        SendMessageW(monitor_, CB_RESETCONTENT, 0, 0);
        addComboItem(monitor_, L"Основной монитор");
        for (std::size_t i = 0; i < monitors_.size(); ++i) {
            const auto& screen = monitors_[i];
            const auto text = L"Монитор " + std::to_wstring(i) + L" (" + screen.name + L") " +
                std::to_wstring(screen.bounds.right - screen.bounds.left) + L"×" +
                std::to_wstring(screen.bounds.bottom - screen.bounds.top);
            addComboItem(monitor_, text.c_str());
        }
        SendMessageW(monitor_, CB_SETCURSEL, static_cast<WPARAM>(monitorIndex() + 1), 0);
    }

    void updateVisibility() const {
        SendMessageW(visible_, BM_SETCHECK, config_.visible ? BST_CHECKED : BST_UNCHECKED, 0);
    }

    void updateColors() const {
        SetWindowTextW(color_, colorText(config_.color).c_str());
        SetWindowTextW(outlineColor_, colorText(config_.outlineColor).c_str());
    }

    void updateOpacity(bool slider) const {
        const auto percent = std::lround(config_.opacity * 100);
        SetWindowTextW(opacityLabel_, (std::to_wstring(percent) + L"%").c_str());
        if (slider) SendMessageW(opacity_, TBM_SETPOS, TRUE, percent);
    }

    void updateNumber(std::size_t index) const {
        const int value = std::visit([this](auto member) {
            return static_cast<int>(std::lround(config_.*member));
        }, kNumbers[index].member);
        SendMessageW(spins_[index], UDM_SETPOS32, 0, value);
        SetWindowTextW(numbers_[index], std::to_wstring(value).c_str());
    }

    void refreshControls() {
        loading_ = true;
        updateVisibility();
        SendMessageW(style_, CB_SETCURSEL, static_cast<WPARAM>(config_.style), 0);
        updateColors();
        updateOpacity(true);
        for (std::size_t i = 0; i < numbers_.size(); ++i) updateNumber(i);
        fillMonitors();
        capture_.reset();
        for (std::size_t i = 0; i < captureButtons_.size(); ++i) {
            SetWindowTextW(captureButtons_[i], hotkeyLabel(config_.hotkeys[i]).c_str());
        }
        loading_ = false;
    }

    void applyConfig() {
        const int index = monitorIndex();
        overlay_.apply(config_, monitors_[static_cast<std::size_t>(std::max(0, index))]);
        InvalidateRect(preview_, nullptr, FALSE);
    }

    void toggleVisibility() {
        config_.visible = !config_.visible;
        updateVisibility();
        applyConfig();
    }

    void onNumber(std::size_t i, int notification) {
        if (notification == EN_KILLFOCUS) {
            loading_ = true;
            updateNumber(i);
            loading_ = false;
        } else if (notification == EN_CHANGE) {
            const auto text = windowText(numbers_[i]);
            if (text.empty()) return;
            wchar_t* end = nullptr;
            const long parsed = std::wcstol(text.c_str(), &end, 10);
            const auto& field = kNumbers[i];
            if (*end || parsed < field.min || parsed > field.max) return;
            const bool changed = std::visit([this, parsed](auto member) {
                if (config_.*member == parsed) return false;
                using Value = std::decay_t<decltype(config_.*member)>;
                config_.*member = static_cast<Value>(parsed);
                return true;
            }, field.member);
            if (changed) applyConfig();
        }
    }

    void chooseColor(bool outline) {
        ModalScope modal(modalDepth_);
        auto& color = outline ? config_.outlineColor : config_.color;
        CHOOSECOLORW picker{};
        picker.lStructSize = sizeof(picker);
        picker.hwndOwner = settings_;
        picker.rgbResult = color;
        picker.lpCustColors = customColors_.data();
        picker.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (ChooseColorW(&picker)) {
            color = picker.rgbResult;
            updateColors();
            applyConfig();
        } else if (CommDlgExtendedError()) {
            throw std::runtime_error("ChooseColorW");
        }
    }

    void cancelCapture() {
        if (!capture_) return;
        const auto i = *capture_;
        capture_.reset();
        SetWindowTextW(captureButtons_[i], hotkeyLabel(config_.hotkeys[i]).c_str());
    }

    void beginCapture(std::size_t index) {
        cancelCapture();
        capture_ = index;
        SetWindowTextW(captureButtons_[index], L"Нажмите сочетание…");
    }

    bool captureKey(const MSG& message) {
        if (!capture_ || (message.message != WM_KEYDOWN && message.message != WM_SYSKEYDOWN) ||
            (message.hwnd != settings_ && !IsChild(settings_, message.hwnd))) return false;
        const int key = static_cast<int>(message.wParam);
        if (key == VK_ESCAPE) {
            cancelCapture();
            return true;
        }
        if (isModifierKey(key) || (message.lParam & (1LL << 30))) return true;
        const Hotkey hotkey{key, pressedModifiers()};
        const auto text = formatHotkey(hotkey);
        if (text.empty()) return true;
        const auto index = *capture_;
        for (std::size_t i = 0; i < config_.hotkeys.size(); ++i) {
            if (i == index || !(parseHotkey(config_.hotkeys[i]) == hotkey)) continue;
            cancelCapture();
            const ModalScope modal(modalDepth_);
            MessageBoxW(settings_, L"Это сочетание уже назначено другому действию.", kAppName, MB_OK | MB_ICONWARNING);
            return true;
        }
        config_.hotkeys[index] = text;
        hotkeys_.bind(config_);
        cancelCapture();
        return true;
    }

    void onHotkey(Action action) {
        switch (action) {
        case Action::Toggle:
            toggleVisibility();
            break;
        case Action::OpenSettings:
            showSettings();
            break;
        case Action::NextStyle:
            config_.style = static_cast<Style>((static_cast<std::size_t>(config_.style) + 1) % kStyles.size());
            SendMessageW(style_, CB_SETCURSEL, static_cast<WPARAM>(config_.style), 0);
            applyConfig();
            break;
        case Action::NextColor: {
            const auto current = std::find(kColors.begin(), kColors.end(), config_.color);
            config_.color = current == kColors.end() || current + 1 == kColors.end() ? kColors.front() : *(current + 1);
            updateColors();
            applyConfig();
            break;
        }
        case Action::Exit:
            PostQuitMessage(0);
            break;
        }
    }

    void refreshProfiles() {
        profileNames_ = profiles_.list();
        SendMessageW(profileCombo_, CB_RESETCONTENT, 0, 0);
        LRESULT activeIndex = -1;
        for (const auto& name : profileNames_) {
            const auto index = SendMessageW(profileCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
            if (CompareStringOrdinal(name.c_str(), -1, active_.c_str(), -1, TRUE) == CSTR_EQUAL) activeIndex = index;
        }
        if (!profileNames_.empty()) SendMessageW(profileCombo_, CB_SETCURSEL, std::max<LRESULT>(0, activeIndex), 0);
        SetWindowTextW(activeLabel_, (L"Активный профиль: " + active_).c_str());
    }

    std::wstring selectedProfile() const {
        const auto index = SendMessageW(profileCombo_, CB_GETCURSEL, 0, 0);
        if (index < 0 || static_cast<std::size_t>(index) >= profileNames_.size()) return {};
        return profileNames_[static_cast<std::size_t>(index)];
    }

    bool confirm(const std::wstring& question) {
        const ModalScope modal(modalDepth_);
        return MessageBoxW(settings_, question.c_str(), kAppName,
                           MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
    }

    void loadProfile(const std::wstring& name) {
        auto config = profiles_.read(name);
        profiles_.setActiveName(name);
        active_ = name;
        config_ = std::move(config);
        hotkeys_.bind(config_);
        refreshControls();
        refreshProfiles();
        applyConfig();
    }

    void saveAs() {
        const ModalScope modal(modalDepth_);
        std::wstring name;
        const auto result = DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_PROFILE_NAME), settings_,
            profileNameDialog, reinterpret_cast<LPARAM>(&name));
        if (result == -1) failWin32("DialogBoxParamW");
        if (result != IDOK || name.empty()) return;
        name = ProfileStore::validateName(name);
        const bool exists = profiles_.exists(name);
        if (exists && !confirm(L"Перезаписать профиль «" + name + L"»?")) return;
        profiles_.save(name, config_, exists);
        profiles_.setActiveName(name);
        active_ = name;
        refreshProfiles();
    }

    void profileCommand(int id) {
        const auto name = selectedProfile();
        if (id == IdSave) {
            profiles_.save(active_, config_);
            refreshProfiles();
        } else if (id == IdSaveAs) {
            saveAs();
        } else if (id == IdRefresh) {
            refreshProfiles();
        } else if (!name.empty() && id == IdLoad) {
            loadProfile(name);
        } else if (!name.empty() && id == IdSaveSelected && confirm(L"Перезаписать профиль «" + name + L"»?")) {
            profiles_.save(name, config_);
            refreshProfiles();
        } else if (!name.empty() && id == IdDelete) {
            if (profiles_.list().size() <= 1) {
                const ModalScope modal(modalDepth_);
                MessageBoxW(settings_, L"Нельзя удалить единственный профиль.", kAppName, MB_OK | MB_ICONWARNING);
            } else if (confirm(L"Удалить профиль «" + name + L"»?")) {
                profiles_.remove(name);
                if (CompareStringOrdinal(name.c_str(), -1, active_.c_str(), -1, TRUE) == CSTR_EQUAL) {
                    const auto remaining = profiles_.list();
                    if (!remaining.empty()) loadProfile(remaining.front());
                }
                refreshProfiles();
            }
        }
    }

    void onCommand(int id, int notification) {
        if (loading_) return;
        if (id >= IdNumber && id < IdNumber + static_cast<int>(kNumbers.size())) {
            onNumber(static_cast<std::size_t>(id - IdNumber), notification);
        } else if (notification == BN_CLICKED && id >= IdFirstPage &&
                   id < IdFirstPage + static_cast<int>(pageButtons_.size())) {
            showPage(id - IdFirstPage);
        } else if (notification == BN_CLICKED && id >= IdCapture &&
                   id < IdCapture + static_cast<int>(captureButtons_.size())) {
            beginCapture(static_cast<std::size_t>(id - IdCapture));
        } else if (notification == CBN_SELCHANGE && id == IdStyle) {
            const auto index = SendMessageW(style_, CB_GETCURSEL, 0, 0);
            if (index < 0) return;
            config_.style = static_cast<Style>(index);
            applyConfig();
        } else if (notification == CBN_SELCHANGE && id == IdMonitor) {
            config_.monitor = static_cast<int>(SendMessageW(monitor_, CB_GETCURSEL, 0, 0)) - 1;
            applyConfig();
        } else if (notification == BN_CLICKED) {
            switch (id) {
            case IdVisible:
                config_.visible = SendMessageW(visible_, BM_GETCHECK, 0, 0) == BST_CHECKED;
                applyConfig();
                break;
            case IdColor:
            case IdOutlineColor:
                chooseColor(id == IdOutlineColor);
                break;
            case IdResetOffsets:
                config_.offsetX = config_.offsetY = 0;
                loading_ = true;
                updateNumber(kNumbers.size() - 2);
                updateNumber(kNumbers.size() - 1);
                loading_ = false;
                applyConfig();
                break;
            case IdClose:
                ShowWindow(settings_, SW_HIDE);
                break;
            case IdSave:
            case IdRefresh:
            case IdLoad:
            case IdSaveSelected:
            case IdSaveAs:
            case IdDelete:
                profileCommand(id);
                break;
            }
        }
    }

    void setTrayIcon(bool add) {
        NOTIFYICONDATAW tray{};
        tray.cbSize = sizeof(tray);
        tray.hWnd = settings_;
        tray.uID = 1;
        if (!add) {
            Shell_NotifyIconW(NIM_DELETE, &tray);
            return;
        }
        tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
        tray.uCallbackMessage = kTrayMessage;
        tray.hIcon = smallIcon_ ? smallIcon_ : LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(tray.szTip, kAppName);
        if (Shell_NotifyIconW(NIM_ADD, &tray)) {
            tray.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &tray);
        }
    }

    void trayMenu(POINT point) {
        const auto menu = CreatePopupMenu();
        if (!menu) return;
        if (point.x == -1 && point.y == -1) GetCursorPos(&point);
        AppendMenuW(menu, MF_STRING, IdTraySettings, L"Настройки");
        AppendMenuW(menu, MF_STRING, IdTrayToggle, config_.visible ? L"Скрыть прицел" : L"Показать прицел");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IdTrayExit, L"Выход");
        SetForegroundWindow(settings_);
        UINT command = 0;
        {
            const ModalScope modal(modalDepth_);
            command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, settings_, nullptr);
        }
        DestroyMenu(menu);
        PostMessageW(settings_, WM_NULL, 0, 0);
        if (command == IdTraySettings) onHotkey(Action::OpenSettings);
        else if (command == IdTrayToggle) onHotkey(Action::Toggle);
        else if (command == IdTrayExit) onHotkey(Action::Exit);
    }

    LRESULT onMessage(UINT message, WPARAM wParam, LPARAM lParam) {
        if (taskbarCreated_ && taskbarCreated_ == message) setTrayIcon(true);
        switch (message) {
        case WM_CLOSE:
            ShowWindow(settings_, SW_HIDE);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) cancelCapture();
            break;
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED) layout();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            const auto dc = BeginPaint(settings_, &paint);
            // Рамка рисуется на фоне окна, не перекрывая стирание между вкладками.
            RECT frame = pageFrame_;
            if (dc && !IsRectEmpty(&frame)) DrawEdge(dc, &frame, EDGE_ETCHED, BF_RECT);
            EndPaint(settings_, &paint);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            const auto size = windowSize(672, 512);
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            info->ptMinTrackSize = {size.right - size.left, size.bottom - size.top};
            return 0;
        }
        case WM_DPICHANGED: {
            dpi_ = LOWORD(wParam);
            const auto& size = *reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(settings_, nullptr, size.left, size.top, size.right - size.left, size.bottom - size.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            if (pageButtons_.back()) {
                updateFont();
                layout();
            }
            return 0;
        }
        case WM_DISPLAYCHANGE:
            monitors_ = enumerateMonitors();
            if (monitor_) fillMonitors();
            if (preview_) applyConfig();
            return 0;
        case WM_COMMAND:
            onCommand(LOWORD(wParam), HIWORD(wParam));
            return 0;
        case WM_HSCROLL:
            if (!loading_ && reinterpret_cast<HWND>(lParam) == opacity_) {
                config_.opacity = static_cast<double>(SendMessageW(opacity_, TBM_GETPOS, 0, 0)) / 100;
                updateOpacity(false);
                applyConfig();
            }
            return 0;
        case WM_TIMER:
            if (wParam == kHotkeyTimer) {
                const auto action = hotkeys_.poll();
                if (action && !capture_ && !modalDepth_) onHotkey(*action);
            } else if (wParam == kTopmostTimer) {
                overlay_.reassertTopmost();
            }
            return 0;
        case kTrayMessage:
            if (LOWORD(lParam) == WM_CONTEXTMENU) trayMenu({GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)});
            else if (LOWORD(lParam) == NIN_SELECT || LOWORD(lParam) == NIN_KEYSELECT) showSettings();
            return 0;
        }
        return DefWindowProcW(settings_, message, wParam, lParam);
    }

    HINSTANCE instance_;
    ProfileStore profiles_;
    Overlay overlay_;
    Hotkeys hotkeys_;
    Config config_;
    std::wstring active_;
    std::vector<Monitor> monitors_;
    std::vector<std::wstring> profileNames_;
    std::vector<Control> controls_;
    UINT dpi_ = 96;
    UINT taskbarCreated_ = 0;
    unsigned modalDepth_ = 0;
    bool loading_ = true;
    std::optional<std::size_t> capture_;
    HFONT font_ = nullptr;
    HICON icon_ = nullptr;
    HICON smallIcon_ = nullptr;
    HWND settings_ = nullptr;
    RECT pageFrame_{};
    std::array<HWND, kPageTitles.size()> pageButtons_{};
    HWND visible_ = nullptr;
    HWND style_ = nullptr;
    HWND color_ = nullptr;
    HWND outlineColor_ = nullptr;
    HWND opacity_ = nullptr;
    HWND opacityLabel_ = nullptr;
    HWND monitor_ = nullptr;
    HWND preview_ = nullptr;
    HWND profileCombo_ = nullptr;
    HWND activeLabel_ = nullptr;
    std::array<HWND, kNumbers.size()> numbers_{};
    std::array<HWND, kNumbers.size()> spins_{};
    std::array<HWND, kActionKeys.size()> captureButtons_{};
    std::array<COLORREF, 16> customColors_{};
};

}  // namespace

int runApp(HINSTANCE instance, const std::filesystem::path& base,
           std::wstring_view profile, bool openSettings) {
    return App(instance, base).run(profile, openSettings);
}
