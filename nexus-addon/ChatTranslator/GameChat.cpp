#include "GameChat.h"
#include "ClientLayout.h"
#include <fstream>
#include <wincrypt.h>
#include "Translation.h"

#include <array>
#include <algorithm>
#include <intrin.h>
#include <utility>

namespace chat {
namespace {
constexpr size_t kChatContextOffset = 0xa0;
constexpr size_t kTabsOffset = 0xb0;
constexpr size_t kSelectedTabOffset = 0x108;
constexpr size_t kMaxTabs = 32;
constexpr size_t kTabNameSize = 16;
constexpr size_t kTextLimit = bridge::kTextLimit;

bool ReadBytes(uintptr_t address, void* output, size_t size)
{
    SIZE_T read = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
        output, size, &read) && read == size;
}

template<class T> bool Read(uintptr_t address, T& value)
{
    return ReadBytes(address, &value, sizeof(value));
}

struct TabArray {
    uintptr_t data;
    uint32_t capacity;
    uint32_t count;
    bool operator==(const TabArray&) const = default;
};

struct NativeTab {
    uintptr_t vtable;
    uint32_t id;
    uint32_t reserved;
    uintptr_t name;
    uint32_t nameLength;
    uint8_t state[28];
    uint64_t channels;
};
static_assert(offsetof(NativeTab, name) == 0x10 && offsetof(NativeTab, channels) == 0x38);

std::wstring_view Trim(std::wstring_view value)
{
    constexpr std::wstring_view space = L" \r\n\t\u00a0";
    const auto first = value.find_first_not_of(space);
    if (first == std::wstring_view::npos) return {};
    return value.substr(first, value.find_last_not_of(space) - first + 1);
}

std::wstring_view WithoutClockPrefix(std::wstring_view line)
{
    if (!line.starts_with(L'[')) return line;
    const auto close = line.find(L']');
    if (close != 5 && close != 6) return line;
    const auto clock = line.substr(1, close - 1);
    const auto colon = clock.size() - 3;
    constexpr std::wstring_view digits = L"0123456789";
    if (clock[colon] != L':' || clock.substr(0, colon).find_first_not_of(digits) != std::wstring_view::npos
        || clock.substr(colon + 1).find_first_not_of(digits) != std::wstring_view::npos) return line;
    const int hour = colon == 1 ? clock[0] - L'0' : (clock[0] - L'0') * 10 + clock[1] - L'0';
    if (hour > 23 || clock[colon + 1] > L'5') return line;
    return Trim(line.substr(close + 1));
}

std::wstring StripMarkup(std::wstring_view value)
{
    std::wstring plain;
    size_t start = 0;
    while (start < value.size()) {
        if (value[start] == L'<') {
            const auto end = value.find(L'>', start + 1);
            if (end != std::wstring_view::npos) {
                const auto tag = value.substr(start + 1, end - start - 1);
                if (tag == L"a" || tag == L"c" || tag == L"/a" || tag == L"/c"
                    || tag.starts_with(L"a=") || tag.starts_with(L"c=")) {
                    start = end + 1;
                    continue;
                }
            }
        }
        plain.push_back(value[start++]);
    }
    return plain;
}

bool ValidWhisperRecipient(std::wstring_view name)
{
    return !name.empty() && name.size() <= 64 && name.find_first_of(L",，/\\:：[]<>\"") == std::wstring_view::npos
        && std::ranges::none_of(name, [](wchar_t ch) { return ch < L' ' || ch == 0x7f || ch == 0x2028 || ch == 0x2029; });
}

struct PlayerHeading {
    std::wstring display;
    std::string name;
};

std::optional<PlayerHeading> ReadPlayerHeading(std::wstring_view heading)
{
    const auto start = heading.find(L"[&");
    if (start == std::wstring_view::npos) return {};
    const auto end = heading.find(L']', start + 2);
    if (end == std::wstring_view::npos) return {};
    const auto encoded = heading.substr(start + 2, end - start - 2);
    if (encoded.empty() || encoded.size() > 112
        || encoded.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") != std::wstring_view::npos)
        return {};
    std::array<BYTE, 84> bytes{};
    DWORD size = static_cast<DWORD>(bytes.size());
    if (!CryptStringToBinaryW(encoded.data(), static_cast<DWORD>(encoded.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT,
        bytes.data(), &size, nullptr, nullptr)) return {};
    auto name = PlayerLinkName({bytes.data(), size});
    if (name.empty()) return {};
    std::wstring result(heading.substr(0, start));
    result += Wide(name);
    result += heading.substr(end + 1);
    return PlayerHeading{std::move(result), std::move(name)};
}

bool capture = false;
ChatReceiver receive = nullptr;
uintptr_t tabProfileBase = 0;
client::Layout layout{};
const bridge::Api* resident = nullptr;
const bridge::Api* npcResident = nullptr;
const bridge::SendApi* sendBridge = nullptr;
const bridge::MapApi* mapBridge = nullptr;
bridge::FindMapPoint findMapPoint = nullptr;
bridge::DispatchMapEvent dispatchMapEvent = nullptr;
bridge::ExecuteChatCommand executeChatCommand = nullptr;
bridge::FindChatChannel findChatChannel = nullptr;
bridge::SendChatChannel sendChatChannel = nullptr;
uint64_t session = 0;
uint64_t npcSession = 0;
void* npcFormat = nullptr;
#ifdef CHAT_TRANSLATOR_TEST
ChatContext fixtureChatContext = nullptr;
#endif

HMODULE LoadResident(const std::filesystem::path& directory, const wchar_t* name)
{
    if (directory.empty()) return nullptr;
    try {
        const auto path = std::filesystem::absolute(directory / name);
        HMODULE module = GetModuleHandleW(path.c_str());
        if (!module) {
            HMODULE self = nullptr;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(LoadResident), &self)) return nullptr;
            const auto resource = FindResourceW(self, MAKEINTRESOURCEW(101), RT_RCDATA);
            const auto size = resource ? SizeofResource(self, resource) : 0;
            const auto data = resource ? LockResource(LoadResource(self, resource)) : nullptr;
            if (!data || !size) return nullptr;
            std::filesystem::create_directories(path.parent_path());
            const auto temporary = path.wstring() + L".tmp";
            {
                std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
                file.write(static_cast<const char*>(data), size);
                file.close();
                if (!file) return nullptr;
            }
            if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return nullptr;
            module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!module) return nullptr;
        }
        return module;
    } catch (...) { return nullptr; }
}

