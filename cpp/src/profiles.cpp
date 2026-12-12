// SPDX-License-Identifier: MIT
#include "profiles.h"

// Одноимённый макрос GDI не должен подменять метод IJsonValue.
#undef GetObject
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <type_traits>
#include <utility>

namespace {

namespace fs = std::filesystem;
using namespace winrt::Windows::Data::Json;
constexpr wchar_t kProfileExtension[] = L".json";

std::wstring_view trim(std::wstring_view text) {
    constexpr std::wstring_view whitespace = L" \t\n\r\v\f";
    const auto first = text.find_first_not_of(whitespace);
    if (first == std::wstring_view::npos) return {};
    return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

bool equalIgnoreCase(std::wstring_view text, std::wstring_view expected) {
    return text.size() == expected.size() &&
        CompareStringOrdinal(text.data(), static_cast<int>(text.size()),
                             expected.data(), static_cast<int>(expected.size()), TRUE) == CSTR_EQUAL;
}

bool isDeviceName(std::wstring_view name) {
    // Имя устройства остаётся зарезервированным и перед расширением.
    auto stem = name.substr(0, name.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.remove_suffix(1);
    for (const auto* device : {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$", L"CLOCK$"}) {
        if (equalIgnoreCase(stem, device)) return true;
    }
    if (stem.size() != 4) return false;
    const wchar_t digit = stem.back();
    return ((digit >= L'1' && digit <= L'9') || digit == L'\u00b9' ||
            digit == L'\u00b2' || digit == L'\u00b3') &&
        (equalIgnoreCase(stem.substr(0, 3), L"COM") || equalIgnoreCase(stem.substr(0, 3), L"LPT"));
}

std::optional<std::wstring> readUtf8(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return std::nullopt;
    const std::string bytes(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
    std::string_view text(bytes);
    if (text.substr(0, 3) == "\xef\xbb\xbf") text.remove_prefix(3);
    if (text.empty()) return std::wstring{};
    if (text.size() > INT_MAX) return std::nullopt;
    const auto byteCount = static_cast<int>(text.size());
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), byteCount, nullptr, 0);
    if (!length) return std::nullopt;
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), byteCount, result.data(), length)) {
        return std::nullopt;
    }
    return result;
}

std::error_code win32Error(DWORD error) {
    return {static_cast<int>(error), std::system_category()};
}

void writeAtomically(const fs::path& target, std::string_view bytes, bool replace) {
    if (bytes.size() > MAXDWORD) throw std::length_error("Файл профиля слишком большой.");
    const auto directory = target.parent_path();
    if (!directory.empty()) fs::create_directories(directory);

    static std::atomic<unsigned> sequence{0};
    const auto prefix = L".opencrosshair-" + std::to_wstring(GetCurrentProcessId()) + L"-";
    fs::path temporary;
    HANDLE file;
    for (;;) {
        temporary = directory / (prefix + std::to_wstring(sequence.fetch_add(1, std::memory_order_relaxed)) + L".tmp");
        file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) break;
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) {
            throw fs::filesystem_error("Не удалось создать временный файл", temporary, win32Error(error));
        }
    }

    DWORD error = ERROR_SUCCESS;
    const auto byteCount = static_cast<DWORD>(bytes.size());
    DWORD written = 0;
    if (!WriteFile(file, bytes.data(), byteCount, &written, nullptr)) error = GetLastError();
    else if (written != byteCount) error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(file)) error = GetLastError();
    if (!CloseHandle(file) && error == ERROR_SUCCESS) error = GetLastError();

    // Запрет перезаписи проверяется самим переименованием, а не отдельной проверкой файла.
    if (error == ERROR_SUCCESS) {
        const DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
        if (MoveFileExW(temporary.c_str(), target.c_str(), flags)) return;
        error = GetLastError();
    }
    DeleteFileW(temporary.c_str());
    throw fs::filesystem_error("Не удалось сохранить файл", target, win32Error(error));
}

IJsonValue getValue(const JsonObject& object, const wchar_t* key, JsonValueType type) {
    if (!object.HasKey(key)) return nullptr;
    const auto value = object.Lookup(key);
    return value && value.ValueType() == type ? value : IJsonValue{nullptr};
}

