#include "Network.h"

#include <winhttp.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <objbase.h>
#include <utility>

#ifndef CHAT_TRANSLATOR_TEST_HOST
#include "NetworkHostHash.h"
#endif

namespace chat {
namespace {
constexpr DWORD kMaxRequest = 8 * 1024 * 1024;
constexpr DWORD kMaxReply = 256 * 1024;

struct RequestHeader {
    DWORD host, path, headers, body;
    DWORD port, secure, post, receiveTimeout, maxBody;

    bool Valid() const
    {
        return host > 0 && host <= 1024 && path > 0 && path <= 1024 && headers <= 2304 && body <= kMaxRequest
            && port > 0 && port <= 65535 && secure <= 1 && post <= 1 && receiveTimeout > 0 && receiveTimeout <= 60000
            && maxBody > 0 && maxBody <= kMaxReply && (post || (!headers && !body));
    }
    DWORD TimeBudget() const { return receiveTimeout + (post ? 7000u : 4000u); }
};

struct ReplyHeader {
    NetworkError error;
    DWORD nativeError, status;
    BOOL html;
    DWORD body;
};

struct HttpHandle {
    HINTERNET value = nullptr;
    ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
};

bool IsHtml(HINTERNET request)
{
    wchar_t contentType[128]{};
    DWORD bytes = sizeof(contentType);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
        contentType, &bytes, WINHTTP_NO_HEADER_INDEX)) return false;
    const std::wstring_view type(contentType);
    const auto mediaType = type.substr(0, type.find_first_of(L"; \t"));
    constexpr std::wstring_view html = L"text/html";
    return mediaType.size() == html.size() && _wcsnicmp(mediaType.data(), html.data(), html.size()) == 0;
}

HttpReply SendHttp(HINTERNET& session, const RequestHeader& parameters, const std::wstring& host,
    const std::wstring& path, std::wstring_view headers, std::string_view body, std::stop_token stop = {})
{
    if ((!parameters.secure && host != L"127.0.0.1") || host.find_first_of(L"\r\n") != std::wstring::npos
        || path.front() != L'/' || path.find_first_of(L"\r\n") != std::wstring::npos) return {NetworkError::Unavailable};
    const auto deadline = GetTickCount64() + parameters.TimeBudget();
    const auto winHttpError = [&](bool receiving = false) -> HttpReply {
        const DWORD code = GetLastError();
        if (stop.stop_requested()) return {NetworkError::Cancelled};
        return {receiving && code == ERROR_WINHTTP_TIMEOUT ? NetworkError::Timeout : NetworkError::WinHttp, code};
    };
    if (!session) session = WinHttpOpen(L"Tyria Atlas Chat Translator/0.5", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return winHttpError();
    const HttpHandle connection{WinHttpConnect(session, host.c_str(), static_cast<INTERNET_PORT>(parameters.port), 0)};
    if (!connection.value) return winHttpError();
    const HttpHandle request{WinHttpOpenRequest(connection.value, parameters.post ? L"POST" : L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, parameters.secure ? WINHTTP_FLAG_SECURE : 0)};
    if (!request.value) return winHttpError();
    const int setupTimeout = parameters.post ? 3000 : 1000;
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetTimeouts(request.value, setupTimeout, setupTimeout, setupTimeout, static_cast<int>(parameters.receiveTimeout))
        || !WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))) return winHttpError();
    if (stop.stop_requested()) return {NetworkError::Cancelled};
    if (!WinHttpSendRequest(request.value, headers.empty() ? nullptr : headers.data(), parameters.headers,
        parameters.body ? const_cast<char*>(body.data()) : nullptr, parameters.body, parameters.body, 0)) return winHttpError();
    if (stop.stop_requested()) return {NetworkError::Cancelled};
    if (!WinHttpReceiveResponse(request.value, nullptr)) return winHttpError(true);
    HttpReply reply;
    DWORD size = sizeof(reply.status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &reply.status, &size, WINHTTP_NO_HEADER_INDEX)) return winHttpError();
    if (reply.status != 200) return reply;
    if (parameters.post && IsHtml(request.value)) {
        reply.html = TRUE;
        return reply;
    }
    char buffer[4096];
    DWORD received = 0;
    do {
        if (stop.stop_requested()) return {NetworkError::Cancelled};
        const auto now = GetTickCount64();
        if (now >= deadline) return {NetworkError::Timeout};
        DWORD timeout = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, parameters.receiveTimeout));
        if (!WinHttpSetOption(request.value, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout))
            || !WinHttpReadData(request.value, buffer, sizeof(buffer), &received)) return winHttpError(true);
        if (reply.body.size() + received > parameters.maxBody) return {NetworkError::TooLarge};
        reply.body.append(buffer, received);
    } while (received);
    return reply;
}

