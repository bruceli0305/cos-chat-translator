#pragma once
#include <Nexus.h>
#include <cstdint>
#include <string_view>

namespace chat::bridge {
inline constexpr size_t kTextLimit = 2048;
inline constexpr bool IsNpcChannel(uint32_t channel) { return channel >= 24 && channel <= 33; }
inline constexpr uint32_t kSystemChannel = 34;
inline constexpr uint32_t kLegacySystemFlag = 1u << 31; // v0.5.9 bridge, until the game restarts.
struct Row {
    uint32_t channel = 0;
    FILETIME time{};
    uint32_t length = 0;
    wchar_t text[kTextLimit]{};
};
struct HookInfo {
    uintptr_t target = 0;
    uint8_t original[32]{};
};
// ABI 1 is process-resident. No STL object or pointer into the reloadable DLL crosses this boundary.
struct Api {
    uint32_t version;
    uint64_t (*open)();
    bool (*attach)(uint64_t, AddonAPI_t*, void*, void*, uintptr_t, uintptr_t);
    void (*close)(uint64_t);
    bool (*pop)(uint64_t, Row*);
    uintptr_t (*threadTeb)();
    HookInfo (*hookInfo)();
    INPUTBINDS_PROCESS input;
    INPUTBINDS_PROCESS screenshotInput;
    uint32_t (*takeInputs)(uint64_t);
    bool (*attachNpc)(uint64_t, AddonAPI_t*, void*, void*);
    HookInfo (*npcInfo)();
};
using GetApi = const Api* (*)();

inline constexpr size_t kChatLineLimit = 199;
inline constexpr std::wstring_view kWhisperPrefix = L"/whisper ";
using ExecuteChatCommand = uint32_t (*)(const wchar_t*);
using FindChatChannel = uintptr_t (*)(uintptr_t, uint32_t);
using SendChatChannel = void (*)(uintptr_t, uint32_t, const wchar_t*);
inline constexpr uint32_t kSayChannel = 35;
inline constexpr uint32_t kWhisperChannel = 42;
inline constexpr bool IsGuildChannel(uint32_t channel) { return channel >= 18 && channel <= 23; }
inline constexpr bool IsSendChannel(uint32_t channel)
{
    return IsGuildChannel(channel) || (channel >= kSayChannel && channel <= 38) || channel == 40;
}
enum class SendStatus : uint32_t { Idle, Pending, Submitted, Unavailable, Rejected };
struct SendApi {
    uint32_t version;
    bool (*ready)(uint64_t);
    bool (*queue)(uint64_t, HWND, ExecuteChatCommand, const wchar_t*, size_t);
    SendStatus (*take)(uint64_t);
    bool (*queueChannel)(uint64_t, HWND, uint32_t, FindChatChannel, SendChatChannel, const wchar_t*, size_t);
    bool (*queueEmote)(uint64_t, HWND, ExecuteChatCommand, size_t);
    bool (*queueSayEmote)(uint64_t, HWND, FindChatChannel, SendChatChannel, size_t);
};
using GetSendApi = const SendApi* (*)();

using FindMapPoint = uintptr_t (*)(uint32_t, uint32_t*);
using DispatchMapEvent = void (*)(uint32_t, const void*, const void*);
struct MapApi {
    uint32_t version;
    bool (*ready)(uint64_t);
    bool (*queue)(uint64_t, HWND, uint32_t, FindMapPoint, DispatchMapEvent);
    SendStatus (*take)(uint64_t);
};
using GetMapApi = const MapApi* (*)();
}
