#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <windows.h>

namespace chat {
inline bool SaveDisplayPreference(const std::filesystem::path& directory, const wchar_t* filename, std::string_view value)
{
    if (directory.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) return false;
    const auto path = directory / filename;
    const auto temporary = path.wstring() + L".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file << value << "\r\n";
    file.close();
    return file && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

enum class InterfaceLanguage { SimplifiedChinese, English, Russian };
inline constexpr auto kInterfaceLanguageFile = L"interface-language.txt";

inline InterfaceLanguage LoadInterfaceLanguage(const std::filesystem::path& directory)
{
    if (!directory.empty()) {
        std::ifstream file(directory / kInterfaceLanguageFile);
        std::string code;
        if (file >> code) {
            file >> std::ws;
            if (file.eof()) {
                if (code == "zh-CN") return InterfaceLanguage::SimplifiedChinese;
                if (code == "ru") return InterfaceLanguage::Russian;
            }
        }
    }
    return InterfaceLanguage::English;
}

inline bool SaveInterfaceLanguage(const std::filesystem::path& directory, InterfaceLanguage language)
{
    switch (language) {
    case InterfaceLanguage::SimplifiedChinese: return SaveDisplayPreference(directory, kInterfaceLanguageFile, "zh-CN");
    case InterfaceLanguage::English: return SaveDisplayPreference(directory, kInterfaceLanguageFile, "en");
    case InterfaceLanguage::Russian: return SaveDisplayPreference(directory, kInterfaceLanguageFile, "ru");
    }
    return false;
}

struct DisplayPercent {
    const wchar_t* filename;
    int minimum, maximum, initial;

    constexpr int Clamp(int percent) const { return std::clamp(percent, minimum, maximum); }

    int Load(const std::filesystem::path& directory) const
    {
        if (directory.empty()) return initial;
        std::ifstream file(directory / filename);
        int percent = 0;
        if (!(file >> percent) || Clamp(percent) != percent) return initial;
        file >> std::ws;
        return file.eof() ? percent : initial;
    }

    bool Save(const std::filesystem::path& directory, int percent) const
    {
        return Clamp(percent) == percent && SaveDisplayPreference(directory, filename, std::to_string(percent));
    }
};

inline constexpr DisplayPercent kTextScale{L"text-scale.txt", 75, 200, 100};
inline constexpr DisplayPercent kBackgroundTransparency{L"background-transparency.txt", 0, 100, 38};

inline constexpr auto kShortcutFile = L"shortcuts.txt";
inline constexpr uint16_t kShortcutCtrl = 0x100;
inline constexpr uint16_t kShortcutAlt = 0x200;
inline constexpr uint16_t kShortcutShift = 0x400;
using Shortcuts = std::array<uint16_t, 2>;

inline bool IsShortcutKey(uint16_t key)
{
    return (key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9') || (key >= VK_F1 && key <= VK_F24);
}

inline bool ValidShortcuts(const Shortcuts& shortcuts)
{
    return std::ranges::all_of(shortcuts, [](uint16_t shortcut) {
        return !shortcut || (shortcut <= 0x7ff && IsShortcutKey(shortcut & 0xff));
    }) && (!shortcuts[0] || shortcuts[0] != shortcuts[1]);
}

inline Shortcuts LoadShortcuts(const std::filesystem::path& directory)
{
    Shortcuts result{};
    if (directory.empty()) return result;
    std::ifstream file(directory / kShortcutFile);
    if (!(file >> result[0] >> result[1]) || !ValidShortcuts(result)) return {};
    file >> std::ws;
    return file.eof() ? result : Shortcuts{};
}
}