#ifndef CHAT_TRANSLATOR_TEST_HOST
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (*this) CloseHandle(value); }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
    HANDLE Release() { return std::exchange(value, nullptr); }
};

std::mutex logMutex;
std::deque<std::pair<bool, std::string>> logs;

void Log(bool warning, const char* stage, DWORD code)
{
    char message[128];
    if (warning) std::snprintf(message, sizeof(message), "network-helper route=direct stage=%s code=%lu", stage, code);
    else std::snprintf(message, sizeof(message), "network-helper route=direct stage=started pid=%lu", code);
    std::lock_guard lock(logMutex);
    if (logs.size() == 32) logs.pop_front();
    logs.emplace_back(warning, message);
}

bool Transfer(HANDLE pipe, void* data, DWORD size, bool write)
{
    auto* cursor = static_cast<char*>(data);
    while (size) {
        DWORD count = 0;
        if (!(write ? WriteFile(pipe, cursor, size, &count, nullptr) : ReadFile(pipe, cursor, size, &count, nullptr))
            || !count) return false;
        cursor += count;
        size -= count;
    }
    return true;
}

// The game-side pipe is overlapped so unload can cancel even while sending a large image.
struct Exchange {
    HANDLE pipe;
    ULONGLONG deadline;
    Handle ready{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Handle cancel{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    NetworkError error = NetworkError::Unavailable;

    bool Transfer(void* data, DWORD size, bool write)
    {
        auto* cursor = static_cast<char*>(data);
        while (size) {
            if (WaitForSingleObject(cancel.value, 0) == WAIT_OBJECT_0) {
                error = NetworkError::Cancelled;
                return false;
            }
            const auto now = GetTickCount64();
            if (now >= deadline) {
                error = NetworkError::Timeout;
                return false;
            }
            OVERLAPPED operation{};
            operation.hEvent = ready.value;
            ResetEvent(ready.value);
            const auto completed = write ? WriteFile(pipe, cursor, size, nullptr, &operation)
                : ReadFile(pipe, cursor, size, nullptr, &operation);
            if (!completed) {
                if (GetLastError() != ERROR_IO_PENDING) return false;
                const HANDLE events[]{cancel.value, ready.value};
                const auto result = WaitForMultipleObjects(2, events, FALSE, static_cast<DWORD>(deadline - now));
                if (result != WAIT_OBJECT_0 + 1) {
                    DWORD count = 0;
                    CancelIoEx(pipe, &operation);
                    GetOverlappedResult(pipe, &operation, &count, TRUE);
                    if (result == WAIT_TIMEOUT) error = NetworkError::Timeout;
                    if (result == WAIT_OBJECT_0) error = NetworkError::Cancelled;
                    return false;
                }
            }
            DWORD count = 0;
            if (!GetOverlappedResult(pipe, &operation, &count, FALSE) || !count) return false;
            cursor += count;
            size -= count;
        }
        return true;
    }

    template<class T> bool Send(std::basic_string_view<T> value)
    {
        return Transfer(const_cast<T*>(value.data()), static_cast<DWORD>(value.size() * sizeof(T)), true);
    }
};

HMODULE PluginModule()
{
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(PluginModule), &module);
    return module;
}

std::wstring UniqueSuffix()
{
    GUID guid{};
    wchar_t text[39]{};
    return SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, text, ARRAYSIZE(text)) ? text : L"";
}

