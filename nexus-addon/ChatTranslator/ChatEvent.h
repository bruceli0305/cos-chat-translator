#pragma once

#include <cstdint>
#include <cstring>
#include <windows.h>
#include <string>

namespace chat {
enum class Channel { All, Map, Local, Party, Squad, Guild, Team, Whisper, Npc, System };

struct Incoming {
    Channel channel;
    FILETIME time;
    std::string sender;
    std::string text;
    bool hasBody = false;
    uint32_t nativeChannel = 0;
    std::string guildId;
    std::string guildTag;
    std::string recipient{};
};

inline std::string GuildLabel(uint32_t nativeChannel, const std::string& tag = {})
{
    const auto channel = nativeChannel >= 18 && nativeChannel <= 23
        ? "G" + std::to_string(nativeChannel - 17) : "G";
    return "[" + channel + "]" + (tag.empty() ? "" : " [" + tag + "]");
}

inline std::string CopyText(const char* text, size_t limit)
{
    if (!text) return {};
    const size_t length = strnlen_s(text, limit + 1);
    if (length > limit || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, static_cast<int>(length), nullptr, 0))
        return {};
    std::string copy(text, length);
    for (auto& byte : copy) {
        if (static_cast<unsigned char>(byte) < 0x20 || byte == 0x7f) byte = ' ';
    }
    if (copy.find_first_not_of(' ') == std::string::npos) return {};
    return copy;
}

}