const bridge::Api* LoadBridge(const std::filesystem::path& directory)
{
    const auto module = LoadResident(directory, L"CoSChatCapture-v2.dll");
    const auto get = module ? reinterpret_cast<bridge::GetApi>(GetProcAddress(module, "GetChatCaptureBridge")) : nullptr;
    const auto api = get ? get() : nullptr;
    if (!api || api->version != 2) return nullptr;
    constexpr const char* sendExports[]{"GetChatSendBridge", "GetChatSendBridgeV2", "GetChatSendBridgeV3", "GetChatSendBridgeV4",
        "GetChatSendBridgeV5"};
    for (uint32_t version = static_cast<uint32_t>(std::size(sendExports)); version > 0; --version) {
        const auto getSend = reinterpret_cast<bridge::GetSendApi>(GetProcAddress(module, sendExports[version - 1]));
        if (const auto sender = getSend ? getSend() : nullptr; sender && sender->version == version) {
            sendBridge = sender;
            break;
        }
    }
    const auto getMap = reinterpret_cast<bridge::GetMapApi>(GetProcAddress(module, "GetChatMapBridge"));
    if (const auto maps = getMap ? getMap() : nullptr; maps && maps->version == 1) mapBridge = maps;
    return api;
}

bool IsChatContext(uintptr_t context)
{
    uintptr_t vtable = 0;
    return Read(context, vtable) && vtable == tabProfileBase + layout.contextVtable;
}

uintptr_t TlsChatContext(uintptr_t teb)
{
    uint32_t index = 0;
    uintptr_t vector = 0, storage = 0, root = 0, context = 0;
    if (!tabProfileBase || !teb || !Read(tabProfileBase + layout.tlsIndex, index) || index > 1087
        || !Read(teb + 0x58, vector) || !vector || !Read(vector + index * sizeof(uintptr_t), storage)
        || !storage || !Read(storage + 0x10, root) || !root || !Read(root + kChatContextOffset, context)
        || !IsChatContext(context)) return 0;
    return context;
}