bool SameExecutable(HANDLE file, const char* bytes, DWORD length)
{
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart != length) return false;
    std::array<char, 8192> buffer;
    for (DWORD offset = 0; offset < length;) {
        const auto count = std::min<DWORD>(length - offset, static_cast<DWORD>(buffer.size()));
        if (!Transfer(file, buffer.data(), count, false) || !std::equal(buffer.data(), buffer.data() + count, bytes + offset))
            return false;
        offset += count;
    }
    return true;
}

// Keep the verified file open without write/delete sharing until CreateProcess returns.
HANDLE OpenHelper(const std::filesystem::path& path, HMODULE module, const std::wstring& suffix)
{
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(104), RT_RCDATA);
    const auto length = resource ? SizeofResource(module, resource) : 0;
    const auto* bytes = length ? static_cast<const char*>(LockResource(LoadResource(module, resource))) : nullptr;
    if (!bytes) return nullptr;
    const auto open = [&] {
        Handle file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
        return file && SameExecutable(file.value, bytes, length) ? file.Release() : nullptr;
    };
    if (const auto existing = open()) return existing;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return nullptr;
    const auto temporary = path.wstring() + suffix + L".tmp";
    {
        Handle file{CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (!file) return nullptr;
        if (!Transfer(file.value, const_cast<char*>(bytes), length, true)) {
            CloseHandle(file.Release());
            DeleteFileW(temporary.c_str());
            return nullptr;
        }
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(temporary.c_str());
    return open();
}
#endif
}

Network::Network(std::filesystem::path directory) : directory_(std::move(directory)) {}

Network::~Network()
{
#ifdef CHAT_TRANSLATOR_TEST_HOST
    if (httpSession_) WinHttpCloseHandle(httpSession_);
#else
    Close();
#endif
}

HttpReply Network::Request(std::wstring_view host, unsigned short port, bool secure, std::wstring_view path,
    std::wstring_view headers, std::string_view body, bool post, DWORD receiveTimeout, DWORD maxBody, std::stop_token stop)
{
    if (stop.stop_requested()) return {NetworkError::Cancelled};
    auto request = RequestHeader{static_cast<DWORD>(host.size()), static_cast<DWORD>(path.size()),
        static_cast<DWORD>(headers.size()), static_cast<DWORD>(body.size()), port, secure, post, receiveTimeout, maxBody};
    if (!request.Valid()) return {NetworkError::Unavailable};
#ifdef CHAT_TRANSLATOR_TEST_HOST
    return SendHttp(httpSession_, request, std::wstring(host), std::wstring(path), headers, body, stop);
#else
    if (!pipe_ && !Launch()) {
        Log(true, "start-failed", 0);
        return {NetworkError::Unavailable};
    }
    Exchange exchange{pipe_, GetTickCount64() + request.TimeBudget()};
    ReplyHeader reply{};
    std::string response;
    if (exchange.ready && exchange.cancel) {
        const std::stop_callback onStop(stop, [&] { SetEvent(exchange.cancel.value); });
        if (!stop.stop_requested() && exchange.Transfer(&request, sizeof(request), true) && exchange.Send(host)
            && exchange.Send(path) && exchange.Send(headers) && exchange.Send(body)
            && exchange.Transfer(&reply, sizeof(reply), false) && reply.body <= request.maxBody) {
            response.resize(reply.body);
            if (exchange.Transfer(response.data(), reply.body, false) && !stop.stop_requested()) {
                if (reply.error != NetworkError::None) Log(true, "winhttp", reply.nativeError);
                return {reply.error, reply.nativeError, reply.status, reply.html, std::move(response)};
            }
        }
    }
    Close();
    if (stop.stop_requested()) return {NetworkError::Cancelled};
    Log(true, exchange.error == NetworkError::Timeout ? "timeout" : "pipe-failed", 0);
    return {exchange.error};
#endif
}

