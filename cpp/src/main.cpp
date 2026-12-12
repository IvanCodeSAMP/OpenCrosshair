// SPDX-License-Identifier: MIT
#include "app.h"
#include "crosshair.h"
#include "settings.h"

#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <winrt/base.h>

#include <sstream>
#include <stdexcept>
#include <vector>

namespace {

struct Apartment {
    Apartment() { winrt::init_apartment(winrt::apartment_type::single_threaded); }
    ~Apartment() { winrt::uninit_apartment(); }
};

class GdiPlus {
public:
    GdiPlus() {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&token_, &input, nullptr) != Gdiplus::Ok) {
            throw std::runtime_error("GDI+");
        }
    }
    ~GdiPlus() { Gdiplus::GdiplusShutdown(token_); }

private:
    ULONG_PTR token_{};
};

struct Options {
    std::wstring profile;
    bool listMonitors = false;
    bool openSettings = true;
    bool help = false;
};

constexpr wchar_t kUsage[] =
    L"OpenCrosshair [--profile ИМЯ] [--no-settings] [--list-monitors]\r\n";

std::filesystem::path exeDirectory() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const auto length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (!length) winrt::throw_last_error();
        if (length < buffer.size()) {
            return std::filesystem::path(std::wstring_view(buffer.data(), length)).parent_path();
        }
        buffer.resize(buffer.size() * 2);
    }
}

Options parseOptions() {
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) winrt::throw_last_error();
    struct FreeArgs {
        wchar_t** args;
        ~FreeArgs() { LocalFree(args); }
    } freeArgs{args};

    Options options;
    for (int i = 1; i < count; ++i) {
        const std::wstring_view arg = args[i];
        if (arg == L"--no-settings") {
            options.openSettings = false;
        } else if (arg == L"--list-monitors") {
            options.listMonitors = true;
        } else if (arg == L"--help" || arg == L"-h") {
            options.help = true;
        } else if (arg == L"--profile" && i + 1 < count) {
            options.profile = args[++i];
        } else if (arg.substr(0, 10) == L"--profile=") {
            options.profile = arg.substr(10);
        } else {
            throw std::wstring(L"Неизвестный или неполный параметр: ") + std::wstring(arg) +
                L"\n\n" + kUsage;
        }
    }
    return options;
}

void printText(const std::wstring& text) {
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    if ((!output || output == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS)) {
        output = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    DWORD written = 0;
    DWORD mode = 0;
    if (output && output != INVALID_HANDLE_VALUE) {
        if (GetConsoleMode(output, &mode)) {
            if (WriteConsoleW(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr)) return;
        } else {
            const auto utf8 = winrt::to_string(text);
            if (WriteFile(output, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr)) return;
        }
    }
    MessageBoxW(nullptr, text.c_str(), kAppName, MB_OK | MB_ICONINFORMATION);
}

std::wstring listMonitors() {
    std::wostringstream result;
    const auto monitors = enumerateMonitors();
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        const auto& [bounds, name, dpi, primary] = monitors[i];
        result << i << L": " << name << L' ' << bounds.right - bounds.left << L'x'
               << bounds.bottom - bounds.top << L" at " << bounds.left << L',' << bounds.top << L"\r\n";
    }
    return result.str();
}

std::wstring errorText(const char* message) {
    UINT encoding = CP_UTF8;
    int count = MultiByteToWideChar(encoding, MB_ERR_INVALID_CHARS, message, -1, nullptr, 0);
    if (!count) {
        encoding = CP_ACP;
        count = MultiByteToWideChar(encoding, 0, message, -1, nullptr, 0);
    }
    if (!count) return L"";
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(encoding, 0, message, -1, result.data(), count);
    result.pop_back();
    return result;
}

}  // namespace

void reportCurrentError(HWND owner, std::wstring_view action) {
    std::wstring details;
    try {
        throw;
    } catch (const std::wstring& message) {
        details = message;
    } catch (const winrt::hresult_error& error) {
        details = error.message().c_str();
    } catch (const std::exception& error) {
        details = errorText(error.what());
    } catch (...) {
        details = L"Неизвестная ошибка.";
    }
    std::wstring text(action);
    if (!details.empty()) text += L"\n\n" + details;
    MessageBoxW(owner, text.c_str(), kAppName, MB_OK | MB_ICONERROR);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    try {
        const auto options = parseOptions();
        if (options.help || options.listMonitors) {
            printText(options.help ? kUsage : listMonitors());
            return 0;
        }

        const INITCOMMONCONTROLSEX controls{
            sizeof(INITCOMMONCONTROLSEX), ICC_STANDARD_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_UPDOWN_CLASS,
        };
        if (!InitCommonControlsEx(&controls)) throw std::runtime_error("InitCommonControlsEx");
        Apartment apartment;
        GdiPlus gdiPlus;
        return runApp(instance, exeDirectory(), options.profile, options.openSettings);
    } catch (...) {
        reportCurrentError(nullptr, L"Не удалось запустить OpenCrosshair.");
        return 1;
    }
}
