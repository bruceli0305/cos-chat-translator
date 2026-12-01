#pragma once

#include "LinkNames.h"
#include "Network.h"
#include <elscore.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>

namespace chat {
inline constexpr auto kLocalGlossaryFilename = L"glossary.txt";
inline constexpr auto kGlossaryDirectoryFilename = L"glossary-directory.txt";
inline constexpr size_t kGlossaryDirectoryBytes = 4096;
inline constexpr size_t kLocalGlossaryMaxBytes = 64 * 1024;

std::filesystem::path LoadGlossaryDirectory(const std::filesystem::path& defaultDirectory);

struct Language {
    const char* label;
    const char* nativeLabel;
};

inline constexpr std::array kLanguages{
    Language{"Simplified Chinese", "简体中文"}, Language{"Traditional Chinese", "繁體中文"},
    Language{"English", "English"}, Language{"Japanese", "日本語"}, Language{"Korean", "Korean"},
    Language{"French", "Français"}, Language{"German", "Deutsch"}, Language{"Spanish", "Español"},
    Language{"Portuguese", "Português"}, Language{"Russian", "Русский"},
};

enum class ApiFormat { ChatCompletions, Responses, ClaudeMessages };

struct ApiOption {
    const char* id;
    const char* label;
    const char* example;
};

inline constexpr std::array kApiOptions{
    ApiOption{"chat-completions", "OpenAI Chat Completions", "https://example.com/v1/chat/completions"},
    ApiOption{"responses", "OpenAI Responses", "https://example.com/v1/responses"},
    ApiOption{"messages", "Claude Messages (CC)", "https://example.com/v1/messages"},
};

struct Provider {
    std::string endpoint;
    std::string model;
    std::string apiKey;
    ApiFormat format = ApiFormat::ChatCompletions;
    bool claudeBearer = false;
    bool atlasGateway = false;
    std::string screenshotModel{};
};

struct OfficialProvider {
    const char* label;
    const char* endpoint;
    const char* model;
    ApiFormat format;

    Provider MakeConfig() const { return {endpoint, model, {}, format}; }
};

inline constexpr std::array kOfficialProviders{
    OfficialProvider{"DeepSeek", "https://api.deepseek.com/chat/completions", "deepseek-flash", ApiFormat::ChatCompletions},
    OfficialProvider{"OpenAI", "https://api.openai.com/v1/responses", "gpt-6.1-terra", ApiFormat::Responses},
    OfficialProvider{"Claude", "https://api.anthropic.com/v1/messages", "claude-haiku-5-5", ApiFormat::ClaudeMessages},
    OfficialProvider{"Gemini", "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions",
        "gemini-3.8-flash", ApiFormat::ChatCompletions},
};

const OfficialProvider* FindOfficialProvider(const Provider& provider);

struct ImageBox {
    int left = 0, top = 0, right = 0, bottom = 0;
    int Width() const { return right - left; }
    int Height() const { return bottom - top; }
};

struct ScreenshotPixels {
    int width = 0, height = 0;
    std::vector<uint8_t> bgra;
};

struct ScreenshotInput {
    std::shared_ptr<const ScreenshotPixels> pixels;
    ImageBox crop;
};

struct ScreenshotText {
    ImageBox box;
    std::string text;
};

inline constexpr auto kManualResponseTimeout = std::chrono::seconds(60);

enum class Failure {
    None, Cancelled, Configuration, Network, Authentication, Forbidden, RateLimited, Http, Response, WebPage, Timeout, GatewayTimeout,
    ScreenshotEncoding, ScreenshotRejected, ScreenshotEmpty, Refused, NotTranslation, NetworkHelper,
};

struct Translation {
    std::string text;
    Failure failure = Failure::None;
    std::vector<ScreenshotText> blocks{};
    std::string guildTag;
    std::vector<LinkPreview> linkPreviews{};
};

std::wstring Wide(std::string_view utf8);
std::string Utf8(std::wstring_view wide);
bool ContainsTargetScript(size_t language, std::string_view source);
std::optional<ApiFormat> ParseApiFormat(std::string_view id);
bool ValidateProvider(const Provider& provider);
bool LoadProvider(const std::filesystem::path& file, Provider& provider);
bool SaveProvider(const std::filesystem::path& file, const Provider& provider);

class Translator {
public:
    explicit Translator(std::shared_future<std::wstring> glossary = {}, std::filesystem::path dataDirectory = {})
        : glossary_(std::move(glossary)), localGlossary_(dataDirectory.empty() ? std::filesystem::path{} : dataDirectory / kLocalGlossaryFilename),
          network_(std::move(dataDirectory)) {}
    ~Translator();
    Translator(const Translator&) = delete;
    Translator& operator=(const Translator&) = delete;
    Translation Translate(const Provider& provider, size_t language, const std::string& source, bool automatic,
        std::stop_token stop);
    std::vector<Translation> TranslateBatch(const Provider&, size_t, const std::vector<std::string>&, std::stop_token,
        bool automatic = true);
    Translation ResolveLinks(const std::string&, std::stop_token, const std::string& guildId = {}, bool chinese = false);
    Translation TranslateScreenshot(const Provider& provider, size_t language, const ScreenshotInput& screenshot,
        std::stop_token stop);
    std::wstring LoadGlossary(std::stop_token stop);

private:
    bool KeepOriginal(size_t language, const std::string& source);
    PMAPPING_SERVICE_INFO languageServices_ = nullptr;
    bool triedLanguageServices_ = false;
    Translation Request(const Provider& provider, const std::string& body, bool automatic, bool screenshot,
        std::stop_token stop, bool batch = false);
    LinkNames linkNames_;
    std::unordered_map<std::string, std::string> guildTags_;
    std::optional<std::string> LookupPublicData(const std::wstring&, std::stop_token);
    LocalizedLinkInfo LookupLink(const std::string&, uint32_t, std::stop_token, bool chineseLabels);
    std::wstring_view GlossaryPrompt() const { return glossary_.valid() ? std::wstring_view(glossary_.get()) : std::wstring_view{}; }
    std::shared_future<std::wstring> glossary_;
    std::filesystem::path localGlossary_;
    Network network_;
};
}