std::pair<void*, DecodeText> ClientFunctions()
{
#ifdef CHAT_TRANSLATOR_TEST
    using Fixture = void (*)(void**, DecodeText*, uintptr_t*, ChatContext*, void**, bridge::ExecuteChatCommand*,
        bridge::FindChatChannel*, bridge::SendChatChannel*, bridge::FindMapPoint*, bridge::DispatchMapEvent*);
    const auto symbol = GetProcAddress(GetModuleHandleW(nullptr), "ChatTranslatorFixture");
    Fixture fixture = nullptr;
    std::memcpy(&fixture, &symbol, sizeof(fixture));
    if (fixture) {
        std::pair<void*, DecodeText> functions{};
        fixture(&functions.first, &functions.second, &tabProfileBase, &fixtureChatContext, &npcFormat, &executeChatCommand,
            &findChatChannel, &sendChatChannel, &findMapPoint, &dispatchMapEvent);
        if (functions.first && functions.second) {
            layout.contextVtable = 0x2187c30;
            layout.tabVtable = 0x21895b0;
            return functions;
        }
    }
#endif
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 image{};
    tabProfileBase = 0;
    layout = {};
    if (!Read(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0
        || dos.e_lfanew > 4096 || !Read(base + static_cast<uintptr_t>(dos.e_lfanew), image)
        || image.Signature != IMAGE_NT_SIGNATURE || image.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64
        || image.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC
        || image.FileHeader.NumberOfSections > 32 || !image.FileHeader.NumberOfSections) return {};
    std::vector<IMAGE_SECTION_HEADER> sections(image.FileHeader.NumberOfSections);
    const auto sectionAddress = base + dos.e_lfanew + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER)
        + image.FileHeader.SizeOfOptionalHeader;
    if (!ReadBytes(sectionAddress, sections.data(), sections.size() * sizeof(IMAGE_SECTION_HEADER))) return {};
    const auto inSection = [&](uint32_t rva, size_t size, DWORD required, DWORD forbidden) {
        return std::ranges::count_if(sections, [&](const auto& section) {
            return (section.Characteristics & required) == required && !(section.Characteristics & forbidden)
                && rva >= section.VirtualAddress && size <= section.Misc.VirtualSize
                && rva - section.VirtualAddress <= section.Misc.VirtualSize - size;
        }) == 1;
    };
    for (const auto& section : sections) {
        if (std::memcmp(section.Name, ".text\0\0", 8) != 0) continue;
        const auto size = section.Misc.VirtualSize;
        if (!size || size > 64 * 1024 * 1024 || section.VirtualAddress > image.OptionalHeader.SizeOfImage
            || size > image.OptionalHeader.SizeOfImage - section.VirtualAddress
            || !inSection(section.VirtualAddress, size, IMAGE_SCN_MEM_EXECUTE, IMAGE_SCN_MEM_WRITE)) return {};
        std::vector<uint8_t> code(size);
        if (!ReadBytes(base + section.VirtualAddress, code.data(), code.size())) return {};
        // MinHook has patched the entry in memory; scan a copy with its saved original bytes.
        if (resident) {
            const auto info = resident->hookInfo();
            if (info.target >= base + section.VirtualAddress) {
                const auto offset = info.target - base - section.VirtualAddress;
                if (offset <= code.size() && sizeof(info.original) <= code.size() - offset)
                    std::memcpy(code.data() + offset, info.original, sizeof(info.original));
            }
        }
        if (npcResident) {
            const auto info = npcResident->npcInfo();
            if (info.target >= base + section.VirtualAddress) {
                const auto offset = info.target - base - section.VirtualAddress;
                if (offset <= code.size() && sizeof(info.original) <= code.size() - offset)
                    std::memcpy(code.data() + offset, info.original, sizeof(info.original));
            }
        }
        const auto resolved = client::Resolve(code, section.VirtualAddress);
        if (!resolved) return {};
        layout = *resolved;
        npcFormat = layout.npcFormat ? reinterpret_cast<void*>(base + layout.npcFormat) : nullptr;
        if (layout.tlsIndex && inSection(layout.tlsIndex, sizeof(uint32_t), IMAGE_SCN_MEM_WRITE, IMAGE_SCN_MEM_EXECUTE)
            && inSection(layout.contextVtable, sizeof(uintptr_t), IMAGE_SCN_MEM_READ, IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE)
            && inSection(layout.tabVtable, sizeof(uintptr_t), IMAGE_SCN_MEM_READ, IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE))
            tabProfileBase = base;
        if (tabProfileBase && layout.executeCommand)
            executeChatCommand = reinterpret_cast<bridge::ExecuteChatCommand>(base + layout.executeCommand);
        if (tabProfileBase && inSection(layout.contextVtable, 0xf0 + sizeof(uintptr_t), IMAGE_SCN_MEM_READ,
            IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE)) {
            const auto table = base + layout.contextVtable;
            const auto codeStart = base + section.VirtualAddress;
            uintptr_t find = 0, send = 0, body = 0;
            if (Read(table + 0xf0, find) && Read(table + 0x58, send) && Read(table + 0x60, body)
                && find >= codeStart && send >= codeStart && body >= codeStart
                && client::VerifyChannelSend(code, find - codeStart, send - codeStart, body - codeStart)) {
                findChatChannel = reinterpret_cast<bridge::FindChatChannel>(find);
                sendChatChannel = reinterpret_cast<bridge::SendChatChannel>(send);
            }
        }
        if (mapBridge && tabProfileBase && layout.tlsIndex == 0x281e600 && client::VerifyMapActions(code, section.VirtualAddress,
            image.FileHeader.TimeDateStamp, image.OptionalHeader.SizeOfImage)) {
            findMapPoint = reinterpret_cast<bridge::FindMapPoint>(base + client::kFindMapPoint);
            dispatchMapEvent = reinterpret_cast<bridge::DispatchMapEvent>(base + client::kDispatchMapEvent);
        }
        return {reinterpret_cast<void*>(base + layout.append), reinterpret_cast<DecodeText>(base + layout.decode)};
    }
    return {};
}
}

