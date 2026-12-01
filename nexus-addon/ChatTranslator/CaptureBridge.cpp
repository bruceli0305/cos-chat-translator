#include "CaptureBridge.h"
#include "Emotes.h"
#include <array>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cmath>
#include <intrin.h>
#include <mutex>
#include <utility>

namespace {
using namespace chat;
using Append = void (*)(uintptr_t, const void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
using DecodeResult = void (*)(void*, const wchar_t*);
using Decode = void (*)(const wchar_t*, DecodeResult, void*);
std::mutex mutex;
std::atomic_uint64_t session = 0;
uint64_t nextSession = 0;
uintptr_t nextToken = 0;
Append original = nullptr;
Decode decoder = nullptr;
bridge::HookInfo hook{};
using NpcFormat = const wchar_t* (*)(uintptr_t);
NpcFormat originalNpc = nullptr;
bridge::HookInfo npcHook{};
struct NpcRowId {
    uint32_t channel = 0;
    uint64_t serial = 0;
    bool operator==(const NpcRowId&) const = default;
};
std::array<NpcRowId, 128> npcSeen{};
size_t npcSeenNext = 0;
std::atomic_uintptr_t threadTeb = 0;
uint32_t inputs = 0;
uintptr_t tlsIndexAddress = 0, contextVtable = 0;
bool wndProcRegistered = false;
std::atomic_uint sendMessage = 0;
WPARAM nextSendToken = 0;
struct SendRequest {
    WPARAM token = 0;
    HWND window = nullptr;
    uint32_t channel = 0;
    bridge::ExecuteChatCommand execute = nullptr;
    bridge::FindChatChannel find = nullptr;
    bridge::SendChatChannel send = nullptr;
    ULONGLONG expires = 0;
    std::array<wchar_t, bridge::kChatLineLimit + 1> text{};
};
SendRequest queuedSend;
bridge::SendStatus sendStatus = bridge::SendStatus::Idle;
std::atomic_uint mapMessage = 0;
struct MapRequest {
    WPARAM token = 0;
    HWND window = nullptr;
    uint32_t pointId = 0;
    bridge::FindMapPoint find = nullptr;
    bridge::DispatchMapEvent dispatch = nullptr;
    ULONGLONG expires = 0;
};
MapRequest queuedMap;
bridge::SendStatus mapStatus = bridge::SendStatus::Idle;
struct Pending {
    uintptr_t token = 0;
    uint32_t channel = 0;
    FILETIME time{};
    ULONGLONG deadline = 0;
};
std::array<Pending, 64> pending{};
std::array<bridge::Row, 128> rows{};
size_t head = 0, count = 0;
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

size_t CopyDecoded(const wchar_t* decoded, wchar_t* buffer) noexcept
{
    __try {
        const size_t length = wcsnlen_s(decoded, bridge::kTextLimit + 1);
        if (!length || length > bridge::kTextLimit) return 0;
        std::memcpy(buffer, decoded, length * sizeof(wchar_t));
        return length;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return 0;
    }
}


bool PlayerChannel(uint32_t channel)
{
    return (channel >= 16 && channel <= 23) || (channel >= 35 && channel <= 40) || channel == 42;
}

void OnDecoded(void* context, const wchar_t* decoded) noexcept
{
    if (!session) return;
    const std::lock_guard lock(mutex);
    const auto token = reinterpret_cast<uintptr_t>(context);
    auto& request = pending[token % pending.size()];
    if (!session || !token || request.token != token) return;
    const auto result = std::exchange(request, {});
    if (!decoded || GetTickCount64() > result.deadline) return;
    bridge::Row row{};
    row.length = static_cast<uint32_t>(CopyDecoded(decoded, row.text));
    if (!row.length) return;
    row.channel = result.channel;
    row.time = result.time;
    if (count == rows.size()) { head = (head + 1) % rows.size(); --count; }
    rows[(head + count++) % rows.size()] = row;
}

void QueueDecode(uint64_t epoch, uint32_t channel, const wchar_t* coded, uint64_t npcSerial = 0)
{
    uintptr_t token = 0;
    Decode decode = nullptr;
    {
        const std::lock_guard lock(mutex);
        const NpcRowId identity{channel, npcSerial};
        if (session != epoch || (npcSerial && std::ranges::find(npcSeen, identity) != npcSeen.end())) return;
        token = ++nextToken;
        auto& request = pending[token % pending.size()];
        const auto now = GetTickCount64();
        if (!token || (request.token && request.deadline >= now)) return;
        FILETIME time{};
        GetSystemTimeAsFileTime(&time);
        request = {token, channel, time, now + 10000};
        if (npcSerial) npcSeen[npcSeenNext++ % npcSeen.size()] = identity;
        decode = decoder;
    }
    decode(coded, OnDecoded, reinterpret_cast<void*>(token));
}

void Capture(uint64_t epoch, uintptr_t object, uint32_t slot, uint32_t displayType)
{
    uint32_t after = 0;
    struct Entry { uint32_t channel, display; uint64_t serial; uintptr_t coded; uint32_t length; } row{};
    if (!Read(object + 0x1924, after) || after != slot + 1
        || !Read(object + 0x20 + (slot % 100) * 0x40, row)
        || !row.serial || row.display != displayType || row.length < 2 || row.length > bridge::kTextLimit
        || !row.coded || row.coded % alignof(wchar_t)) return;
    const bool npc = bridge::IsNpcChannel(row.channel) && row.display == 13;
    if (!npc && !PlayerChannel(row.channel)) return;
    std::array<wchar_t, bridge::kTextLimit> coded{};
    if (!ReadBytes(row.coded, coded.data(), row.length * sizeof(wchar_t)) || coded[row.length - 1]
        || !(coded.front() & 0x7f00) || wcsnlen_s(coded.data(), row.length) != row.length - 1) return;
    QueueDecode(epoch, row.channel, coded.data(), npc ? row.serial : 0);
}

void OnAppend(uintptr_t object, const void* message, uint32_t displayType, uint32_t flags,
    uint32_t a5, uint32_t a6, uint32_t a7, uint32_t a8)
{
    const uint64_t epoch = session;
    uint32_t slot = 0;
    const bool watched = epoch && object && Read(object + 0x1924, slot);
    original(object, message, displayType, flags, a5, a6, a7, a8);
    if (!watched || session != epoch) return;
    try {
        threadTeb = static_cast<uintptr_t>(__readgsqword(0x30));
        Capture(epoch, object, slot, displayType);
    } catch (...) {
        // Exceptions cannot cross the game callback boundary.
    }
}

uint64_t Open()
{
    const std::lock_guard lock(mutex);
    if (session || nextSession == UINT64_MAX) return 0;
    pending = {};
    npcSeen = {};
    npcSeenNext = 0;
    head = count = inputs = 0;
    threadTeb = 0;
    session = ++nextSession;
    return session;
}

uintptr_t GetGameRoot(uintptr_t teb)
{
    uint32_t index = 0;
    uintptr_t vector = 0, storage = 0, root = 0;
    const bool valid = tlsIndexAddress && Read(tlsIndexAddress, index) && index < 64
        && Read(teb + 0x58, vector) && Read(vector + index * sizeof(uintptr_t), storage)
        && Read(storage + 0x10, root);
    return valid ? root : 0;
}

uintptr_t GetChatContext(uintptr_t teb)
{
    const auto root = GetGameRoot(teb);
    uintptr_t context = 0, vtable = 0;
    const bool valid = root && Read(root + 0xa0, context) && Read(context, vtable) && vtable == contextVtable;
    return valid ? context : 0;
}

bool IsGameWindowActive(HWND window)
{
#ifdef CHAT_TRANSLATOR_TEST
    // The test host runs on a desktop that need not own the foreground.
    return IsWindowVisible(window) != FALSE;
#else
    return GetForegroundWindow() == window;
#endif
}

bridge::SendStatus LocateMapPoint(const MapRequest& request)
{
    uint32_t inCurrentMapRegion = 0;
    const auto point = request.find(request.pointId, &inCurrentMapRegion);
    struct MapFocus {
        uint32_t enabled = 1;
        uint32_t reserved = 0;
        uintptr_t targetRegion = 0; // Keep the active world-map region.
        float x = 0, y = 0;
        uint32_t mode = 2;
        uint32_t immediate = 1;
    } focus;
    static_assert(offsetof(MapFocus, x) == 16 && sizeof(MapFocus) == 32);
    if (!point || inCurrentMapRegion != 1 || !Read(point + 0x4c, focus.x) || !Read(point + 0x50, focus.y)
        || !std::isfinite(focus.x) || !std::isfinite(focus.y)) return bridge::SendStatus::Rejected;
    const uint32_t open = 1;
    request.dispatch(0x1000001b, &open, nullptr);
    request.dispatch(0x1000001c, &focus, nullptr);
    return bridge::SendStatus::Submitted;
}

UINT ObserveThread(HWND window, UINT message, WPARAM token, LPARAM)
{
    if (message && message == mapMessage) {
        MapRequest request;
        uint64_t epoch;
        bool ready;
        {
            const std::lock_guard lock(mutex);
            if (!session || !token || queuedMap.token != token || queuedMap.window != window) return 0;
            request = std::exchange(queuedMap, {});
            epoch = session;
            ready = GetTickCount64() <= request.expires && IsGameWindowActive(window)
                && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId();
#ifndef CHAT_TRANSLATOR_TEST
            const auto teb = static_cast<uintptr_t>(__readgsqword(0x30));
            const auto root = ready ? GetGameRoot(teb) : 0;
            uintptr_t mapContext = 0, table = 0;
            // This offset is guarded by the game build and world-map accessor signature.
            ready = root && GetChatContext(teb) && Read(root + 0x1b0, mapContext) && Read(mapContext, table) && table;
#endif
        }
        const auto status = ready ? LocateMapPoint(request) : bridge::SendStatus::Unavailable;
        const std::lock_guard lock(mutex);
        if (session == epoch) mapStatus = status;
        return 0;
    }
    if (message && message == sendMessage) {
        SendRequest request;
        uint64_t epoch;
        bool ready;
        uintptr_t context;
        {
            const std::lock_guard lock(mutex);
            if (!session || !token || queuedSend.token != token || queuedSend.window != window) return 0;
            request = std::exchange(queuedSend, {});
            epoch = session;
            ready = GetTickCount64() <= request.expires && IsGameWindowActive(window)
                && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId();
#ifdef CHAT_TRANSLATOR_TEST
            context = 0;
#else
            context = ready ? GetChatContext(static_cast<uintptr_t>(__readgsqword(0x30))) : 0;
            ready = context != 0;
#endif
        }
        // The game may synchronously deliver a chat row while handling the command.
        auto status = bridge::SendStatus::Unavailable;
        if (ready && request.execute) {
            status = request.execute(request.text.data()) ? bridge::SendStatus::Submitted : bridge::SendStatus::Rejected;
        } else if (ready) {
            if (request.find(context, request.channel)) {
                request.send(context, request.channel, request.text.data());
                status = bridge::SendStatus::Submitted;
            } else {
                status = bridge::SendStatus::Rejected;
            }
        }
        const std::lock_guard lock(mutex);
        if (session == epoch) sendStatus = status;
        return 0;
    }
    if (session && (message == WM_SETFOCUS || message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_KEYUP)) {
        const auto teb = static_cast<uintptr_t>(__readgsqword(0x30));
        const std::lock_guard lock(mutex);
        if (session && GetChatContext(teb)) threadTeb = teb;
    }
    return message;
}

bool CanSend(uint64_t epoch)
{
    const std::lock_guard lock(mutex);
    return epoch && session == epoch && sendMessage && wndProcRegistered;
}

bool QueueSend(uint64_t epoch, SendRequest request, const wchar_t* text, size_t length)
{
    const std::lock_guard lock(mutex);
    DWORD process = 0;
    const auto window = request.window;
    if (!epoch || session != epoch || !sendMessage || !wndProcRegistered || sendStatus == bridge::SendStatus::Pending
        || !window || !IsGameWindowActive(window) || !GetWindowThreadProcessId(window, &process)
        || process != GetCurrentProcessId() || !text || !length || length > bridge::kChatLineLimit) return false;
    const std::wstring_view body(text, length);
    if (body.find_first_of(std::wstring_view(L"\0\r\n", 3)) != std::wstring_view::npos
        || nextSendToken == UINTPTR_MAX) return false;
    request.token = ++nextSendToken;
    request.expires = GetTickCount64() + 1000;
    std::copy(body.begin(), body.end(), request.text.begin());
    if (!PostMessageW(window, sendMessage, request.token, 0)) return false;
    queuedSend = request;
    sendStatus = bridge::SendStatus::Pending;
    return true;
}

bool QueueWhisper(uint64_t epoch, HWND window, bridge::ExecuteChatCommand execute, const wchar_t* text, size_t length)
{
    if (!execute || !text || length > bridge::kChatLineLimit
        || !std::wstring_view(text, length).starts_with(bridge::kWhisperPrefix)) return false;
    return QueueSend(epoch, {.window = window, .execute = execute}, text, length);
}

bool QueueChannel(uint64_t epoch, HWND window, uint32_t channel, bridge::FindChatChannel find,
    bridge::SendChatChannel send, const wchar_t* text, size_t length)
{
    if (!bridge::IsSendChannel(channel) || !find || !send || !text || !length || text[0] == L'/') return false;
    return QueueSend(epoch, {.window = window, .channel = channel, .find = find, .send = send}, text, length);
}

bool QueueEmote(uint64_t epoch, HWND window, bridge::ExecuteChatCommand execute, size_t index)
{
    if (!execute || index >= std::size(chat::kEmotes)) return false;
    const std::wstring_view command = chat::kEmotes[index].command;
    return QueueSend(epoch, {.window = window, .execute = execute}, command.data(), command.size());
}

bool QueueOriginalEmote(uint64_t epoch, HWND window, bridge::ExecuteChatCommand execute, size_t index)
{
    return index < kOriginalEmoteCount && QueueEmote(epoch, window, execute, index);
}

bool QueueSayEmote(uint64_t epoch, HWND window, bridge::FindChatChannel find, bridge::SendChatChannel send, size_t index)
{
    if (!find || !send || index >= std::size(kEmotes)) return false;
    const std::wstring_view command = kEmotes[index].command;
    return QueueSend(epoch, {.window = window, .channel = bridge::kSayChannel, .find = find, .send = send},
        command.data(), command.size());
}

bridge::SendStatus TakeSendStatus(uint64_t epoch)
{
    const std::lock_guard lock(mutex);
    if (!epoch || session != epoch) return bridge::SendStatus::Unavailable;
    if (queuedSend.token && GetTickCount64() > queuedSend.expires) {
        queuedSend = {};
        sendStatus = bridge::SendStatus::Unavailable;
    }
    if (sendStatus == bridge::SendStatus::Pending) return sendStatus;
    return std::exchange(sendStatus, bridge::SendStatus::Idle);
}

bool CanLocateMapPoint(uint64_t epoch)
{
    const std::lock_guard lock(mutex);
    return epoch && session == epoch && mapMessage && wndProcRegistered;
}

bool QueueMapPoint(uint64_t epoch, HWND window, uint32_t pointId, bridge::FindMapPoint find, bridge::DispatchMapEvent dispatch)
{
    const std::lock_guard lock(mutex);
    DWORD process = 0;
    if (!epoch || session != epoch || !mapMessage || !wndProcRegistered || mapStatus == bridge::SendStatus::Pending
        || !window || !IsGameWindowActive(window) || !GetWindowThreadProcessId(window, &process)
        || process != GetCurrentProcessId() || !find || !dispatch || !pointId || pointId > 0xffffff
        || nextSendToken == UINTPTR_MAX) return false;
    MapRequest request{++nextSendToken, window, pointId, find, dispatch, GetTickCount64() + 1000};
    if (!PostMessageW(window, mapMessage, request.token, 0)) return false;
    queuedMap = request;
    mapStatus = bridge::SendStatus::Pending;
    return true;
}

bridge::SendStatus TakeMapStatus(uint64_t epoch)
{
    const std::lock_guard lock(mutex);
    if (!epoch || session != epoch) return bridge::SendStatus::Unavailable;
    if (queuedMap.token && GetTickCount64() > queuedMap.expires) {
        queuedMap = {};
        mapStatus = bridge::SendStatus::Unavailable;
    }
    return mapStatus == bridge::SendStatus::Pending ? bridge::SendStatus::Pending
        : std::exchange(mapStatus, bridge::SendStatus::Idle);
}

bool Attach(uint64_t epoch, AddonAPI_t* api, void* target, void* decode, uintptr_t tlsIndex, uintptr_t vtable)
{
    const std::lock_guard lock(mutex);
    if (!epoch || session != epoch || !target || !decode) return false;
    tlsIndexAddress = tlsIndex;
    contextVtable = vtable;
    if (!wndProcRegistered && api && api->WndProc_Register && api->WndProc_Deregister) {
        api->WndProc_Register(ObserveThread);
        wndProcRegistered = true;
    }
    if (hook.target) return hook.target == reinterpret_cast<uintptr_t>(target)
        && decoder == reinterpret_cast<Decode>(decode);
    if (!api || !api->MinHook_Create || !api->MinHook_Enable || !api->MinHook_Remove) return false;
    bridge::HookInfo candidate{reinterpret_cast<uintptr_t>(target)};
    if (!ReadBytes(candidate.target, candidate.original, sizeof(candidate.original))) return false;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(OnDecoded), &module)) return false;
    void* trampoline = nullptr;
    if (api->MinHook_Create(target, reinterpret_cast<void*>(OnAppend), &trampoline) != MH_OK) return false;
    if (!trampoline) { api->MinHook_Remove(target); return false; }
    original = reinterpret_cast<Append>(trampoline);
    decoder = reinterpret_cast<Decode>(decode);
    if (api->MinHook_Enable(target) != MH_OK) {
        api->MinHook_Remove(target);
        original = nullptr;
        decoder = nullptr;
        return false;
    }
    hook = candidate;
    return true;
}