// Диапазоны соответствуют интерфейсу, но файл допускает нулевую непрозрачность.
template <typename C, typename Visit>
void visitNumbers(C& config, Visit visit) {
    visit(L"opacity", config.opacity, 0, 1);
    visit(L"size", config.size, 0, 500);
    visit(L"thickness", config.thickness, 1, 100);
    visit(L"gap", config.gap, 0, 500);
    visit(L"dot_size", config.dotSize, 0, 100);
    visit(L"outline_width", config.outlineWidth, 0, 50);
    visit(L"circle_radius", config.circleRadius, 0, 500);
    visit(L"circle_thickness", config.circleThickness, 1, 100);
    visit(L"offset_x", config.offsetX, kOffsetMin, kOffsetMax);
    visit(L"offset_y", config.offsetY, kOffsetMin, kOffsetMax);
}

template <typename T>
T readNumber(const JsonObject& object, const wchar_t* key, T fallback, int min, int max) {
    const auto value = getValue(object, key, JsonValueType::Number);
    if (!value) return fallback;
    const double number = value.GetNumber();
    if (!(number >= min && number <= max)) return fallback;
    if constexpr (std::is_integral_v<T>) {
        if (number != std::trunc(number)) return fallback;
    }
    return static_cast<T>(number);
}

COLORREF readColor(const JsonObject& object, const wchar_t* key, COLORREF fallback) {
    const auto value = getValue(object, key, JsonValueType::String);
    if (!value) return fallback;
    const auto string = value.GetString();
    const std::wstring_view text(string);
    if (text.size() != 7 || text.front() != L'#') return fallback;

    unsigned rgb = 0;
    for (const wchar_t ch : text.substr(1)) {
        int digit;
        if (ch >= L'0' && ch <= L'9') digit = ch - L'0';
        else if (ch >= L'a' && ch <= L'f') digit = ch - L'a' + 10;
        else if (ch >= L'A' && ch <= L'F') digit = ch - L'A' + 10;
        else return fallback;
        rgb = (rgb << 4) | static_cast<unsigned>(digit);
    }
    return RGB(rgb >> 16, (rgb >> 8) & 0xff, rgb & 0xff);
}

// WinRT экранирует строки и форматирует значения; добавляем только отступы объекта.
std::wstring formatJson(const JsonObject& object, std::size_t indent = 0) {
    std::wstring result = L"{";
    const auto memberIndent = indent + 2;
    bool first = true;
    for (const auto& entry : object) {
        result += first ? L"\n" : L",\n";
        first = false;
        result.append(memberIndent, L' ');
        result += std::wstring_view(JsonValue::CreateStringValue(entry.Key()).Stringify());
        result += L": ";
        const auto value = entry.Value();
        const auto type = value.ValueType();
        if (type == JsonValueType::Object) {
            result += formatJson(value.GetObject(), memberIndent);
            continue;
        }
        if (type == JsonValueType::Number) {
            const double number = value.GetNumber();
            // Python различает целый индекс монитора и число с плавающей точкой.
            if (number >= INT_MIN && number <= INT_MAX && number == std::trunc(number)) {
                result += std::to_wstring(static_cast<int>(number));
                continue;
            }
        }
        result += std::wstring_view(value.Stringify());
    }
    if (!first) result.append(1, L'\n').append(indent, L' ');
    result += L'}';
    return result;
}

}  // namespace

ProfileStore::ProfileStore(std::filesystem::path base) : base_(std::move(base)) {}

std::wstring ProfileStore::validateName(std::wstring_view name) {
    constexpr std::wstring_view forbidden = L"<>:\"/\\|?*";
    // Оставляем пять символов под .json. Пробелы по краям несовместимы с чтением active_profile.txt.
    if (name.empty() || name.size() > 250 || name != trim(name) || name.back() == L'.' ||
        name.find_first_of(forbidden) != std::wstring_view::npos ||
        std::any_of(name.begin(), name.end(), [](wchar_t ch) { return ch < L' '; }) || isDeviceName(name) ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()),
                            nullptr, 0, nullptr, nullptr)) {
        throw std::invalid_argument("Недопустимое имя профиля.");
    }
    return std::wstring(name);
}

std::filesystem::path ProfileStore::profilePath(std::wstring_view name) const {
    return base_ / L"profiles" / (validateName(name) + kProfileExtension);
}

std::wstring ProfileStore::activeName() const {
    if (const auto text = readUtf8(base_ / L"active_profile.txt")) {
        try {
            return validateName(trim(*text));
        } catch (const std::invalid_argument&) {
            // Повреждённый указатель не должен мешать запуску.
        }
    }
    return L"default";
}

void ProfileStore::setActiveName(std::wstring_view name) const {
    writeAtomically(base_ / L"active_profile.txt", winrt::to_string(validateName(name)), true);
}