namespace {
uintptr_t CurrentChatContext()
{
    if (!capture || !tabProfileBase) return 0;
    uintptr_t context = 0;
#ifdef CHAT_TRANSLATOR_TEST
    if (fixtureChatContext) context = fixtureChatContext();
#endif
    if (!context) {
        const auto teb = static_cast<uintptr_t>(__readgsqword(0x30));
        context = TlsChatContext(teb);
        if (!context) context = TlsChatContext(resident->threadTeb());
    }
    return IsChatContext(context) ? context : 0;
}
}

std::array<std::string, 6> ReadGameGuildIds()
{
    std::array<std::string, 6> result{};
    const auto context = CurrentChatContext();
    TabArray buffers{};
    if (!context || !Read(context + 0x90, buffers) || !buffers.data
        || !buffers.count || buffers.count > 64 || buffers.capacity > 64 || buffers.count > buffers.capacity) return {};
    // Validate the guild channel getter before using its two member offsets.
    constexpr std::array<uint8_t, 7> guildGetter{0x8b, 0x81, 0x50, 0x19, 0, 0, 0xc3};
    for (size_t i = 0; i < buffers.count; ++i) {
        uintptr_t buffer = 0, vtable = 0, getter = 0, address = 0, text = 0;
        std::array<uint8_t, 7> code{};
        uint32_t channel = 0;
        std::array<wchar_t, 43> value{};
        if (!Read(buffers.data + i * sizeof(uintptr_t), buffer) || !Read(buffer, vtable)
            || !Read(vtable + 0x28, getter) || !Read(getter, code) || code != guildGetter
            || !Read(buffer + 0x1950, channel) || channel < 18 || channel > 23
            || !Read(buffer + 0x1938, address) || !Read(address + 0x10, text) || !Read(text, value)) continue;
        const std::wstring_view raw(value.data(), value.size() - 1);
        if (value.back() || (raw[0] != L'4' && raw[0] != L'5') || raw.substr(1, 5) != L"$grp:") continue;
        const auto id = raw.substr(6);
        bool valid = true;
        for (size_t j = 0; j < id.size(); ++j) {
            if (j == 8 || j == 13 || j == 18 || j == 23) valid &= id[j] == L'-';
            else valid &= (id[j] >= L'0' && id[j] <= L'9') || (id[j] >= L'A' && id[j] <= L'F') || (id[j] >= L'a' && id[j] <= L'f');
        }
        uintptr_t currentAddress = 0, currentText = 0;
        if (valid && Read(buffer + 0x1938, currentAddress) && currentAddress == address
            && Read(address + 0x10, currentText) && currentText == text) result[channel - 18] = Utf8(id);
    }
    TabArray current{};
    return IsChatContext(context) && Read(context + 0x90, current) && current == buffers ? result : std::array<std::string, 6>{};
}

