#pragma once

#include <Windows.h>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>

namespace chat {
enum class NetworkError : DWORD { None, Unavailable, WinHttp, Timeout, TooLarge, Cancelled };

struct HttpReply {
    NetworkError error = NetworkError::None;
    DWORD nativeError = 0;
    DWORD status = 0;
    BOOL html = FALSE;
    std::string body;
};

class Network {
public:
    explicit Network(std::filesystem::path directory = {});
    ~Network();
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;

    HttpReply Request(std::wstring_view host, unsigned short port, bool secure, std::wstring_view path,
        std::wstring_view headers, std::string_view body, bool post, DWORD receiveTimeout, DWORD maxBody,
        std::stop_token stop);

private:
    bool Launch();
    void Close();
    std::filesystem::path directory_;
    HANDLE pipe_ = nullptr;
    HANDLE process_ = nullptr;
    void* httpSession_ = nullptr;
};

using NetworkLog = void (*)(bool warning, const char* message);
void DrainNetworkLogs(NetworkLog log);
}