#ifndef CHAT_TRANSLATOR_TEST_HOST
bool Network::Launch()
{
    const auto module = PluginModule();
    const auto suffix = UniqueSuffix();
    wchar_t dll[32768];
    const auto length = module ? GetModuleFileNameW(module, dll, ARRAYSIZE(dll)) : 0;
    if (directory_.empty() || suffix.empty() || !length || length >= ARRAYSIZE(dll)) return false;
    const auto executable = directory_ / "network" / COS_NETWORK_SHA / "CoSNetwork.exe";
    const Handle verified{OpenHelper(executable, module, suffix)};
    if (!verified) return false;
    const auto name = L"\\\\.\\pipe\\CoSChatTranslator-" + suffix;
    Handle pipe{CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, nullptr)};
    if (!pipe) return false;
    SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
    const Handle child{CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, &inheritable, OPEN_EXISTING,
        SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr)};
    ULONG clientPid = 0;
    if (!child || !GetNamedPipeClientProcessId(pipe.value, &clientPid) || clientPid != GetCurrentProcessId()) return false;
    const Handle null{CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING, 0, nullptr)};
    if (!null) return false;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    const auto storage = std::make_unique<std::byte[]>(size);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = startup.StartupInfo.hStdOutput = child.value;
    startup.StartupInfo.hStdError = null.value;
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.get());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size)) return false;
    const struct Attributes {
        LPPROC_THREAD_ATTRIBUTE_LIST value;
        ~Attributes() { DeleteProcThreadAttributeList(value); }
    } attributes{startup.lpAttributeList};
    HANDLE inherited[]{child.value, null.value};
    if (!UpdateProcThreadAttribute(attributes.value, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherited, sizeof(inherited), nullptr, nullptr)) return false;
    auto command = L"\"" + executable.wstring() + L"\" \"" + std::wstring(dll, length) + L"\"";
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
        nullptr, executable.parent_path().c_str(), &startup.StartupInfo, &info)) return false;
    CloseHandle(info.hThread);
    pipe_ = pipe.Release();
    process_ = info.hProcess;
    Log(false, "started", info.dwProcessId);
    return true;
}

void Network::Close()
{
    if (pipe_) CloseHandle(std::exchange(pipe_, nullptr));
    if (!process_) return;
    const Handle process{std::exchange(process_, nullptr)};
    if (WaitForSingleObject(process.value, 100) == WAIT_TIMEOUT && TerminateProcess(process.value, 1))
        WaitForSingleObject(process.value, 1000);
}
#endif

void DrainNetworkLogs(NetworkLog log)
{
#ifdef CHAT_TRANSLATOR_TEST_HOST
    (void)log;
#else
    std::deque<std::pair<bool, std::string>> pending;
    {
        std::lock_guard lock(logMutex);
        pending.swap(logs);
    }
    if (log) for (const auto& [warning, message] : pending) log(warning, message.c_str());
#endif
}
}

#ifndef CHAT_TRANSLATOR_TEST_HOST
extern "C" __declspec(dllexport) int CoSNetworkRun()
{
    using namespace chat;
    const auto input = GetStdHandle(STD_INPUT_HANDLE);
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetFileType(input) != FILE_TYPE_PIPE || GetFileType(output) != FILE_TYPE_PIPE) return 1;
    HttpHandle session;
    try {
        RequestHeader request{};
        while (Transfer(input, &request, sizeof(request), false)) {
            if (!request.Valid()) return 1;
            std::wstring host(request.host, L'\0'), path(request.path, L'\0'), headers(request.headers, L'\0');
            std::string body(request.body, '\0');
            if (!Transfer(input, host.data(), request.host * sizeof(wchar_t), false)
                || !Transfer(input, path.data(), request.path * sizeof(wchar_t), false)
                || !Transfer(input, headers.data(), request.headers * sizeof(wchar_t), false)
                || !Transfer(input, body.data(), request.body, false)) return 1;
            auto reply = SendHttp(session.value, request, host, path, headers, body);
            ReplyHeader header{reply.error, reply.nativeError, reply.status, reply.html, static_cast<DWORD>(reply.body.size())};
            if (!Transfer(output, &header, sizeof(header), true) || !Transfer(output, reply.body.data(), header.body, true)) return 1;
        }
    } catch (...) { return 1; }
    return 0;
}
#endif