void Close(uint64_t epoch)
{
    const std::lock_guard lock(mutex);
    if (epoch != session) return;
    session = 0;
    pending = {};
    rows = {};
    queuedSend = {};
    sendStatus = bridge::SendStatus::Idle;
    queuedMap = {};
    mapStatus = bridge::SendStatus::Idle;
    head = count = inputs = 0;
    // The resident detour keeps its trampoline. In-flight calls never return into the main DLL.
}

const wchar_t* OnNpcFormat(uintptr_t object)
{
    const uint64_t epoch = session;
    struct Entry { uint32_t channel, display; uint64_t serial; uintptr_t coded; uint32_t length; } row{};
    const bool watched = epoch && Read(object, row) && row.serial
        && (bridge::IsNpcChannel(row.channel) || row.channel == bridge::kSystemChannel);
    const auto result = originalNpc(object);
    if (!watched || session != epoch) return result;
    try {
        std::array<wchar_t, bridge::kTextLimit + 1> coded{};
        const auto length = CopyDecoded(result, coded.data());
        if (!length || !(coded.front() & 0x7f00)) return result;
        QueueDecode(epoch, row.channel, coded.data(), row.serial);
    } catch (...) {
        // A formatter may be called repeatedly while the game lays out a chat row.
    }
    return result;
}