const imebridge::Api* LoadGameIme(const std::filesystem::path& directory)
{
    const auto module = LoadResident(directory, L"CoSChatInput-v3.dll");
    const auto get = module ? reinterpret_cast<imebridge::GetApi>(GetProcAddress(module, "GetChatImeBridge")) : nullptr;
    const auto api = get ? get() : nullptr;
    return api && api->version == 3 ? api : nullptr;
}

GameTabs ReadGameTabs()
{
    const auto context = CurrentChatContext();
    if (!context) return {};
    TabArray array{};
    uintptr_t selected = 0;
    if (!Read(context + kTabsOffset, array) || !array.data || !array.count
        || array.count > kMaxTabs || array.count > array.capacity || !Read(context + kSelectedTabOffset, selected)) return {};

    GameTabs result;
    result.tabs.reserve(array.count);
    std::array<uintptr_t, kMaxTabs> entries{};
    for (size_t index = 0; index < array.count; ++index) {
        NativeTab tab{};
        if (!Read(array.data + index * sizeof(uintptr_t), entries[index]) || !Read(entries[index], tab)
            || tab.vtable != tabProfileBase + layout.tabVtable || !tab.id || !tab.name
            || !tab.nameLength || tab.nameLength > kTabNameSize || std::ranges::find(result.tabs, tab.id, &GameTab::id) != result.tabs.end())
            return {};
        std::array<wchar_t, kTabNameSize> name{};
        if (!ReadBytes(tab.name, name.data(), tab.nameLength * sizeof(wchar_t))) return {};
        if (wcsnlen_s(name.data(), tab.nameLength) != tab.nameLength - 1) return {};
        auto title = Utf8({name.data(), tab.nameLength - 1});
        if (tab.nameLength > 1 && title.empty()) return {};
        result.tabs.push_back({tab.id, std::move(title), tab.channels});
        if (entries[index] == selected) result.selectedId = tab.id;
    }
    // The game can edit the list while the Nexus render callback is reading it.
    TabArray current{};
    if (!IsChatContext(context) || !Read(context + kTabsOffset, current) || current != array) return {};
    for (size_t index = 0; index < array.count; ++index) {
        uintptr_t currentTab = 0;
        if (!Read(array.data + index * sizeof(uintptr_t), currentTab) || currentTab != entries[index]) return {};
    }
    return result;
}

std::optional<Channel> ReadGameChannel(uint32_t channel)
{
    if (bridge::IsNpcChannel(channel)) return Channel::Npc;
    switch (channel) {
    case bridge::kSystemChannel:
    case bridge::kSystemChannel | bridge::kLegacySystemFlag: return Channel::System;
    case 16: case 17: case 18: case 19: case 20: case 21: case 22: case 23: return Channel::Guild;
    case 35: return Channel::Local;
    case 36: return Channel::Map;
    case 37: case 39: return Channel::Party;
    case 38: return Channel::Squad;
    case 40: return Channel::Team;
    case 42: return Channel::Whisper;
    default: return {};
    }
}