std::vector<std::wstring> ProfileStore::list() const {
    const auto directory = base_ / L"profiles";
    std::error_code error;
    fs::directory_iterator entries(directory, error);
    if (error == std::errc::no_such_file_or_directory) return {};
    if (error) throw fs::filesystem_error("Не удалось открыть каталог профилей", directory, error);

    std::vector<std::wstring> names;
    for (const auto& entry : entries) {
        if (!equalIgnoreCase(entry.path().extension().native(), kProfileExtension) || !entry.is_regular_file()) continue;
        try {
            names.push_back(validateName(entry.path().stem().native()));
        } catch (const std::invalid_argument&) {
            // Посторонний файл с именем, которое нельзя использовать как имя профиля.
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool ProfileStore::exists(std::wstring_view name) const {
    return fs::is_regular_file(profilePath(name));
}

Config ProfileStore::read(std::wstring_view name) const {
    const auto text = readUtf8(profilePath(name));
    if (!text) return {};
    try {
        JsonObject object{nullptr};
        if (!JsonObject::TryParse(*text, object)) return {};

        Config config;
        if (const auto visible = getValue(object, L"visible", JsonValueType::Boolean)) {
            config.visible = visible.GetBoolean();
        }
        if (const auto style = getValue(object, L"style", JsonValueType::String)) {
            const auto string = style.GetString();
            const auto nameOnDisk = trim(std::wstring_view(string));
            for (std::size_t i = 0; i < kStyles.size(); ++i) {
                if (equalIgnoreCase(nameOnDisk, kStyles[i])) {
                    config.style = static_cast<Style>(i);
                    break;
                }
            }
        }
        config.color = readColor(object, L"color", config.color);
        config.outlineColor = readColor(object, L"outline_color", config.outlineColor);
        visitNumbers(config, [&](const wchar_t* key, auto& field, int min, int max) {
            field = readNumber(object, key, field, min, max);
        });
        // Строка "primary" и отсутствующий или неверный индекс оставляют значение по умолчанию.
        config.monitor = readNumber(object, L"monitor", config.monitor, 0, INT_MAX);
        if (const auto value = getValue(object, L"hotkeys", JsonValueType::Object)) {
            const auto hotkeys = value.GetObject();
            for (std::size_t i = 0; i < kActionKeys.size(); ++i) {
                if (const auto key = getValue(hotkeys, kActionKeys[i], JsonValueType::String)) {
                    config.hotkeys[i] = std::wstring_view(key.GetString());
                }
            }
        }
        return config;
    } catch (const winrt::hresult_error&) {
        return {};
    }
}

void ProfileStore::save(std::wstring_view name, const Config& config, bool replace) const {
    const auto path = profilePath(name);
    JsonObject object;
    object.SetNamedValue(L"visible", JsonValue::CreateBooleanValue(config.visible));
    const auto style = static_cast<std::size_t>(config.style);
    object.SetNamedValue(L"style", JsonValue::CreateStringValue(
        kStyles[style < kStyles.size() ? style : static_cast<std::size_t>(Style::CrossDot)]));
    object.SetNamedValue(L"color", JsonValue::CreateStringValue(colorText(config.color)));
    object.SetNamedValue(L"outline_color", JsonValue::CreateStringValue(colorText(config.outlineColor)));
    visitNumbers(config, [&](const wchar_t* key, double number, int, int) {
        object.SetNamedValue(key, JsonValue::CreateNumberValue(number));
    });
    object.SetNamedValue(L"monitor", config.monitor < 0
        ? JsonValue::CreateStringValue(L"primary") : JsonValue::CreateNumberValue(config.monitor));
    JsonObject hotkeys;
    for (std::size_t i = 0; i < kActionKeys.size(); ++i) {
        hotkeys.SetNamedValue(kActionKeys[i], JsonValue::CreateStringValue(config.hotkeys[i]));
    }
    object.SetNamedValue(L"hotkeys", hotkeys.as<IJsonValue>());
    writeAtomically(path, winrt::to_string(formatJson(object) + L'\n'), replace);
}

void ProfileStore::remove(std::wstring_view name) const {
    const auto path = profilePath(name);
    if (!DeleteFileW(path.c_str())) {
        throw fs::filesystem_error("Не удалось удалить профиль", path, win32Error(GetLastError()));
    }
}

std::wstring colorText(COLORREF color) {
    constexpr wchar_t hex[] = L"0123456789abcdef";
    const BYTE channels[] = {GetRValue(color), GetGValue(color), GetBValue(color)};
    std::wstring text(7, L'#');
    for (std::size_t i = 0; i < 3; ++i) {
        text[1 + 2 * i] = hex[channels[i] >> 4];
        text[2 + 2 * i] = hex[channels[i] & 0xf];
    }
    return text;
}