bool AttachNpc(uint64_t epoch, AddonAPI_t* api, void* target, void* decode)
{
    const std::lock_guard lock(mutex);
    if (!epoch || session != epoch || !target || !decode) return false;
    if (npcHook.target) return npcHook.target == reinterpret_cast<uintptr_t>(target);
    if (!api || !api->MinHook_Create || !api->MinHook_Enable || !api->MinHook_Remove) return false;
    bridge::HookInfo candidate{reinterpret_cast<uintptr_t>(target)};
    if (!ReadBytes(candidate.target, candidate.original, sizeof(candidate.original))) return false;
    void* trampoline = nullptr;
    if (api->MinHook_Create(target, reinterpret_cast<void*>(OnNpcFormat), &trampoline) != MH_OK) return false;
    if (!trampoline) { api->MinHook_Remove(target); return false; }
    originalNpc = reinterpret_cast<NpcFormat>(trampoline);
    decoder = reinterpret_cast<Decode>(decode);
    if (api->MinHook_Enable(target) != MH_OK) { api->MinHook_Remove(target); originalNpc = nullptr; return false; }
    npcHook = candidate;
    return true;
}

bool Pop(uint64_t epoch, bridge::Row* row)
{
    const std::lock_guard lock(mutex);
    if (!epoch || session != epoch || !count || !row) return false;
    *row = rows[head];
    rows[head] = {};
    head = (head + 1) % rows.size();
    --count;
    return true;
}

