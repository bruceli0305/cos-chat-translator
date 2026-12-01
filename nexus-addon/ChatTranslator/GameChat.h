#pragma once

#include "CaptureBridge.h"
#include "ChatEvent.h"
#include "ImeBridge.h"
#include <Nexus.h>
#include <optional>
#include <array>
#include <filesystem>
#include <string_view>
#include <vector>

namespace chat {
enum class CaptureStatus { UnsupportedClient, HookUnavailable, Ready };
using ChatReceiver = void (*)(Incoming message);

struct GameTab {
    uint32_t id = 0;
    std::string name;
    uint64_t channels = 0;
};

struct GameTabs {
    std::vector<GameTab> tabs;
    uint32_t selectedId = 0;
};

CaptureStatus StartGameChat(AddonAPI_t& nexus, ChatReceiver receiver, const std::filesystem::path& directory);
void PumpGameChat();
INPUTBINDS_PROCESS GameChatInput(bool screenshot);
uint32_t TakeGameChatInputs();
void StopGameChat(AddonAPI_t& nexus);
GameTabs ReadGameTabs();
const imebridge::Api* LoadGameIme(const std::filesystem::path& directory);
std::array<std::string, 6> ReadGameGuildIds();
std::optional<Channel> ReadGameChannel(uint32_t channel);
std::optional<Incoming> ReadDecodedChat(Channel channel, FILETIME time, std::wstring_view decoded);
std::string BuildWhisperCommand(std::string_view recipient, std::string_view text);
std::string BuildChannelMessage(std::string_view text);
bool CanSendGameChat(uint32_t channel);
bool SendGameChat(HWND window, uint32_t channel, std::string_view text);
bool CanSendGameEmote();
bool SendGameEmote(HWND window, size_t index);
bridge::SendStatus TakeGameSendStatus();
bool CanLocateGameMapPoint();
bool LocateGameMapPoint(HWND window, uint32_t id);
bridge::SendStatus TakeGameMapStatus();

// The client copies the coded string while submitting a decode. Its callback
// can run later and receives the opaque context as its first parameter.
using DecodeResult = void (*)(void*, const wchar_t*);
using DecodeText = void (*)(const wchar_t*, DecodeResult, void*);
using AppendChat = void (*)(uintptr_t, const void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
using ChatContext = uintptr_t (*)();
}