std::optional<Incoming> ReadDecodedChat(Channel channel, FILETIME time, std::wstring_view decoded)
{
    if (decoded.empty() || decoded.size() > kTextLimit || decoded.find(L'\0') != std::wstring_view::npos) return {};
    const auto plain = StripMarkup(decoded);
    auto line = Trim(plain);
    if (channel == Channel::Npc || channel == Channel::System) line = WithoutClockPrefix(line);
    size_t headingStart = 0;
    if (line.starts_with(L"[")) {
        const auto close = line.find(L']');
        if (close != std::wstring_view::npos) headingStart = close + 1;
    }
    const auto separator = line.find_first_of(L":：", headingStart);
    if (channel != Channel::System && separator != std::wstring_view::npos && separator > 0 && separator <= 256) {
        const auto heading = Trim(line.substr(0, separator));
        const auto body = Trim(line.substr(separator + 1));
        auto player = ReadPlayerHeading(heading);
        const auto readable = player ? std::wstring_view(player->display) : heading;
        auto sender = readable.size() <= 80 ? Utf8(readable) : std::string{};
        const bool playerHeading = player || (heading.find(L"[&") == std::wstring_view::npos
            && (channel != Channel::Guild || decoded.find(L"<a") != std::wstring_view::npos));
        const auto text = Utf8(body);
        auto normalized = CopyText(text.c_str(), 4096);
        // A full-width separator may be adjacent to the first character of the body.
        if (playerHeading && !sender.empty() && !normalized.empty()
            && (player || channel == Channel::Npc || line[separator] == L'：' || body.data() != line.data() + separator + 1)) {
            Incoming result{channel, time, std::move(sender), std::move(normalized), true};
            if (channel != Channel::Npc && channel != Channel::All) {
                auto name = player ? std::move(player->name) : result.sender;
                if (ValidWhisperRecipient(Wide(name))) result.recipient = std::move(name);
            }
            return result;
        }
    }
    const auto text = Utf8(line);
    auto normalized = CopyText(text.c_str(), 4096);
    if (normalized.empty()) return {};
    return Incoming{channel, time, {}, std::move(normalized), channel == Channel::Npc || channel == Channel::System};
}

namespace {
std::wstring NormalizeOutgoingText(std::string_view text)
{
    auto body = Wide(text);
    if (body.find(L'\0') != std::wstring::npos) return {};
    for (auto& ch : body) {
        if (ch < L' ' || ch == 0x7f || ch == 0x2028 || ch == 0x2029) ch = L' ';
    }
    return std::wstring(Trim(body));
}
}

std::string BuildWhisperCommand(std::string_view recipient, std::string_view text)
{
    const auto name = Wide(recipient);
    const auto target = Trim(name);
    const auto message = NormalizeOutgoingText(text);
    if (!ValidWhisperRecipient(target) || message.empty()) return {};
    std::wstring command(bridge::kWhisperPrefix);
    command += target;
    command += L", ";
    command += message;
    // The game limits a chat line to 199 characters, including the command in the input box.
    return command.size() <= bridge::kChatLineLimit ? Utf8(command) : std::string{};
}

std::string BuildChannelMessage(std::string_view text)
{
    const auto message = NormalizeOutgoingText(text);
    if (message.empty() || message.front() == L'/' || message.size() > bridge::kChatLineLimit) return {};
    return Utf8(message);
}

bool CanSendGameChat(uint32_t channel)
{
    if (!capture || !sendBridge || resident != npcResident || !sendBridge->ready(session)) return false;
    return channel == bridge::kWhisperChannel ? executeChatCommand != nullptr
        : bridge::IsSendChannel(channel) && sendBridge->version >= 2 && sendChatChannel && findChatChannel;
}

bool SendGameChat(HWND window, uint32_t channel, std::string_view text)
{
    if (!CanSendGameChat(channel) || ReadGameTabs().tabs.empty()) return false;
    if (bridge::IsGuildChannel(channel) && ReadGameGuildIds()[channel - 18].empty()) return false;
    const auto wide = Wide(text);
    if (channel == bridge::kWhisperChannel) return sendBridge->queue(session, window, executeChatCommand, wide.data(), wide.size());
    return sendBridge->queueChannel(session, window, channel, findChatChannel, sendChatChannel, wide.data(), wide.size());
}

bool CanSendGameEmote()
{
    return CanSendGameChat(bridge::kSayChannel) && sendBridge->version >= 5 && sendBridge->queueSayEmote;
}

bool SendGameEmote(HWND window, size_t index)
{
    return CanSendGameEmote() && !ReadGameTabs().tabs.empty()
        && sendBridge->queueSayEmote(session, window, findChatChannel, sendChatChannel, index);
}

bridge::SendStatus TakeGameSendStatus()
{
    return sendBridge ? sendBridge->take(session) : bridge::SendStatus::Unavailable;
}