void Input(const char*, bool released)
{
    const std::lock_guard lock(mutex);
    if (session && !released) inputs |= 1;
}
void ScreenshotInput(const char*, bool released)
{
    const std::lock_guard lock(mutex);
    if (session && !released) inputs |= 2;
}
uint32_t TakeInputs(uint64_t epoch)
{
    const std::lock_guard lock(mutex);
    return epoch && session == epoch ? std::exchange(inputs, 0u) : 0;
}
bridge::HookInfo HookInfo() { const std::lock_guard lock(mutex); return hook; }
bridge::HookInfo NpcInfo() { const std::lock_guard lock(mutex); return npcHook; }
uintptr_t ThreadTeb() { return threadTeb; }
}

extern "C" __declspec(dllexport) const chat::bridge::Api* GetChatCaptureBridge()
{
    // Pin even without a chat hook: Nexus can invoke queued hotkeys after deregistration.
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(Input), &module)) return nullptr;
    static const chat::bridge::Api api{2, Open, Attach, Close, Pop, ThreadTeb, HookInfo, Input, ScreenshotInput, TakeInputs,
        AttachNpc, NpcInfo};
    return &api;
}

extern "C" __declspec(dllexport) const chat::bridge::SendApi* GetChatSendBridge()
{
    sendMessage = RegisterWindowMessageW(L"TyriaAtlas.ChatTranslator.Whisper.v1");
    static const chat::bridge::SendApi api{1, CanSend, QueueWhisper, TakeSendStatus, nullptr, nullptr, nullptr};
    return sendMessage ? &api : nullptr;
}

extern "C" __declspec(dllexport) const chat::bridge::MapApi* GetChatMapBridge()
{
    mapMessage = RegisterWindowMessageW(L"TyriaAtlas.ChatTranslator.LocateMap.v1");
    static const chat::bridge::MapApi api{1, CanLocateMapPoint, QueueMapPoint, TakeMapStatus};
    return mapMessage ? &api : nullptr;
}

extern "C" __declspec(dllexport) const chat::bridge::SendApi* GetChatSendBridgeV2()
{
    sendMessage = RegisterWindowMessageW(L"TyriaAtlas.ChatTranslator.Whisper.v1");
    static const chat::bridge::SendApi api{2, CanSend, QueueWhisper, TakeSendStatus, QueueChannel, nullptr, nullptr};
    return sendMessage ? &api : nullptr;
}

extern "C" __declspec(dllexport) const chat::bridge::SendApi* GetChatSendBridgeV3()
{
    sendMessage = RegisterWindowMessageW(L"TyriaAtlas.ChatTranslator.Whisper.v1");
    static const chat::bridge::SendApi api{3, CanSend, QueueWhisper, TakeSendStatus, QueueChannel, QueueOriginalEmote, nullptr};
    return sendMessage ? &api : nullptr;
}

extern "C" __declspec(dllexport) const chat::bridge::SendApi* GetChatSendBridgeV4()
{
    sendMessage = RegisterWindowMessageW(L"TyriaAtlas.ChatTranslator.Whisper.v1");
    static const chat::bridge::SendApi api{4, CanSend, QueueWhisper, TakeSendStatus, QueueChannel, QueueEmote, nullptr};
    return sendMessage ? &api : nullptr;
}

extern "C" __declspec(dllexport) const chat::bridge::SendApi* GetChatSendBridgeV5()
{
    sendMessage = RegisterWindowMessageW(L"TyriaAtlas.ChatTranslator.Whisper.v1");
    static const chat::bridge::SendApi api{5, CanSend, QueueWhisper, TakeSendStatus, QueueChannel, QueueEmote, QueueSayEmote};
    return sendMessage ? &api : nullptr;
}