bool CanLocateGameMapPoint()
{
    return capture && mapBridge && findMapPoint && dispatchMapEvent && mapBridge->ready(npcSession);
}

bool LocateGameMapPoint(HWND window, uint32_t id)
{
    return CanLocateGameMapPoint() && mapBridge->queue(npcSession, window, id, findMapPoint, dispatchMapEvent);
}

bridge::SendStatus TakeGameMapStatus()
{
    return mapBridge ? mapBridge->take(npcSession) : bridge::SendStatus::Unavailable;
}

CaptureStatus StartGameChat(AddonAPI_t& nexus, ChatReceiver receiver, const std::filesystem::path& directory)
{
    npcResident = LoadBridge(directory);
    resident = npcResident;
    // An ABI 1 detour can be in flight during an upgrade; keep it and its trampoline for player chat.
    const auto legacyPath = std::filesystem::absolute(directory / L"CoSChatCapture-v1.dll");
    if (const auto legacy = GetModuleHandleW(legacyPath.c_str())) {
        const auto get = reinterpret_cast<bridge::GetApi>(GetProcAddress(legacy, "GetChatCaptureBridge"));
        if (const auto api = get ? get() : nullptr; api && api->version == 1) resident = api;
    }
    if (!resident || !(session = resident->open())) return CaptureStatus::HookUnavailable;
    if (npcResident) npcSession = resident == npcResident ? session : npcResident->open();
    receive = receiver;
    const auto [function, decoder] = ClientFunctions();
    if (!function || !decoder) return CaptureStatus::UnsupportedClient;
    if (!resident->attach(session, &nexus, function, reinterpret_cast<void*>(decoder),
        layout.tlsIndex && tabProfileBase ? tabProfileBase + layout.tlsIndex : 0, tabProfileBase + layout.contextVtable)) return CaptureStatus::HookUnavailable;
    if (!npcResident || !npcFormat || !npcResident->attachNpc(npcSession, &nexus, npcFormat, reinterpret_cast<void*>(decoder))) {
        if (nexus.Log) nexus.Log(LOGL_WARNING, "Chat Translator", "NPC chat capture is unavailable for this client.");
    }
    capture = true;
    return CaptureStatus::Ready;
}

void PumpGameChat()
{
    if (!resident || !session || !receive) return;
    std::optional<std::array<std::string, 6>> guilds;
    bridge::Row row{};
    const auto deliver = [&](const bridge::Api* source, uint64_t epoch) {
      for (size_t i = 0; source && epoch && i < 128 && source->pop(epoch, &row); ++i) {
        if (!row.length || row.length > bridge::kTextLimit) continue;
        if (const auto channel = ReadGameChannel(row.channel)) {
            if (auto message = ReadDecodedChat(*channel, row.time, {row.text, row.length})) {
                message->nativeChannel = row.channel & ~bridge::kLegacySystemFlag;
                if (row.channel >= 18 && row.channel <= 23) {
                    if (!guilds) guilds = ReadGameGuildIds();
                    message->guildId = (*guilds)[row.channel - 18];
                }
                receive(std::move(*message));
            }
        }
      }
    };
    deliver(resident, session);
    if (npcResident != resident) deliver(npcResident, npcSession);
}

INPUTBINDS_PROCESS GameChatInput(bool screenshot)
{
    return resident && session ? screenshot ? resident->screenshotInput : resident->input : nullptr;
}
uint32_t TakeGameChatInputs() { return resident && session ? resident->takeInputs(session) : 0; }

void StopGameChat(AddonAPI_t&)
{
    capture = false;
    if (npcResident && npcSession && npcResident != resident) npcResident->close(npcSession);
    if (resident && session) resident->close(session);
    session = 0;
    receive = nullptr;
    resident = nullptr;
    npcResident = nullptr;
    sendBridge = nullptr;
    mapBridge = nullptr;
    findMapPoint = nullptr;
    dispatchMapEvent = nullptr;
    executeChatCommand = nullptr;
    findChatChannel = nullptr;
    sendChatChannel = nullptr;
    npcSession = 0;
    npcFormat = nullptr;
    tabProfileBase = 0;
}
}
