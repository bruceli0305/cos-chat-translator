#include "GameChat.h"
#include "ScreenshotFrame.h"
#include "Worker.h"
#include "ImeInput.h"
#include "PluginFonts.h"
#include "DisplaySettings.h"
#include "Emotes.h"
#include <dxgi.h>
#include <shellapi.h>

#include <Nexus.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <memory>

namespace chat {
namespace {
constexpr char kAddonName[] = "Chat Translator";
constexpr char kWindow[] = "###TyriaAtlasChatTranslator";
constexpr char kBind[] = "TYRIA_ATLAS_CHAT_TRANSLATOR";
constexpr char kScreenshotBind[] = "TYRIA_ATLAS_SCREENSHOT_TRANSLATE";
constexpr const char* kShortcutIds[]{kBind, kScreenshotBind};
constexpr const char* kNexusDefaultShortcuts[]{"ALT+SHIFT+T", "ALT+SHIFT+S"};
constexpr Shortcuts kCustomDefaultShortcuts{kShortcutAlt | kShortcutShift | 'T', kShortcutAlt | kShortcutShift | 'S'};
constexpr size_t kHistoryLimit = 160;
constexpr uint32_t kEmoteDestination = UINT32_MAX;
struct ChannelStyle {
    const char* tag;
    ImVec4 color;
};

const std::array<ChannelStyle, 10> kChannelStyles{{
    {"", {}},
    {"M", {0.98f, 0.63f, 0.59f, 1}},
    {"S", {0.63f, 0.84f, 0.54f, 1}},
    {"P", {0.54f, 0.76f, 1.0f, 1}},
    {"D", {0.76f, 0.87f, 0.52f, 1}},
    {"G", {0.98f, 0.78f, 0.42f, 1}},
    {"T", {0.99f, 0.53f, 0.46f, 1}},
    {"W", {0.85f, 0.65f, 0.98f, 1}},
    {"NPC", {0.53f, 1.0f, 0.53f, 1}},
    {"System", {1, 1, 0, 1}},
}};

const ImVec4 kMuted{0.67f, 0.71f, 0.74f, 1};

const std::pair<ImGuiCol, ImVec4> kChatColors[]{
    {ImGuiCol_Text, {0.93f, 0.92f, 0.88f, 1}},
    {ImGuiCol_TextDisabled, {0.61f, 0.62f, 0.60f, 1}},
    {ImGuiCol_WindowBg, {0.045f, 0.049f, 0.054f, 1}},
    {ImGuiCol_PopupBg, {0.08f, 0.08f, 0.071f, 0.98f}},
    {ImGuiCol_Border, {0.47f, 0.50f, 0.53f, 0.33f}},
    {ImGuiCol_TitleBg, {0.10f, 0.11f, 0.13f, 0.54f}},
    {ImGuiCol_TitleBgActive, {0.14f, 0.16f, 0.19f, 0.68f}},
    {ImGuiCol_Tab, {0.12f, 0.12f, 0.11f, 1}},
    {ImGuiCol_TabHovered, {0.34f, 0.27f, 0.17f, 1}},
    {ImGuiCol_TabActive, {0.27f, 0.21f, 0.13f, 1}},
    {ImGuiCol_TabUnfocused, {0.12f, 0.12f, 0.11f, 1}},
    {ImGuiCol_TabUnfocusedActive, {0.24f, 0.19f, 0.12f, 1}},
    {ImGuiCol_FrameBg, {0.15f, 0.15f, 0.13f, 1}},
    {ImGuiCol_FrameBgHovered, {0.27f, 0.22f, 0.15f, 1}},
    {ImGuiCol_FrameBgActive, {0.33f, 0.26f, 0.17f, 1}},
    {ImGuiCol_Button, {0.19f, 0.17f, 0.13f, 1}},
    {ImGuiCol_ButtonHovered, {0.33f, 0.26f, 0.17f, 1}},
    {ImGuiCol_ButtonActive, {0.38f, 0.29f, 0.18f, 1}},
    {ImGuiCol_Header, {0.25f, 0.21f, 0.14f, 1}},
    {ImGuiCol_HeaderHovered, {0.34f, 0.27f, 0.17f, 1}},
    {ImGuiCol_HeaderActive, {0.38f, 0.29f, 0.18f, 1}},
    {ImGuiCol_Separator, {0.47f, 0.50f, 0.53f, 0.29f}},
    {ImGuiCol_CheckMark, {0.84f, 0.69f, 0.45f, 1}},
    {ImGuiCol_ResizeGrip, {0.47f, 0.50f, 0.53f, 0.31f}},
    {ImGuiCol_ScrollbarBg, {0.04f, 0.05f, 0.06f, 0.18f}},
    {ImGuiCol_ScrollbarGrab, {0.53f, 0.57f, 0.62f, 0.49f}},
    {ImGuiCol_ScrollbarGrabHovered, {0.62f, 0.66f, 0.72f, 0.71f}},
    {ImGuiCol_ScrollbarGrabActive, {0.72f, 0.76f, 0.82f, 0.87f}},
};

struct Entry {
    uint64_t id;
    Incoming message;
    std::string translated;
    size_t language = 0;
    Failure failure = Failure::None;
    bool pending = false;
    bool queueFull = false;
    bool senderKorean = false;
    bool sourceKorean = false;
    bool translationKorean = false;
    bool linksPending = false;
    bool translateAfterLinks = false;
    std::string rawText;
    std::vector<LinkPreview> linkPreviews;
    size_t lastCopiedLink = std::string::npos;
    double linkCopiedAt = 0;
    float rowHeight = 0, rowWidth = 0, rowFontSize = 0;
    ImFont* rowFont = nullptr;
    uint64_t rowState = 0;
};

using ComposerAction = imebridge::Action;

struct Composer {
    std::array<char, 4096> draft{};
    std::array<char, 257> recipient{};
    std::array<char, 96> emoteSearch{};
    size_t language = 2; // English for outgoing chat.
    uint64_t pending = 0;
    Translation result;
    bool queueFull = false;
    bool copied = false;
    uint32_t destination = 0;
    bridge::SendStatus sendStatus = bridge::SendStatus::Idle;
    uint32_t lastDestination = 0;
    std::string lastSent;
    ULONGLONG submittedAt = 0;
    ComposerAction committing = ComposerAction::None;
    size_t actionLanguage = 0;
    uint32_t actionDestination = 0;
    std::string actionRecipient;

    void ClearResult()
    {
        pending = 0;
        result = {};
        queueFull = copied = false;
    }
};

enum class ScreenshotMode { Idle, Acquiring, Selecting };

struct ScreenshotSelection {
    ScreenshotMode mode = ScreenshotMode::Idle;
    ImVec2 display{};
    ImageBox crop{};
    ImageBox drag{};
    int anchorX = 0, anchorY = 0;
    size_t language = 0;
    uint64_t job = 0;
    uint64_t inFlight = 0;
    ULONGLONG captureDeadline = 0;
    bool dragging = false;
    bool original = false;
    bool tooSmall = false;
    Translation result;
};

AddonAPI_t* api = nullptr;
std::unique_ptr<Worker> worker;
std::unique_ptr<Worker> screenshotWorker;
std::unique_ptr<Worker> linksWorker;
ScreenshotFrame screenshotFrame;
ImeInput ime;
HWND gameWindow = nullptr;
struct MapLinkAction {
    uint64_t entryId = 0;
    size_t linkBegin = 0;
    bridge::SendStatus status = bridge::SendStatus::Idle;
    double changedAt = 0;
};
MapLinkAction mapLinkAction;
ScreenshotSelection screenshot;
std::atomic_bool requestScreenshot = false;
std::mutex inputMutex;
std::deque<Incoming> input;
std::atomic_bool active = false;
std::atomic_bool toggle = false;
CaptureStatus captureStatus = CaptureStatus::UnsupportedClient;
std::atomic<ImFont*> font = nullptr;
std::atomic<ImFont*> koreanFont = nullptr;
PluginFonts pluginFonts;
bool fontWarning = false;

// These fields are owned by the render/options callbacks on the Nexus GUI thread.
std::deque<Entry> history;
Composer composer;
Provider provider;
std::filesystem::path settingsFile;
std::atomic_uint32_t shortcutState{0};
std::atomic_bool shortcutTextInput{false};
Shortcuts shortcutDraft{};
std::array<bool, 2> nexusShortcutRegistered{};
bool shortcutInputRegistered = false;
enum class ShortcutStatus { None, Saved, Duplicate, SaveFailed };
ShortcutStatus shortcutStatus = ShortcutStatus::None;
int textScale = kTextScale.initial;
int backgroundTransparency = kBackgroundTransparency.initial;
InterfaceLanguage interfaceLanguage = InterfaceLanguage::English;
bool interfaceLanguageSaveFailed = false;
enum class GlossaryStatus { None, InvalidDirectory, SaveFailed, OpenFailed };
GlossaryStatus glossaryStatus = GlossaryStatus::None;
std::filesystem::path glossaryDirectory;
std::array<char, kGlossaryDirectoryBytes + 1> glossaryDirectoryInput{};

void UseGlossaryDirectory(const std::filesystem::path& directory)
{
    glossaryDirectory = directory;
    glossaryDirectoryInput.fill('\0');
    if (directory != settingsFile.parent_path()) {
        const auto value = Utf8(directory.native());
        if (value.size() < glossaryDirectoryInput.size())
            std::copy(value.begin(), value.end(), glossaryDirectoryInput.begin());
    }
}

void SetTextScale(int percent)
{
    const auto next = kTextScale.Clamp(percent);
    if (textScale == next) return;
    textScale = next;
    kTextScale.Save(settingsFile.parent_path(), textScale);
}
GameTabs gameTabs;
uint32_t activeTab = 0;
int tabLayoutVersion = 0;
bool selectSyncedTab = false;
ULONGLONG nextTabRead = 0;
size_t target = 0;
uint64_t nextId = 0;
bool visible = false;
bool composerExpanded = false;
bool focusComposer = false;
bool automatic = false;
bool showOriginal = true;
bool jumpToLatest = true;
bool settingsInitialized = false;
std::array<char, 1025> endpointInput{};
std::array<char, 161> modelInput{};
std::array<char, 161> screenshotModelInput{};
std::array<char, 2049> keyInput{};
const OfficialProvider* officialProviderInput = nullptr;
ApiFormat formatInput = ApiFormat::ChatCompletions;
bool claudeBearerInput = false;
bool removeKey = false;
enum class SettingsStatus { None, Saved, Invalid, KeyRequired, InvalidKey, WriteFailed };
SettingsStatus settingsStatus = SettingsStatus::None;

bool HasInterfaceGlyph(ImWchar codepoint)
{
    const auto* typeface = font.load();
    return typeface && typeface->FindGlyphNoFallback(codepoint);
}

const char* Label(const char* en, const char* zh, const char* ru)
{
    switch (interfaceLanguage) {
    case InterfaceLanguage::SimplifiedChinese: return HasInterfaceGlyph(L'中') ? zh : en;
    case InterfaceLanguage::Russian: return HasInterfaceGlyph(L'Я') ? ru : en;
    default: return en;
    }
}

bool ContainsHangul(std::string_view utf8)
{
    return std::ranges::any_of(Wide(utf8), [](wchar_t ch) {
        return (ch >= 0xac00 && ch <= 0xd7a3) || (ch >= 0x1100 && ch <= 0x11ff) || (ch >= 0x3131 && ch <= 0x318e);
    });
}

void RegisterFont()
{
    try {
        if (pluginFonts.Build()) return;
    } catch (const std::exception&) {
        pluginFonts.Reset();
    }
    if (api->Log) api->Log(LOGL_WARNING, kAddonName, "Private font atlas could not be built; using the Nexus font.");
}

void UpdateFontTexture()
{
    if (!api->SwapChain) return;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    if (FAILED(static_cast<IDXGISwapChain*>(api->SwapChain)->GetDevice(IID_PPV_ARGS(&device)))) return;
    const bool ready = pluginFonts.EnsureTexture(device.Get());
    font = koreanFont = ready ? pluginFonts.Font() : nullptr;
    if (!ready && !fontWarning) {
        fontWarning = true;
        if (api->Log) api->Log(LOGL_WARNING, kAddonName, "Private font texture could not be created; using the Nexus font.");
    }
}

struct FontScope {
    ImFont* value;
    explicit FontScope(ImFont* selected = font.load()) : value(selected)
    {
        if (value) ImGui::PushFont(value);
    }
    ~FontScope() { if (value) ImGui::PopFont(); }
};

void OnChat(Incoming message)
{
    if (!active) return;
    std::lock_guard lock(inputMutex);
    if (!active) return;
    if (input.size() == kHistoryLimit) input.pop_front();
    input.push_back(std::move(message));
}

void OnKey(const char*, bool released)
{
    if (active && !released) toggle = true;
}

void OnScreenshotKey(const char*, bool released)
{
    if (active && !released) requestScreenshot = true;
}

Shortcuts ActiveShortcuts()
{
    const auto value = shortcutState.load();
    return {static_cast<uint16_t>(value), static_cast<uint16_t>(value >> 16)};
}

void ApplyShortcuts(const Shortcuts& shortcuts)
{
    shortcutState = uint32_t{shortcuts[0]} | (uint32_t{shortcuts[1]} << 16);
    if (!api->InputBinds_RegisterWithString || !api->InputBinds_Deregister) return;
    for (size_t i = 0; i < shortcuts.size(); ++i) {
        const auto callback = GameChatInput(i == 1);
        const bool useNexus = !shortcuts[i] && callback;
        if (nexusShortcutRegistered[i] == useNexus) continue;
        if (useNexus) api->InputBinds_RegisterWithString(kShortcutIds[i], callback, kNexusDefaultShortcuts[i]);
        else api->InputBinds_Deregister(kShortcutIds[i]);
        nexusShortcutRegistered[i] = useNexus;
    }
}

UINT OnCustomShortcut(HWND, UINT message, WPARAM key, LPARAM flags)
{
    if (!active || (message != WM_KEYDOWN && message != WM_SYSKEYDOWN) || key > 0xff || shortcutTextInput
        || (GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) return message;
    const auto selected = ActiveShortcuts();
    if (!selected[0] && !selected[1]) return message;
    uint16_t shortcut = static_cast<uint16_t>(key);
    if (GetKeyState(VK_CONTROL) & 0x8000) shortcut |= kShortcutCtrl;
    if (GetKeyState(VK_MENU) & 0x8000 || (message == WM_SYSKEYDOWN && flags & (1L << 29))) shortcut |= kShortcutAlt;
    if (GetKeyState(VK_SHIFT) & 0x8000) shortcut |= kShortcutShift;
    if (!shortcut || (shortcut != selected[0] && shortcut != selected[1])) return message;
    if (!(flags & (1L << 30))) {
        if (shortcut == selected[0]) OnKey(nullptr, false);
        else OnScreenshotKey(nullptr, false);
    }
    return 0;
}

void ClearScreenshotResult()
{
    screenshot.job = 0;
    screenshot.original = false;
    screenshot.result = {};
}

void CloseScreenshot()
{
    screenshot.mode = ScreenshotMode::Idle;
    screenshot.display = {};
    screenshot.crop = {};
    screenshot.dragging = screenshot.tooSmall = false;
    ClearScreenshotResult();
}

void PollInputs()
{
    const auto inputs = TakeGameChatInputs();
    const auto custom = ActiveShortcuts();
    if (!custom[0] && (inputs & 1)) OnKey("", false);
    if (!custom[1] && (inputs & 2)) OnScreenshotKey("", false);
}

void CaptureScreenshotFrame()
{
    if (!active) return;
    UpdateFontTexture();
    PollInputs();
    try {
        if (requestScreenshot.exchange(false)) {
            CloseScreenshot();
            if (screenshotFrame.Begin(static_cast<IDXGISwapChain*>(api->SwapChain))) {
                screenshot.mode = ScreenshotMode::Acquiring;
                screenshot.captureDeadline = GetTickCount64() + 2000;
                return;
            }
        } else if (screenshot.mode == ScreenshotMode::Idle) {
            // The GUI draw list can still reference the image in the frame that closed it.
            screenshotFrame.Reset();
            return;
        } else if (screenshot.mode != ScreenshotMode::Acquiring) {
            return;
        } else {
            const auto state = screenshotFrame.Poll();
            if (state == SnapshotState::Pending && GetTickCount64() < screenshot.captureDeadline) return;
            if (state == SnapshotState::Ready) {
                screenshot.mode = ScreenshotMode::Selecting;
                return;
            }
        }
    } catch (const std::exception&) {
        // A capture failure must not escape into the game's render thread.
    }
    CloseScreenshot();
    screenshotFrame.Reset();
    if (api->GUI_SendAlert)
        api->GUI_SendAlert(Label("Could not capture this game frame.", "截图失败，无法抓取当前画面。", "Не удалось сделать снимок экрана игры."));
}

void UpdateScreenshotResults()
{
    for (auto& completed : screenshotWorker->TakeResults()) {
        if (completed.id == screenshot.inFlight) screenshot.inFlight = 0;
        if (completed.id != screenshot.job) continue;
        screenshot.job = 0;
        screenshot.result = std::move(completed.translation);
    }
}

bool QueueTranslation(Entry& entry, bool forAuto)
{
    if (provider.endpoint.empty() || !entry.message.hasBody || entry.pending || entry.linksPending
        || (forAuto && entry.message.channel == Channel::Whisper))
        return false;
    // A localized link label must not make the surrounding message look translated already.
    const auto& source = !entry.rawText.empty() && ContainsTargetScript(target, entry.message.text)
        ? entry.rawText : entry.message.text;
    if (ContainsTargetScript(target, source)) {
        entry.translated = entry.message.text;
        entry.language = target;
        entry.failure = Failure::None;
        entry.queueFull = false;
        entry.translationKorean = ContainsHangul(entry.translated);
        entry.rowHeight = 0;
        return true;
    }
    entry.queueFull = !worker->Enqueue({entry.id, provider, target, source, forAuto});
    entry.pending = !entry.queueFull;
    if (entry.pending) entry.failure = Failure::None;
    return entry.pending;
}

bool UpdateHistory()
{
    for (auto& result : linksWorker->TakeResults()) {
        const auto entry = std::ranges::find(history, result.id, &Entry::id);
        if (entry == history.end()) continue;
        entry->linksPending = false;
        entry->message.guildTag = std::move(result.translation.guildTag);
        entry->rowHeight = 0;
        if (!result.translation.text.empty()) {
            entry->message.text = std::move(result.translation.text);
            entry->linkPreviews = std::move(result.translation.linkPreviews);
            entry->sourceKorean = ContainsHangul(entry->message.text);
            entry->rowHeight = 0;
        }
        if (automatic && entry->translateAfterLinks) QueueTranslation(*entry, true);
    }
    for (auto& result : worker->TakeResults()) {
        if (result.id == composer.pending) {
            composer.pending = 0;
            composer.result = std::move(result.translation);
            continue;
        }
        const auto entry = std::ranges::find(history, result.id, &Entry::id);
        if (entry == history.end()) continue;
        entry->pending = false;
        entry->rowHeight = 0;
        entry->failure = result.translation.failure;
        if (!result.translation.text.empty()) {
            entry->translated = std::move(result.translation.text);
            entry->language = result.language;
            entry->translationKorean = ContainsHangul(entry->translated);
        }
    }
    std::deque<Incoming> batch;
    {
        std::lock_guard lock(inputMutex);
        batch.swap(input);
    }
    for (auto& message : batch) {
        if (history.size() == kHistoryLimit) history.pop_front();
        auto& entry = history.emplace_back(++nextId, std::move(message), std::string{});
        entry.senderKorean = ContainsHangul(entry.message.sender);
        entry.sourceKorean = ContainsHangul(entry.message.text);
        if (entry.message.text.find("[&") != std::string::npos || !entry.message.guildId.empty()) {
            entry.rawText = entry.message.text;
            entry.translateAfterLinks = automatic;
            Job lookup{entry.id, {}, 0, entry.message.text, false};
            lookup.resolveLinks = true;
            lookup.guildId = entry.message.guildId;
            lookup.chineseLinks = interfaceLanguage == InterfaceLanguage::SimplifiedChinese;
            entry.linksPending = linksWorker->Enqueue(std::move(lookup));
        }
        if (automatic && !entry.linksPending) QueueTranslation(entry, true);
    }
    return !batch.empty();
}

void SetAutomatic(bool enabled)
{
    automatic = enabled && !provider.endpoint.empty();
    if (!automatic) worker->CancelQueued(true);
}

const char* FailureLabel(Failure failure)
{
    switch (failure) {
    case Failure::Cancelled: return "";
    case Failure::Configuration: return Label("Check the AI settings.", "检查 AI 设置。", "Проверьте настройки ИИ.");
    case Failure::Network: return Label("Could not connect to or send to the AI service.", "无法连接 AI 服务或发送请求。", "Не удалось подключиться к сервису ИИ или отправить запрос.");
    case Failure::NetworkHelper: return Label("The network helper failed. Retry the translation.", "网络助手运行失败，请重试翻译。", "Ошибка сетевого помощника. Повторите перевод.");
    case Failure::Timeout: return Label("Timed out waiting for the AI response.", "等待 AI 返回超时。", "Истекло время ожидания ответа ИИ.");
    case Failure::GatewayTimeout: return Label("The AI gateway timed out (HTTP 504).", "AI 网关返回超时（HTTP 504）。", "Шлюз ИИ не ответил вовремя (HTTP 504).");
    case Failure::Authentication: return Label("Authentication failed (HTTP 401). Check the API key.",
        "认证失败（HTTP 401），请检查 API 密钥。",
        "Ошибка авторизации (HTTP 401). Проверьте ключ API.");
    case Failure::Forbidden: return Label("Access denied (HTTP 403). Check gateway permissions and model access.",
        "网关拒绝访问（HTTP 403），请检查权限和模型分组。",
        "Доступ запрещён (HTTP 403). Проверьте разрешения шлюза и доступ к модели.");
    case Failure::RateLimited: return Label("Rate limited. Retry later.", "请求限流，稍后重试。", "Слишком много запросов. Повторите позже.");
    case Failure::Http: return Label("The AI service returned an error.", "AI 服务返回错误。", "Сервис ИИ вернул ошибку.");
    case Failure::WebPage: return Label("Received a web page. Check the full API URL.", "接口返回了网页，请检查完整接口地址。", "Получена веб-страница. Проверьте полный URL API.");
    case Failure::Response: return Label("Invalid translation response.", "翻译响应无效。", "Некорректный ответ сервиса перевода.");
    case Failure::NotTranslation: return Label("The model replied instead of translating. Retry or change the model.",
        "模型未按要求返回译文，请重试或更换模型。",
        "Модель ответила вместо перевода. Повторите запрос или смените модель.");
    case Failure::ScreenshotEncoding: return Label("Could not encode the screenshot.", "截图编码失败。", "Не удалось обработать снимок экрана.");
    case Failure::ScreenshotRejected:
        return Label("Image request rejected. Check the vision model.", "图片请求被拒绝，请核对模型是否支持图片。", "Запрос с изображением отклонён. Проверьте, поддерживает ли модель изображения.");
    case Failure::Refused: return Label("The provider declined this translation.", "模型拒绝了这条翻译。", "Сервис отказался переводить этот текст.");
    case Failure::ScreenshotEmpty: return Label("No readable text in the selected area.", "选区识别不到文字。", "В выбранной области не найден читаемый текст.");
    default: return "";
    }
}

void DrawCustomProviderSettings()
{
    ImGui::TextUnformatted(Label("API format", "接口类型", "Формат API"));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##ApiFormat", kApiOptions[static_cast<size_t>(formatInput)].label)) {
        for (size_t index = 0; index < kApiOptions.size(); ++index) {
            const auto format = static_cast<ApiFormat>(index);
            if (ImGui::Selectable(kApiOptions[index].label, formatInput == format)) formatInput = format;
        }
        ImGui::EndCombo();
    }
    ImGui::TextUnformatted(Label("Full API URL", "完整接口地址", "Полный URL API"));
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##Endpoint", kApiOptions[static_cast<size_t>(formatInput)].example,
        endpointInput.data(), endpointInput.size());
    ImGui::TextUnformatted(Label("Model", "模型", "Модель"));
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##Model", Label("Model name", "模型名称", "Название модели"), modelInput.data(), modelInput.size());
    ImGui::TextUnformatted(Label("Screenshot model", "截图模型", "Модель для снимков экрана"));
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##ScreenshotModel", Label("Blank uses the chat model", "留空使用聊天模型", "Если пусто, используется модель чата"),
        screenshotModelInput.data(), screenshotModelInput.size());
    if (formatInput == ApiFormat::ClaudeMessages)
        ImGui::Checkbox(Label("Use Bearer authentication", "使用 Bearer 认证", "Использовать авторизацию Bearer"), &claudeBearerInput);
}

void DrawSettings()
{
    if (!settingsInitialized) {
        strcpy_s(endpointInput.data(), endpointInput.size(), provider.endpoint.c_str());
#ifdef CHAT_TRANSLATOR_TEST
        if (provider.endpoint.empty()) {
            std::array<wchar_t, 1025> preset{};
            const auto size = GetEnvironmentVariableW(L"CHAT_TRANSLATOR_TEST_ENDPOINT", preset.data(),
                static_cast<DWORD>(preset.size()));
            if (size && size < preset.size()) {
                const auto endpoint = Utf8({preset.data(), size});
                if (endpoint.size() < endpointInput.size())
                    strcpy_s(endpointInput.data(), endpointInput.size(), endpoint.c_str());
            }
        }
#endif
        strcpy_s(modelInput.data(), modelInput.size(), provider.model.c_str());
        strcpy_s(screenshotModelInput.data(), screenshotModelInput.size(), provider.screenshotModel.c_str());
        formatInput = provider.format;
        claudeBearerInput = provider.claudeBearer;
        officialProviderInput = FindOfficialProvider(provider);
        settingsInitialized = true;
    }
    ImGui::TextUnformatted(Label("AI provider", "AI 服务商", "Сервис ИИ"));
    const auto* custom = Label("Custom", "自定义", "Другой сервис");
    ImGui::SetNextItemWidth(-1);
    const auto* previous = officialProviderInput;
    if (ImGui::BeginCombo("##ProviderPreset", previous ? previous->label : custom)) {
        for (const auto& preset : kOfficialProviders) {
            if (ImGui::Selectable(preset.label, previous == &preset)) officialProviderInput = &preset;
        }
        if (ImGui::Selectable(custom, !previous)) officialProviderInput = nullptr;
        ImGui::EndCombo();
    }
    if (previous != officialProviderInput) {
        SecureZeroMemory(keyInput.data(), keyInput.size());
        removeKey = false;
        settingsStatus = SettingsStatus::None;
    }
    if (officialProviderInput) ImGui::TextDisabled("%s", officialProviderInput->model);
    else DrawCustomProviderSettings();

    ImGui::TextUnformatted(Label("API key", "API 密钥", "Ключ API"));
    ImGui::SetNextItemWidth(-1);
    const auto* selectedEndpoint = officialProviderInput ? officialProviderInput->endpoint : endpointInput.data();
    const bool hasStoredKey = !provider.apiKey.empty() && provider.endpoint == selectedEndpoint;
    ImGui::InputTextWithHint("##Key",
        hasStoredKey ? Label("Stored. Enter to replace", "已保存，填写可替换", "Ключ сохранён. Введите новый для замены")
        : officialProviderInput ? Label("Paste your API key", "粘贴 API 密钥", "Вставьте ключ API")
        : Label("If required by the service", "服务要求时填写", "Если этого требует сервис"),
        keyInput.data(), keyInput.size(), ImGuiInputTextFlags_Password);
    if (hasStoredKey && !officialProviderInput) ImGui::Checkbox(Label("Remove stored key", "清除已保存密钥", "Удалить сохранённый ключ"), &removeKey);
    if (ImGui::Button(Label("Save settings", "保存设置", "Сохранить настройки"))) {
        Provider next = officialProviderInput ? officialProviderInput->MakeConfig()
            : Provider{endpointInput.data(), modelInput.data(), {}, formatInput, claudeBearerInput,
                false, screenshotModelInput.data()};
        next.apiKey = keyInput.data();
        if (next.apiKey.empty() && !removeKey && hasStoredKey) next.apiKey = provider.apiKey;
        if (officialProviderInput && next.apiKey.empty()) {
            settingsStatus = SettingsStatus::KeyRequired;
        } else if (!ValidateProvider(next)) {
            settingsStatus = officialProviderInput ? SettingsStatus::InvalidKey : SettingsStatus::Invalid;
        } else {
            if (SaveProvider(settingsFile, next)) {
                SetAutomatic(false);
                worker->CancelQueued(false);
                composer.ClearResult();
                ClearScreenshotResult();
                provider = std::move(next);
                SecureZeroMemory(keyInput.data(), keyInput.size());
                removeKey = false;
                settingsStatus = SettingsStatus::Saved;
            } else {
                settingsStatus = SettingsStatus::WriteFailed;
            }
        }
    }
    if (settingsStatus == SettingsStatus::Saved) ImGui::TextDisabled("%s", Label("Saved", "已保存", "Сохранено"));
    if (settingsStatus == SettingsStatus::Invalid)
        ImGui::TextWrapped("%s", Label("Enter a model and the full HTTPS API URL (or http://127.0.0.1).",
            "请填写模型与完整 HTTPS 接口地址（或 http://127.0.0.1）。",
            "Укажите модель и полный URL API (HTTPS или http://127.0.0.1)."));
    if (settingsStatus == SettingsStatus::KeyRequired)
        ImGui::TextWrapped("%s", Label("Enter an API key for this provider.", "请填写该服务商的 API 密钥。", "Введите ключ API для этого сервиса."));
    if (settingsStatus == SettingsStatus::InvalidKey)
        ImGui::TextWrapped("%s", Label("Check the API key for spaces or line breaks.", "请检查 API 密钥中是否有空格或换行。", "Проверьте, нет ли в ключе API пробелов или переносов строк."));
    if (settingsStatus == SettingsStatus::WriteFailed)
        ImGui::TextWrapped("%s", Label("Could not save settings.", "无法保存设置。", "Не удалось сохранить настройки."));
}

void DrawGlossarySettings()
{
    if (glossaryDirectory.empty()) {
        ImGui::TextWrapped("%s", Label("Nexus did not provide a plugin data directory.", "Nexus 未提供插件数据目录。", "Nexus не предоставил папку для данных плагина."));
        return;
    }
    const auto defaultDirectory = settingsFile.parent_path();
    ImGui::TextUnformatted(Label("Glossary directory", "词库目录", "Папка словаря"));
    ImGui::SetNextItemWidth(-1);
    const auto* defaultHint = Label("Default: <Game>\\addons\\ChatTranslator", "默认：<游戏目录>\\addons\\ChatTranslator", "По умолчанию: <Игра>\\addons\\ChatTranslator");
    if (ImGui::InputTextWithHint("##GlossaryDirectory", defaultHint, glossaryDirectoryInput.data(), glossaryDirectoryInput.size()))
        glossaryStatus = GlossaryStatus::None;
    const auto saveDirectory = [&](const std::filesystem::path& directory) {
        const auto value = directory == defaultDirectory ? std::string{} : Utf8(directory.native());
        if (SaveDisplayPreference(defaultDirectory, kGlossaryDirectoryFilename, value)) {
            UseGlossaryDirectory(directory);
            glossaryStatus = GlossaryStatus::None;
        } else glossaryStatus = GlossaryStatus::SaveFailed;
    };
    if (ImGui::Button(Label("Save directory###SaveGlossaryDirectory", "保存目录###SaveGlossaryDirectory", "Сохранить папку###SaveGlossaryDirectory"))) {
        std::string_view directoryText(glossaryDirectoryInput.data());
        if (directoryText.size() >= 2 && directoryText.front() == '"' && directoryText.back() == '"') {
            directoryText.remove_prefix(1);
            directoryText.remove_suffix(1);
        }
        const auto directory = directoryText.empty() ? defaultDirectory : std::filesystem::path(Wide(directoryText)).lexically_normal();
        std::error_code error;
        const auto status = std::filesystem::status(directory, error);
        if (!directory.is_absolute() || directoryText.find_first_of("\r\n") != std::string_view::npos
            || (error && error != std::errc::no_such_file_or_directory) || (std::filesystem::exists(status) && !std::filesystem::is_directory(status)))
            glossaryStatus = GlossaryStatus::InvalidDirectory;
        else saveDirectory(directory);
    }
    ImGui::SameLine();
    if (ImGui::Button(Label("Restore default###RestoreGlossaryDirectory", "恢复默认###RestoreGlossaryDirectory", "Восстановить по умолчанию###RestoreGlossaryDirectory")))
        saveDirectory(defaultDirectory);
    ImGui::SameLine();
    if (ImGui::Button(Label("Open folder###OpenGlossaryFolder", "打开文件夹###OpenGlossaryFolder", "Открыть папку###OpenGlossaryFolder"))) {
        std::error_code error;
        std::filesystem::create_directories(glossaryDirectory, error);
        glossaryStatus = !error && reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", glossaryDirectory.c_str(),
            nullptr, nullptr, SW_SHOWNORMAL)) > 32 ? GlossaryStatus::None : GlossaryStatus::OpenFailed;
    }
    ImGui::Spacing();
    ImGui::TextWrapped("%s", Label(
        "Keep one term per line in a UTF-8 text file. Save your edits to use them in the next translation.",
        "用 UTF-8 文本整理词库，推荐每行一条。保存后，下次翻译就会使用新内容。",
        "Записывайте по одному термину на строку в текстовом файле UTF-8. Сохраните файл, чтобы применить изменения при следующем переводе."));
    ImGui::TextDisabled("%s", Label("Example: qheal = quickness healer", "示例：qheal = 急速治疗", "Пример: qheal = целитель с быстротой"));
    const auto path = glossaryDirectory / kLocalGlossaryFilename;
    const auto filename = glossaryDirectory == defaultDirectory ? std::string("addons\\ChatTranslator\\glossary.txt") : Utf8(path.native());
    ImGui::TextWrapped("%s", filename.c_str());

    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error == std::errc::no_such_file_or_directory)
        ImGui::TextDisabled("%s", Label("No personal glossary yet.", "尚未创建个人词库。", "Личного словаря пока нет."));
    else if (error)
        ImGui::TextDisabled("%s", Label("Could not read the glossary file.", "无法读取词库文件。", "Не удалось прочитать файл словаря."));
    else if (size > kLocalGlossaryMaxBytes)
        ImGui::TextWrapped("%s", Label("The glossary exceeds 64 KB. Reduce its size to use it.", "词库超过 64 KB，请缩减后再使用。", "Файл словаря больше 64 КБ. Уменьшите его размер."));
    else
        ImGui::TextDisabled("%s", size ? Label("Glossary file found.", "已找到词库文件。", "Файл словаря найден.") : Label("Glossary is empty.", "词库为空。", "Словарь пуст."));

    if (ImGui::Button(Label("Create or edit glossary###EditGlossary", "创建或编辑词库###EditGlossary", "Создать или изменить словарь###EditGlossary"))) {
        error.clear();
        std::filesystem::create_directories(path.parent_path(), error);
        auto ready = !error;
        if (ready) {
            std::ofstream file(path, std::ios::binary | std::ios::app);
            ready = static_cast<bool>(file);
        }
        glossaryStatus = ready && reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, glossaryDirectory.c_str(), SW_SHOWNORMAL)) > 32
            ? GlossaryStatus::None : GlossaryStatus::OpenFailed;
    }
    if (glossaryStatus == GlossaryStatus::InvalidDirectory)
        ImGui::TextWrapped("%s", Label("Enter an absolute folder path.", "请输入有效的文件夹绝对路径。", "Введите полный путь к папке."));
    else if (glossaryStatus == GlossaryStatus::SaveFailed)
        ImGui::TextWrapped("%s", Label("Could not save the glossary directory.", "无法保存词库目录。", "Не удалось сохранить папку словаря."));
    else if (glossaryStatus == GlossaryStatus::OpenFailed)
        ImGui::TextWrapped("%s", Label("Could not open the selected folder or glossary.", "无法打开所选文件夹或词库。", "Не удалось открыть выбранную папку или словарь."));
    ImGui::TextWrapped("%s", Label("The glossary is included in requests to your configured AI provider (up to 64 KB).",
        "词库会随翻译请求发送给已配置的 AI 服务商，文件上限为 64 KB。",
        "Словарь размером до 64 КБ отправляется выбранному сервису ИИ вместе с запросом."));
}

std::string ShortcutText(uint16_t shortcut)
{
    std::string text;
    if (shortcut & kShortcutCtrl) text += "Ctrl+";
    if (shortcut & kShortcutAlt) text += "Alt+";
    if (shortcut & kShortcutShift) text += "Shift+";
    const auto key = shortcut & 0xff;
    if (key >= VK_F1 && key <= VK_F24) text += "F" + std::to_string(key - VK_F1 + 1);
    else if (key) text += static_cast<char>(key);
    else if (!text.empty()) text.pop_back();
    return text;
}

void DrawShortcutSettings()
{
    if (!shortcutInputRegistered) {
        ImGui::TextWrapped("%s", Label("Manage shortcuts in Nexus > Keybinds.", "请在 Nexus 的按键绑定中设置快捷键。", "Настройте сочетания клавиш в Nexus > Keybinds."));
        return;
    }
    const char* actions[]{Label("Show / hide chat translator", "显示／隐藏聊天翻译", "Показать или скрыть переводчик"), Label("Screenshot translation", "截图翻译", "Перевод снимка экрана")};
    for (size_t i = 0; i < shortcutDraft.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextUnformatted(actions[i]);
        auto& shortcut = shortcutDraft[i];
        bool custom = shortcut != 0;
        if (ImGui::Checkbox(Label("Use a custom shortcut###CustomShortcut", "自定义快捷键###CustomShortcut", "Использовать своё сочетание###CustomShortcut"), &custom)) {
            shortcut = custom ? kCustomDefaultShortcuts[i] : 0;
            shortcutStatus = ShortcutStatus::None;
        }
        if (custom) {
            const auto width = ImGui::GetContentRegionAvail().x;
            const auto modifiers = static_cast<uint16_t>(shortcut & 0x700);
            const auto key = static_cast<uint16_t>(shortcut & 0xff);
            ImGui::SetNextItemWidth(std::min(170.0f, width * 0.65f));
            const auto modifierText = ShortcutText(modifiers);
            if (ImGui::BeginCombo("##Modifiers", modifiers ? modifierText.c_str() : Label("No modifiers", "无修饰键", "Без модификаторов"))) {
                for (uint16_t mods = 0; mods <= 0x700; mods += 0x100) {
                    const auto text = ShortcutText(mods);
                    if (ImGui::Selectable(mods ? text.c_str() : Label("No modifiers", "无修饰键", "Без модификаторов"), mods == modifiers)) {
                        shortcut = mods | key;
                        shortcutStatus = ShortcutStatus::None;
                    }
                    if (mods == modifiers) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(std::min(78.0f, ImGui::GetContentRegionAvail().x));
            if (ImGui::BeginCombo("##Key", ShortcutText(key).c_str(), ImGuiComboFlags_HeightLarge)) {
                for (uint16_t choice = '0'; choice <= VK_F24; ++choice) {
                    if (!IsShortcutKey(choice)) continue;
                    if (ImGui::Selectable(ShortcutText(choice).c_str(), choice == key)) {
                        shortcut = modifiers | choice;
                        shortcutStatus = ShortcutStatus::None;
                    }
                    if (choice == key) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        } else {
            ImGui::TextDisabled("%s %s", Label("Managed by Nexus. Default", "由 Nexus 管理。默认", "Настраивается в Nexus. По умолчанию"),
                ShortcutText(kCustomDefaultShortcuts[i]).c_str());
        }
        ImGui::PopID();
        ImGui::Spacing();
    }
    if (ImGui::Button(Label("Save shortcuts###SaveShortcuts", "保存快捷键###SaveShortcuts", "Сохранить сочетания###SaveShortcuts"))) {
        if (!ValidShortcuts(shortcutDraft)) shortcutStatus = ShortcutStatus::Duplicate;
        else if (!SaveDisplayPreference(settingsFile.parent_path(), kShortcutFile,
            std::to_string(shortcutDraft[0]) + " " + std::to_string(shortcutDraft[1]))) shortcutStatus = ShortcutStatus::SaveFailed;
        else {
            ApplyShortcuts(shortcutDraft);
            shortcutStatus = ShortcutStatus::Saved;
        }
    }
    if (shortcutStatus == ShortcutStatus::Duplicate)
        ImGui::TextWrapped("%s", Label("Choose different shortcuts for the two actions.", "请为两个操作设置不同的快捷键。", "Назначьте разные сочетания для этих двух действий."));
    else if (shortcutStatus == ShortcutStatus::SaveFailed)
        ImGui::TextWrapped("%s", Label("Could not save shortcuts.", "无法保存快捷键。", "Не удалось сохранить сочетания клавиш."));
    else if (shortcutStatus == ShortcutStatus::Saved)
        ImGui::TextUnformatted(Label("Shortcuts saved.", "快捷键已保存。", "Сочетания клавиш сохранены."));
}

void DrawOptions()
{
    if (!active) return;
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(api->ImguiContext));
    shortcutTextInput = ImGui::GetIO().WantTextInput;
    const FontScope text;
    ImGui::PushID(kAddonName);
    if (ImGui::Button(Label("Open chat translator", "显示聊天翻译窗口", "Открыть переводчик"))) toggle = !visible;
    ImGui::SameLine();
    const auto* chatBindHint = Label("In Nexus, open Keybinds and select the Guild Wars 2 tab. Set or import the Show/Hide Chat bind.",
        "在 Nexus 的按键绑定中打开 Guild Wars 2 标签页，设置或导入「显示／隐藏聊天」快捷键。",
        "В Nexus откройте Keybinds и выберите вкладку Guild Wars 2. Назначьте или импортируйте сочетание для Show/Hide Chat.");
    if (ImGui::Button(Label("Toggle game chat", "显示／隐藏游戏聊天框", "Показать или скрыть игровой чат"))) {
        if (api->GameBinds_IsBound && api->GameBinds_InvokeAsync && api->GameBinds_IsBound(GB_UiChatToggle))
            api->GameBinds_InvokeAsync(GB_UiChatToggle, 50);
        else if (api->GUI_SendAlert) api->GUI_SendAlert(chatBindHint);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 340.0f);
        ImGui::TextUnformatted(chatBindHint);
        ImGui::Spacing();
        ImGui::TextUnformatted(Label("To keep chat hidden, open Dynamic HUD in the game options and set Chat Panel to Never Show.",
            "要始终隐藏聊天框，请在游戏选项中打开「动态 HUD」，将「聊天面板」设为「从不显示」。",
            "Чтобы скрыть чат постоянно, откройте Dynamic HUD в настройках игры и установите для Chat Panel значение Never Show."));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    if (ImGui::SliderInt(Label("Background transparency", "背景透明度", "Прозрачность фона"), &backgroundTransparency,
        kBackgroundTransparency.minimum, kBackgroundTransparency.maximum, "%d%%", ImGuiSliderFlags_AlwaysClamp)) {
        kBackgroundTransparency.Save(settingsFile.parent_path(), backgroundTransparency);
    }
    auto scale = textScale;
    if (ImGui::SliderInt(Label("Text size", "字号", "Размер текста"), &scale, kTextScale.minimum, kTextScale.maximum,
        "%d%%", ImGuiSliderFlags_AlwaysClamp)) SetTextScale(scale);
    const char* languages[]{
        HasInterfaceGlyph(L'中') ? "简体中文" : "Simplified Chinese",
        "English",
        HasInterfaceGlyph(L'Я') ? "Русский" : "Russian",
    };
    auto language = static_cast<int>(interfaceLanguage);
    if (ImGui::Combo(Label("Interface language###InterfaceLanguage", "界面语言###InterfaceLanguage", "Язык интерфейса###InterfaceLanguage"),
        &language, languages, IM_ARRAYSIZE(languages))) {
        const auto selected = static_cast<InterfaceLanguage>(language);
        interfaceLanguageSaveFailed = !SaveInterfaceLanguage(settingsFile.parent_path(), selected);
        if (!interfaceLanguageSaveFailed) interfaceLanguage = selected;
    }
    if (interfaceLanguageSaveFailed)
        ImGui::TextWrapped("%s", Label("Could not save the interface language.", "无法保存界面语言。", "Не удалось сохранить язык интерфейса."));
    ImGui::Spacing();
    if (ImGui::BeginTabBar("SettingsTabs")) {
        if (ImGui::BeginTabItem(Label("AI settings###AISettings", "AI 设置###AISettings", "Настройки ИИ###AISettings"))) {
            DrawSettings();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(Label("Personal glossary###PersonalGlossary", "个人词库###PersonalGlossary", "Личный словарь###PersonalGlossary"))) {
            DrawGlossarySettings();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(Label("Shortcuts###Shortcuts", "快捷键###Shortcuts", "Сочетания клавиш###Shortcuts"))) {
            DrawShortcutSettings();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::PopID();
}

const char* ConfigureProviderHint()
{
    return Label("Configure AI in Nexus > Addons > Chat Translator.", "请在 Nexus 的 Chat Translator 插件配置中设置 AI。", "Настройте ИИ в Nexus > Addons > Chat Translator.");
}

const char* LinkPreviewLabel(bool chinese, const char* en, const char* zh, const char* ru)
{
    if (interfaceLanguage == InterfaceLanguage::Russian && HasInterfaceGlyph(L'Я')) return ru;
    return chinese ? zh : en;
}

const char* GameLinkType(uint8_t kind, bool chinese)
{
    switch (kind) {
    case 1: return LinkPreviewLabel(chinese, "Coins", "金币", "Монеты");
    case 2: return LinkPreviewLabel(chinese, "Item", "物品", "Предмет");
    case 3: return LinkPreviewLabel(chinese, "NPC message", "NPC 消息", "Сообщение НИП");
    case 4: return LinkPreviewLabel(chinese, "Map location", "地图地点", "Место на карте");
    case 5: return LinkPreviewLabel(chinese, "PvP match", "PvP 对局", "Матч PvP");
    case 6: return LinkPreviewLabel(chinese, "Skill", "技能", "Умение");
    case 7: return LinkPreviewLabel(chinese, "Trait", "特性", "Способность");
    case 8: return LinkPreviewLabel(chinese, "Character", "角色", "Персонаж");
    case 9: return LinkPreviewLabel(chinese, "Recipe", "配方", "Рецепт");
    case 10: return LinkPreviewLabel(chinese, "Skin", "皮肤", "Облик");
    case 11: return LinkPreviewLabel(chinese, "Outfit", "服装", "Костюм");
    case 12: return LinkPreviewLabel(chinese, "WvW objective", "世界之战目标", "Объект WvW");
    case 13: return LinkPreviewLabel(chinese, "Build template", "配装模板", "Шаблон сборки");
    case 14: return LinkPreviewLabel(chinese, "Achievement", "成就", "Достижение");
    case 15: return LinkPreviewLabel(chinese, "Wardrobe template", "衣柜模板", "Шаблон гардероба");
    case 16: return LinkPreviewLabel(chinese, "Travel template", "旅行模板", "Шаблон путешествия");
    default: return LinkPreviewLabel(chinese, "Game link", "游戏链接", "Игровая ссылка");
    }
}

void DrawLinkPreview(Entry& entry, ImVec2 origin, float wrapWidth)
{
    if (entry.linkPreviews.empty() || !ImGui::IsItemHovered()) return;
    const auto mouse = ImGui::GetMousePos();
    if (mouse.x < origin.x || mouse.y < origin.y) return;
    const auto* typeface = ImGui::GetFont();
    const float size = ImGui::GetFontSize();
    const float scale = size / typeface->FontSize;
    const std::string_view text = entry.message.text;
    const auto* start = text.data();
    const auto* end = start + text.size();
    const auto* line = start;
    float y = origin.y;
    // Match the wrapping used by TextWrapped and test only the line under the mouse.
    while (line < end) {
        const auto* newline = std::find(line, end, '\n');
        auto* lineEnd = typeface->CalcWordWrapPositionA(scale, line, newline, std::max(1.0f, wrapWidth));
        if (lineEnd == line && line != newline) {
            unsigned int codepoint = 0;
            lineEnd += std::max(1, ImTextCharFromUtf8(&codepoint, line, newline));
        }
        if (mouse.y < y + size) {
            const auto offset = static_cast<size_t>(line - start);
            const auto limit = static_cast<size_t>(lineEnd - start);
            const auto x = [&](size_t byte) { return origin.x + typeface->CalcTextSizeA(size, FLT_MAX, 0, line, start + byte).x; };
            for (const auto& link : entry.linkPreviews) {
                if (link.begin >= limit || link.end <= offset) continue;
                const float left = x(std::max(offset, link.begin));
                const float right = x(std::min(limit, link.end));
                if (mouse.x < left || mouse.x >= right) continue;
                ImGui::GetWindowDrawList()->AddLine({left, y + size}, {right, y + size}, ImGui::GetColorU32(ImGuiCol_Text));
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                const bool canLocate = link.pointId && gameWindow && CanLocateGameMapPoint();
                const auto pressed = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
                const ImRect hit{{left, y}, {right, y + size}};
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && hit.Contains(pressed)
                    && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left)) {
                    if (canLocate && !ImGui::GetIO().KeyShift) {
                        if (mapLinkAction.status != bridge::SendStatus::Pending) {
                            const bool queued = LocateGameMapPoint(gameWindow, link.pointId);
                            mapLinkAction = {entry.id, link.begin, queued ? bridge::SendStatus::Pending
                                : bridge::SendStatus::Unavailable, ImGui::GetTime()};
                        }
                    } else {
                        ImGui::SetClipboardText(link.code.c_str());
                        entry.lastCopiedLink = link.begin;
                        entry.linkCopiedAt = ImGui::GetTime();
                    }
                }
                const bool chinese = target <= 1;
                const auto& info = link.info.For(chinese);
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 350.0f);
                const auto* type = GameLinkType(link.kind, chinese);
                ImGui::TextColored({1.0f, 0.83f, 0.51f, 1.0f}, "%s", info.name.empty() ? type : info.name.c_str());
                if (!info.name.empty()) ImGui::TextDisabled("%s", type);
                if (link.kind == 13 && link.entityId >= 1 && link.entityId <= 9) {
                    static constexpr const char* professions[][3]{
                        {"Guardian", "守护者", "Страж"}, {"Warrior", "战士", "Воин"}, {"Engineer", "工程师", "Инженер"},
                        {"Ranger", "游侠", "Рейнджер"}, {"Thief", "潜行者", "Вор"}, {"Elementalist", "元素使", "Элементалист"},
                        {"Mesmer", "幻术师", "Месмер"}, {"Necromancer", "唤灵师", "Некромант"}, {"Revenant", "魂武者", "Ревенант"},
                    };
                    const auto& profession = professions[link.entityId - 1];
                    ImGui::TextUnformatted(LinkPreviewLabel(chinese, profession[0], profession[1], profession[2]));
                }
                if (!info.details.empty()) {
                    ImGui::Separator();
                    ImGui::TextUnformatted(info.details.c_str());
                } else if (const auto id = link.pointId ? link.pointId : link.kind != 13 ? link.entityId : 0) {
                    ImGui::TextDisabled("%s %u", LinkPreviewLabel(chinese, "Game ID", "游戏 ID", "ID в игре"), id);
                }
                const bool copied = link.begin == entry.lastCopiedLink && ImGui::GetTime() - entry.linkCopiedAt < 2.0;
                if (copied) ImGui::TextDisabled("%s", LinkPreviewLabel(chinese, "Game link copied", "已复制游戏代码", "Игровая ссылка скопирована"));
                else if (canLocate) {
                    const bool recentMapAction = mapLinkAction.entryId == entry.id && mapLinkAction.linkBegin == link.begin
                        && ImGui::GetTime() - mapLinkAction.changedAt < 2.0;
                    const char* hint = LinkPreviewLabel(chinese, "Click to locate on the game map · Shift+click to copy",
                        "点击在游戏地图定位 · Shift+点击复制", "Щелчок: показать на карте · Shift+щелчок: копировать");
                    if (recentMapAction && mapLinkAction.status == bridge::SendStatus::Pending)
                        hint = LinkPreviewLabel(chinese, "Sending map request…", "正在请求地图定位…", "Запрос на показ точки…");
                    else if (recentMapAction && mapLinkAction.status == bridge::SendStatus::Submitted)
                        hint = LinkPreviewLabel(chinese, "Map request sent", "已提交地图定位", "Запрос на показ точки отправлен");
                    else if (recentMapAction && mapLinkAction.status == bridge::SendStatus::Rejected)
                        hint = LinkPreviewLabel(chinese, "This point could not be located in the active map region · Shift+click to copy",
                            "当前地图区域无法定位此地点 · Shift+点击复制", "Точка вне доступной области карты · Shift+щелчок: копировать");
                    else if (recentMapAction)
                        hint = LinkPreviewLabel(chinese, "Map request unavailable · Shift+click to copy", "地图定位暂不可用 · Shift+点击复制", "Показ точки недоступен · Shift+щелчок: копировать");
                    ImGui::TextDisabled("%s", hint);
                } else ImGui::TextDisabled("%s", LinkPreviewLabel(chinese, "Click to copy game link", "点击复制游戏代码", "Щелчок: копировать игровую ссылку"));
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
                return;
            }
            return;
        }
        line = lineEnd;
        if (line != newline) while (line < newline && ImCharIsBlankA(*line)) ++line;
        if (line == newline && line != end) ++line;
        y += size;
    }
}

void DrawEntry(Entry& entry)
{
    const auto widthForRow = ImGui::GetContentRegionAvail().x;
    const uint64_t state = static_cast<uint64_t>(entry.failure) | (uint64_t{entry.pending} << 8)
        | (uint64_t{entry.queueFull} << 9) | (uint64_t{entry.linksPending} << 10) | (uint64_t{showOriginal} << 11);
    if (entry.rowHeight > 0 && entry.rowWidth == widthForRow && entry.rowFont == ImGui::GetFont()
        && entry.rowFontSize == ImGui::GetFontSize() && entry.rowState == state
        && !ImGui::GetCurrentContext()->LogEnabled
        && !ImGui::IsRectVisible({widthForRow, entry.rowHeight}) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        ImGui::Dummy({widthForRow, std::max(0.0f, entry.rowHeight - ImGui::GetStyle().ItemSpacing.y)});
        return;
    }
    const auto rowStart = ImGui::GetCursorPosY();
    const auto& message = entry.message;
    const auto& tab = kChannelStyles[static_cast<size_t>(message.channel)];
    const bool system = message.channel == Channel::System;
    FILETIME local{};
    SYSTEMTIME time{};
    const bool timed = FileTimeToLocalFileTime(&message.time, &local) && FileTimeToSystemTime(&local, &time)
        && time.wYear > 1601;
    char clock[6]{};
    if (timed) std::snprintf(clock, sizeof(clock), "%02u:%02u",
        static_cast<unsigned>(time.wHour), static_cast<unsigned>(time.wMinute));
    const auto channelLabel = message.channel == Channel::Guild ? GuildLabel(message.nativeChannel, message.guildTag)
        : std::string("[") + (system ? Label(tab.tag, "系统", "Система") : tab.tag) + "]";
    const auto header = channelLabel + (message.sender.empty() ? "" : " " + message.sender + ":");
    const std::string languageLabel = entry.translated.empty() ? ""
        : message.sender.empty() ? Label("Translation:", "译文:", "Перевод:") : message.sender + ":";
    const bool drawSource = showOriginal || entry.translated.empty();
    ImGui::PushID(static_cast<int>(entry.id));
    ImGui::BeginGroup();
    const float left = ImGui::GetCursorPosX();
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float clockWidth = timed ? ImGui::CalcTextSize(clock).x + gap : 0.0f;
    const float languageWidth = ImGui::CalcTextSize(languageLabel.c_str()).x;
    const float width = ImGui::GetContentRegionAvail().x;
    float headerWidth = 0;
    {
        const FontScope script(entry.senderKorean ? koreanFont.load() : nullptr);
        headerWidth = ImGui::CalcTextSize(header.c_str()).x;
    }
    const bool inlineSource = drawSource && clockWidth + headerWidth + gap < width * 0.68f;
    const float bodyX = left + std::max(inlineSource ? clockWidth + headerWidth + gap : 0.0f,
        languageLabel.empty() ? 0.0f : languageWidth + gap);
    if (timed) {
        ImGui::TextColored(kMuted, "%s", clock);
        ImGui::SameLine();
    }
    {
        const FontScope script(entry.senderKorean ? koreanFont.load() : nullptr);
        ImGui::PushStyleColor(ImGuiCol_Text, tab.color);
        ImGui::TextWrapped("%s", header.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, system ? tab.color : ImGui::GetStyleColorVec4(ImGuiCol_Text));
    if (drawSource) {
        if (inlineSource) ImGui::SameLine();
        ImGui::SetCursorPosX(bodyX);
        const FontScope script(entry.sourceKorean ? koreanFont.load() : nullptr);
        const auto wrapWidth = ImGui::GetContentRegionAvail().x;
        ImGui::TextWrapped("%s", message.text.c_str());
        DrawLinkPreview(entry, ImGui::GetItemRectMin(), wrapWidth);
    }
    if (!languageLabel.empty()) {
        ImGui::SetCursorPosX(bodyX - languageWidth - gap);
        ImGui::TextColored(kMuted, "%s", languageLabel.c_str());
        ImGui::SameLine();
        ImGui::SetCursorPosX(bodyX);
        const FontScope script(entry.translationKorean ? koreanFont.load() : nullptr);
        ImGui::TextWrapped("%s", entry.translated.c_str());
    }
    ImGui::PopStyleColor();
    if (entry.linksPending) ImGui::TextDisabled("%s", Label("Resolving game links…", "正在解析游戏链接…", "Обработка игровых ссылок…"));
    else if (entry.pending) ImGui::TextDisabled("%s", Label("Translating…", "翻译中…", "Перевод…"));
    else if (entry.queueFull) ImGui::TextDisabled("%s", Label("Queue full. Retry later.", "队列已满，稍后重试。", "Очередь заполнена. Повторите позже."));
    else if (*FailureLabel(entry.failure)) ImGui::TextDisabled("%s", FailureLabel(entry.failure));
    ImGui::EndGroup();
    if (ImGui::BeginPopupContextItem("MessageActions")) {
        if (ImGui::MenuItem(Label("Translate", "翻译", "Перевести"), nullptr, false,
            !provider.endpoint.empty() && message.hasBody && !entry.pending && !entry.linksPending))
            QueueTranslation(entry, false);
        if (!message.hasBody)
            ImGui::TextDisabled("%s", Label("Message body could not be identified.", "无法识别消息正文。", "Не удалось выделить текст сообщения."));
        else if (provider.endpoint.empty())
            ImGui::TextDisabled("%s", ConfigureProviderHint());
        if (ImGui::MenuItem(Label("Copy original", "复制原文", "Копировать оригинал")))
            ImGui::SetClipboardText(entry.rawText.empty() ? message.text.c_str() : entry.rawText.c_str());
        if (ImGui::MenuItem(Label("Copy translation", "复制译文", "Копировать перевод"), nullptr, false, !entry.translated.empty()))
            ImGui::SetClipboardText(entry.translated.c_str());
        if (!entry.linkPreviews.empty() && ImGui::BeginMenu(Label("Copy game link", "复制游戏代码", "Копировать игровую ссылку"))) {
            for (const auto& link : entry.linkPreviews) {
                ImGui::PushID(static_cast<int>(link.begin));
                const auto& name = link.info.LabelFor(interfaceLanguage == InterfaceLanguage::SimplifiedChinese);
                if (ImGui::MenuItem(name.empty() ? link.code.c_str() : name.c_str()))
                    ImGui::SetClipboardText(link.code.c_str());
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    entry.rowHeight = ImGui::GetCursorPosY() - rowStart;
    entry.rowWidth = widthForRow;
    entry.rowFont = ImGui::GetFont();
    entry.rowFontSize = ImGui::GetFontSize();
    entry.rowState = state;
}

const char* TranslationLanguageLabel(size_t index)
{
    static constexpr const char* russianNames[]{
        "Китайский (упр.)", "Китайский (трад.)", "Английский", "Японский", "Корейский",
        "Французский", "Немецкий", "Испанский", "Португальский", "Русский",
    };
    static_assert(std::size(russianNames) == kLanguages.size());
    const auto& language = kLanguages[index];
    return Label(language.label, language.nativeLabel, russianNames[index]);
}

bool DrawLanguage(const char* id, size_t& language, const char* preview = nullptr)
{
    bool changed = false;
    if (ImGui::BeginCombo(id, preview ? preview : TranslationLanguageLabel(language))) {
        for (size_t i = 0; i < kLanguages.size(); ++i) {
            const bool selected = i == language;
            if (ImGui::Selectable(TranslationLanguageLabel(i), selected) && !selected) {
                language = i;
                changed = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

const char* ScreenshotButtonLabel()
{
    return Label("Screenshot", "截图翻译", "Снимок");
}

float ButtonWidth(const char* label)
{
    return ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
}

const char* CompactLanguageLabel(size_t index)
{
    if (index == 0) return Label("Chinese (S)", "简体中文", "Китайский (упр.)");
    if (index == 1) return Label("Chinese (T)", "繁體中文", "Китайский (трад.)");
    return TranslationLanguageLabel(index);
}

float LanguageComboWidth(bool compact = false)
{
    float labelWidth = 0;
    for (size_t index = 0; index < kLanguages.size(); ++index) {
        const auto* label = compact ? CompactLanguageLabel(index) : TranslationLanguageLabel(index);
        labelWidth = std::max(labelWidth, ImGui::CalcTextSize(label).x);
    }
    return labelWidth + ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().FramePadding.x;
}

void DrawChatTools()
{
    if (ImGui::MenuItem(Label("Show original", "显示原文", "Показать оригинал"), nullptr, showOriginal)) showOriginal = !showOriginal;
    if (ImGui::MenuItem(Label("Jump to latest", "跳到最新", "К последним сообщениям"))) jumpToLatest = true;
    ImGui::Separator();
    ImGui::TextUnformatted(Label("Text size", "字号", "Размер текста"));
    ImGui::SameLine();
    if (ImGui::Button("-##TextSmaller")) SetTextScale(textScale - 10);
    ImGui::SameLine();
    char zoom[32]{};
    std::snprintf(zoom, sizeof(zoom), "%d%%##TextDefault", textScale);
    if (ImGui::Button(zoom, {ButtonWidth("200%"), 0})) SetTextScale(100);
    ImGui::SameLine();
    if (ImGui::Button("+##TextLarger")) SetTextScale(textScale + 10);
}

void DrawTitleBar(const char* title, float languageWidth)
{
    auto* draw = ImGui::GetWindowDrawList();
    ImDrawListSplitter layers;
    layers.Split(draw, 2);
    layers.SetCurrentChannel(draw, 1);
    const auto origin = ImGui::GetWindowPos();
    const auto width = ImGui::GetWindowWidth();
    const auto caption = ImGui::GetCursorScreenPos();
    const auto& style = ImGui::GetStyle();
    const float frameHeight = ImGui::GetFrameHeight();
    const float right = ImGui::GetContentRegionMax().x;
    const auto fitsOnLine = [&](float controlsWidth) {
        return ImGui::GetItemRectMax().x + style.ItemSpacing.x + controlsWidth <= origin.x + right;
    };
    const auto place = [&](float controlWidth) {
        if (fitsOnLine(controlWidth)) ImGui::SameLine();
    };
    const auto checkboxWidth = [&](const char* label) {
        return frameHeight + style.ItemInnerSpacing.x + ImGui::CalcTextSize(label).x;
    };
    ImGui::InvisibleButton("##ChatTitleDrag", {ButtonWidth(title), frameHeight});
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) ImGui::StartMouseMovingWindow(ImGui::GetCurrentWindow());
    draw->AddText({caption.x + style.FramePadding.x, caption.y + style.FramePadding.y}, ImGui::GetColorU32(ImGuiCol_Text), title);
    languageWidth = std::min(languageWidth, std::max(frameHeight, origin.x + right - caption.x));
    place(languageWidth);
    ImGui::SetNextItemWidth(languageWidth);
    DrawLanguage("##TargetLanguage", target, CompactLanguageLabel(target));
    const auto* autoLabel = Label("Auto", "自动", "Авто");
    place(checkboxWidth(autoLabel));
    bool requested = automatic;
    if (ImGui::Checkbox(autoLabel, &requested)) {
        SetAutomatic(requested);
        if (requested && provider.endpoint.empty() && api->GUI_SendAlert) api->GUI_SendAlert(ConfigureProviderHint());
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", provider.endpoint.empty() ? ConfigureProviderHint() :
            Label("Send new chat text to the configured AI. Whispers are manual.", "自动发送新消息正文到 AI。密语逐条翻译。", "Новые сообщения отправляются выбранному сервису ИИ. Личные сообщения переводятся вручную."));
    const auto* screenshotLabel = ScreenshotButtonLabel();
    place(ButtonWidth(screenshotLabel));
    if (ImGui::Button(screenshotLabel)) requestScreenshot = true;
    if (ImGui::IsItemHovered()) {
        const auto shortcut = ActiveShortcuts()[1];
        if (shortcut) ImGui::SetTooltip("%s (%s)", screenshotLabel, ShortcutText(shortcut).c_str());
        else ImGui::SetTooltip("%s", Label("Screenshot translation (default Alt+Shift+S)", "截图翻译（默认 Alt+Shift+S）", "Перевод снимка экрана (по умолчанию Alt+Shift+S)"));
    }
    const float endControlsWidth = 3 * frameHeight + 2 * style.ItemSpacing.x;
    const float toolsX = right - endControlsWidth;
    if (fitsOnLine(endControlsWidth)) {
        const float start = ImGui::GetItemRectMax().x + style.ItemSpacing.x;
        const float dragWidth = origin.x + toolsX - style.ItemSpacing.x - start;
        if (dragWidth > 0) {
            ImGui::SameLine();
            ImGui::InvisibleButton("##ChatTitleSpace", {dragWidth, frameHeight});
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) ImGui::StartMouseMovingWindow(ImGui::GetCurrentWindow());
        }
        ImGui::SameLine(toolsX);
    } else ImGui::SetCursorPosX(toolsX);
    if (ImGui::Button("…##ChatTools", {frameHeight, frameHeight})) ImGui::OpenPopup("ChatTools");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Label("Chat tools", "聊天工具", "Действия с чатом"));
    ImGui::SameLine(right - 2 * frameHeight - style.ItemSpacing.x);
    if (ImGui::Button("×##CloseChat", {frameHeight, frameHeight})) visible = false;
    ImGui::SameLine(right - frameHeight);
    ImGui::InvisibleButton("##ChatDragHandle", {frameHeight, frameHeight});
    const bool gripHovered = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) ImGui::StartMouseMovingWindow(ImGui::GetCurrentWindow());
    if (gripHovered || ImGui::GetCurrentContext()->MovingWindow == ImGui::GetCurrentWindow())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    const auto grip = ImGui::GetItemRectMin();
    if (gripHovered)
        draw->AddRectFilled(grip, ImGui::GetItemRectMax(), ImGui::GetColorU32(ImGuiCol_ButtonHovered), style.FrameRounding);
    const ImVec2 center{grip.x + frameHeight / 2, grip.y + frameHeight / 2};
    const float spacing = frameHeight * 0.19f;
    for (int row = -1; row <= 1; ++row) {
        for (float column : {-0.5f, 0.5f})
            draw->AddCircleFilled({center.x + column * spacing, center.y + row * spacing},
                frameHeight * 0.065f, ImGui::GetColorU32(ImGuiCol_Text));
    }
    if (gripHovered) ImGui::SetTooltip("%s", Label("Drag to move", "按住拖动窗口", "Перетащите окно"));
    layers.SetCurrentChannel(draw, 0);
    const ImVec2 headerEnd{origin.x + width - 1, ImGui::GetCursorScreenPos().y};
    const ImVec2 headerStart{origin.x + 1, origin.y + 1};
    draw->PushClipRect(headerStart, headerEnd);
    draw->AddRectFilled(headerStart, headerEnd, ImGui::GetColorU32(
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) ? ImGuiCol_TitleBgActive : ImGuiCol_TitleBg));
    draw->PopClipRect();
    layers.Merge(draw);
    if (ImGui::BeginPopup("ChatTools")) {
        DrawChatTools();
        ImGui::EndPopup();
    }
}

bool ActionButton(const char* label, bool enabled, ImVec2 size = {})
{
    if (enabled) return ImGui::Button(label, size);
    ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.5f);
    ImGui::ButtonEx(label, size, ImGuiButtonFlags_Disabled);
    ImGui::PopStyleVar();
    ImGui::PopItemFlag();
    return false;
}

bool ScreenshotHasArea(const ImageBox& box)
{
    return box.Width() > 0 && box.Height() > 0;
}

bool ScreenshotKeyPressed(ImGuiKey key)
{
    const int index = ImGui::GetKeyIndex(key);
    return index >= 0 && ImGui::IsKeyPressed(index, false);
}

void QueueScreenshot()
{
    ClearScreenshotResult();
    const auto id = ++nextId;
    Job job{id, provider, screenshot.language, {}, false};
    job.screenshot = {screenshotFrame.Pixels(), screenshot.crop};
    if (screenshotWorker->Enqueue(std::move(job))) screenshot.job = screenshot.inFlight = id;
}

bool DrawScreenshotBlocks(ImDrawList& draw, float sx, float sy)
{
    bool allPlaced = true;
    const ImVec2 clipMin{screenshot.crop.left * sx, screenshot.crop.top * sy};
    const ImVec2 clipMax{screenshot.crop.right * sx, screenshot.crop.bottom * sy};
    draw.PushClipRect(clipMin, clipMax, true);
    for (const auto& block : screenshot.result.blocks) {
        const auto& box = block.box;
        const ImVec2 start{box.left * sx, box.top * sy};
        const ImVec2 end{box.right * sx, box.bottom * sy};
        const float width = end.x - start.x - 4;
        const float height = end.y - start.y;
        if (width < 10 || height < 11) {
            allPlaced = false;
            continue;
        }
        auto* typeface = ImGui::GetFont();
        if (const auto script = koreanFont.load(); script && ContainsHangul(block.text)) typeface = script;
        float fontSize = std::min(ImGui::GetFontSize(), height);
        while (fontSize > 11 && typeface->CalcTextSizeA(fontSize, FLT_MAX, width, block.text.c_str()).y > height)
            fontSize = std::max(11.0f, fontSize - 1);
        if (typeface->CalcTextSizeA(fontSize, FLT_MAX, width, block.text.c_str()).y > height) {
            allPlaced = false;
            continue;
        }
        draw.AddRectFilled(start, end, IM_COL32(23, 22, 18, 255), 1);
        const ImVec4 clip{start.x + 2, start.y, end.x - 2, end.y};
        draw.AddText(typeface, fontSize, {start.x + 2, start.y}, IM_COL32(255, 244, 219, 255), block.text.c_str(),
            nullptr, width, &clip);
    }
    draw.PopClipRect();
    return allPlaced;
}

struct ScreenshotToolbarLabels {
    const char* translate = Label("Translate", "翻译选区", "Перевести область");
    const char* close = Label("Close", "关闭", "Закрыть");
    const char* view = screenshot.original ? Label("View translation", "显示译文", "Показать перевод")
                                           : Label("View original", "显示原图", "Показать снимок");
    const char* copy = Label("Copy", "复制译文", "Копировать");
    const char* text = Label("Text", "全文", "Весь текст");

    float Width(float languageWidth) const
    {
        return languageWidth + ButtonWidth(translate) + ButtonWidth(close) + ButtonWidth(view) + ButtonWidth(copy)
            + ButtonWidth(text) + 5 * ImGui::GetStyle().ItemSpacing.x + 16;
    }
};

void DrawScreenshotToolbar(ImVec2 position, ImVec2 size, float languageWidth, bool wrap, bool allPlaced,
    const ScreenshotToolbarLabels& labels)
{
    ImGui::SetCursorScreenPos(position);
    if (ImGui::BeginChild("ScreenshotToolbar", size, true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::SetNextItemWidth(languageWidth);
        if (DrawLanguage("##ScreenshotLanguage", screenshot.language)) ClearScreenshotResult();
        ImGui::SameLine();
        const bool ready = ScreenshotHasArea(screenshot.crop) && !screenshot.inFlight && !provider.endpoint.empty();
        const bool submit = ActionButton(labels.translate, ready);
        if (submit || (ready && ScreenshotKeyPressed(ImGuiKey_Enter)
            && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)))
            QueueScreenshot();
        ImGui::SameLine();
        if (ImGui::Button(labels.close)) CloseScreenshot();
        if (!screenshot.result.text.empty()) {
            if (!wrap) ImGui::SameLine();
            if (ImGui::Button(labels.view)) screenshot.original = !screenshot.original;
            ImGui::SameLine();
            if (ImGui::Button(labels.copy)) ImGui::SetClipboardText(screenshot.result.text.c_str());
            ImGui::SameLine();
            if (ImGui::Button(labels.text)) ImGui::OpenPopup("ScreenshotText");
            if (ImGui::BeginPopup("ScreenshotText")) {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(420.0f, screenshot.display.x - 44));
                ImGui::TextUnformatted(screenshot.result.text.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndPopup();
            }
        }
        const char* status = Label("Drag to select text in the captured frame.", "拖动框选需要翻译的文字。", "Выделите на снимке область с текстом.");
        if (ScreenshotHasArea(screenshot.crop))
            status = provider.endpoint.empty() ? Label("Configure AI in Nexus.", "请在 Nexus 配置 AI。", "Настройте ИИ в Nexus.")
                                               : Label("Only this selection is sent to the model.", "仅将选区发送给模型。", "Модель получит только выделенную область.");
        if (screenshot.tooSmall) status = Label("The selection is too small.", "选区太小。", "Выделенная область слишком мала.");
        else if (screenshot.job) status = Label("Translating screenshot…", "正在翻译截图…", "Перевод снимка…");
        else if (screenshot.inFlight) status = Label("The previous request is still finishing.", "上次请求仍在进行。", "Предыдущий запрос ещё выполняется.");
        else if (*FailureLabel(screenshot.result.failure)) status = FailureLabel(screenshot.result.failure);
        else if (!screenshot.result.text.empty() && !allPlaced)
            status = Label("Open Text to read all translated content.", "可打开「全文」查看全部译文。", "Нажмите «Весь текст», чтобы прочитать перевод целиком.");
        ImGui::TextWrapped("%s", status);
    }
    ImGui::EndChild();
}

void DrawScreenshot()
{
    const auto size = ImGui::GetIO().DisplaySize;
    const auto& pixels = *screenshotFrame.Pixels();
    const bool firstFrame = screenshot.display.x == 0;
    if (size.x < 320 || size.y < 200 || (!firstFrame && (screenshot.display.x != size.x || screenshot.display.y != size.y))) {
        CloseScreenshot();
        if (api->GUI_SendAlert) api->GUI_SendAlert(Label("Game window changed. Capture it again.", "窗口大小变化，请重新截图。", "Размер окна игры изменился. Сделайте новый снимок."));
        return;
    }
    const bool popup = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (!popup && ScreenshotKeyPressed(ImGuiKey_Escape)) {
        CloseScreenshot();
        return;
    }
    screenshot.display = size;
    ImGui::CaptureKeyboardFromApp();
    const float sx = size.x / pixels.width;
    const float sy = size.y / pixels.height;
    const float toolbarWidth = std::min(520.0f, size.x - 16);
    const float languageWidth = std::max(104.0f, LanguageComboWidth());
    const ScreenshotToolbarLabels labels;
    const bool wrapToolbar = toolbarWidth < std::max(470.0f + (languageWidth - 104.0f), labels.Width(languageWidth));
    const float toolbarHeight = ImGui::GetFrameHeightWithSpacing() * (wrapToolbar ? 3 : 2) + 21;
    ImVec2 toolbar{8, 8};
    if (ScreenshotHasArea(screenshot.crop)) {
        const float below = screenshot.crop.bottom * sy + 6;
        toolbar.x = std::clamp(screenshot.crop.right * sx - toolbarWidth, 8.0f, size.x - toolbarWidth - 8);
        toolbar.y = below + toolbarHeight < size.y - 8 ? below : std::max(8.0f, screenshot.crop.top * sy - toolbarHeight - 6);
    }
    if (firstFrame) ImGui::SetNextWindowFocus();
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, {0.12f, 0.10f, 0.075f, 1});
    if (ImGui::Begin("###TyriaAtlasScreenshot", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
        | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings)) {
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddImage(screenshotFrame.View(), {0, 0}, size);
        const auto& mouse = ImGui::GetIO().MousePos;
        const bool atToolbar = mouse.x >= toolbar.x && mouse.x < toolbar.x + toolbarWidth
            && mouse.y >= toolbar.y && mouse.y < toolbar.y + toolbarHeight;
        const auto pixelX = [&] { return static_cast<int>(std::clamp(mouse.x / sx, 0.0f, static_cast<float>(pixels.width))); };
        const auto pixelY = [&] { return static_cast<int>(std::clamp(mouse.y / sy, 0.0f, static_cast<float>(pixels.height))); };
        if (!popup && !atToolbar && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0)) {
            screenshot.anchorX = pixelX();
            screenshot.anchorY = pixelY();
            screenshot.dragging = true;
            screenshot.tooSmall = false;
        }
        if (screenshot.dragging) {
            const int x = pixelX(), y = pixelY();
            screenshot.drag = {std::min(x, screenshot.anchorX), std::min(y, screenshot.anchorY),
                std::max(x, screenshot.anchorX), std::max(y, screenshot.anchorY)};
            if (!ImGui::IsMouseDown(0)) {
                screenshot.dragging = false;
                screenshot.tooSmall = screenshot.drag.Width() * sx < 12 || screenshot.drag.Height() * sy < 12;
                if (!screenshot.tooSmall) {
                    screenshot.crop = screenshot.drag;
                    ClearScreenshotResult();
                }
            }
        }
        const auto& box = screenshot.dragging ? screenshot.drag : screenshot.crop;
        const auto shade = IM_COL32(0, 0, 0, 170);
        if (ScreenshotHasArea(box)) {
            const ImVec2 start{box.left * sx, box.top * sy};
            const ImVec2 end{box.right * sx, box.bottom * sy};
            draw->AddRectFilled({0, 0}, {size.x, start.y}, shade);
            draw->AddRectFilled({0, end.y}, size, shade);
            draw->AddRectFilled({0, start.y}, {start.x, end.y}, shade);
            draw->AddRectFilled({end.x, start.y}, {size.x, end.y}, shade);
            draw->AddRect(start, end, IM_COL32(255, 213, 130, 255));
        } else {
            draw->AddRectFilled({0, 0}, size, shade);
        }
        if (!screenshot.dragging) {
            const bool allPlaced = !screenshot.original ? DrawScreenshotBlocks(*draw, sx, sy) : true;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8, 6});
            DrawScreenshotToolbar(toolbar, {toolbarWidth, toolbarHeight}, languageWidth, wrapToolbar, allPlaced, labels);
            ImGui::PopStyleVar();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

constexpr float kComposerComboWidth = 152;

const char* ComposeLanguageLabel() { return Label("To", "译为", "Язык"); }
const char* ComposeDestinationLabel() { return Label("Send to", "发送到", "Канал"); }
const char* WhisperRecipientHint() { return Label("Character or account", "角色名或账号名", "Имя персонажа или аккаунта"); }
const char* SendOriginalLabel() { return Label("Send original", "发送原文", "Отправить оригинал"); }
const char* SendTranslationLabel() { return Label("Send translation", "发送译文", "Отправить перевод"); }
const char* SendFailedLabel() { return Label("Failed", "提交失败", "Ошибка"); }
const char* SendRejectedLabel() { return Label("Unavailable", "不可用", "Недоступно"); }
const char* CopyTranslationLabel() { return Label("Copy", "复制译文", "Копировать"); }

const char* SendStatusLabel(bridge::SendStatus status)
{
    switch (status) {
    case bridge::SendStatus::Pending: return Label("Submitting…", "提交中", "Отправка…");
    case bridge::SendStatus::Submitted: return Label("Submitted", "已提交", "Отправлено");
    case bridge::SendStatus::Unavailable: return SendFailedLabel();
    case bridge::SendStatus::Rejected: return SendRejectedLabel();
    default: return nullptr;
    }
}

void DrawEmoteMenu(float width, const char* status)
{
    using bridge::SendStatus;
    const bool available = gameWindow && CanSendGameEmote();
    const bool enabled = available && composer.sendStatus != SendStatus::Pending && composer.committing == ComposerAction::None;
    const auto button = std::string(Label("Emotes", "表情", "Эмоции")) + "###EmoteMenu";
    const bool opened = ActionButton(button.c_str(), enabled, {width, 0});
    if (opened) {
        composer.emoteSearch.fill(0);
        ImGui::OpenPopup("Emotes");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", !available ? Label("Emotes unavailable. Restart the game after updating the plugin.",
            "表情暂不可用。刚更新插件时，请完整重启游戏。",
            "Эмоции недоступны. Перезапустите игру после обновления плагина.")
            : status ? status : Label("Send to Say (nearby)", "发送到附近（Say）", "Отправить в локальный чат (Say)"));
    }
    if (!ImGui::IsPopupOpen("Emotes")) return;
    const auto display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({std::min(320.0f, display.x), 0});
    if (!ImGui::BeginPopup("Emotes")) return;
    if (opened) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool edited = ImGui::InputTextWithHint("##EmoteSearch", Label("Search emotes", "搜索表情", "Поиск эмоций"),
        composer.emoteSearch.data(), composer.emoteSearch.size());
    ImGui::TextDisabled(Label("Say  ·  %zu default  /  %zu unlockable", "附近（Say） · 默认 %zu 个 / 需解锁 %zu 个", "Say  ·  %zu обычных  /  %zu открываемых"),
        kDefaultEmoteCount, std::size(kEmotes) - kDefaultEmoteCount);
    const std::string_view query(composer.emoteSearch.data());
    const auto contains = [&](std::string_view value) {
        const auto lower = [](unsigned char byte) { return byte >= 'A' && byte <= 'Z' ? byte + ('a' - 'A') : byte; };
        return query.empty() || std::search(value.begin(), value.end(), query.begin(), query.end(),
            [&](unsigned char left, unsigned char right) { return lower(left) == lower(right); }) != value.end();
    };
    const auto russianQuery = Wide(query);
    const auto containsRussian = [&](std::string_view value) {
        const auto name = Wide(value);
        return std::search(name.begin(), name.end(), russianQuery.begin(), russianQuery.end(), [](wchar_t left, wchar_t right) {
            return CompareStringOrdinal(&left, 1, &right, 1, TRUE) == CSTR_EQUAL;
        }) != name.end();
    };
    const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
    ImGui::BeginChild("EmoteList", {0, std::clamp(display.y * 0.5f, 2 * rowHeight, 12 * rowHeight)});
    if (edited || opened) ImGui::SetScrollY(0);
    bool found = false;
    bool unlockableGroup = false;
    for (size_t i = 0; i < std::size(kEmotes); ++i) {
        const auto& emote = kEmotes[i];
        const auto command = Utf8(emote.command);
        if (!contains(command) && !contains(emote.english) && !contains(emote.chinese) && !contains(emote.aliases)
            && !containsRussian(emote.russian)) continue;
        const bool unlockable = i >= kDefaultEmoteCount;
        if (!found || unlockable != unlockableGroup) {
            if (found) ImGui::Separator();
            ImGui::TextDisabled("%s", unlockable ? Label("Requires unlock", "需解锁", "Нужно открыть") : Label("Default emotes", "默认表情", "Стандартные эмоции"));
            unlockableGroup = unlockable;
        }
        found = true;
        const auto label = std::string(Label(emote.english, emote.chinese, emote.russian)) + "  " + command;
        const bool duplicate = composer.lastDestination == kEmoteDestination && composer.lastSent == command
            && composer.sendStatus == SendStatus::Submitted && GetTickCount64() - composer.submittedAt < 1000;
        const auto flags = enabled && !duplicate ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled;
        if (ImGui::Selectable(label.c_str(), false, flags)) {
            composer.lastDestination = kEmoteDestination;
            composer.lastSent = command;
            composer.sendStatus = SendGameEmote(gameWindow, i) ? SendStatus::Pending : SendStatus::Unavailable;
            ImGui::CloseCurrentPopup();
        }
    }
    if (!found) ImGui::TextDisabled("%s", Label("No matching emotes", "没有匹配的表情", "Эмоции не найдены"));
    ImGui::EndChild();
    ImGui::EndPopup();
}

float ComposerCopyWidth() { return std::max(ButtonWidth(CopyTranslationLabel()), ButtonWidth(Label("Copied", "已复制", "Скопировано"))); }

float ComposerLabelWidth()
{
    return std::max(ImGui::CalcTextSize(ComposeLanguageLabel()).x, ImGui::CalcTextSize(ComposeDestinationLabel()).x);
}

float ComposerComboWidth(float width)
{
    return std::clamp(width - ComposerLabelWidth() - ImGui::GetStyle().ItemSpacing.x,
        ImGui::GetFrameHeight(), kComposerComboWidth);
}

void ComposerSameLine(float nextWidth)
{
    const auto right = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + nextWidth <= right) ImGui::SameLine();
}

void DrawComposerComboLabel(const char* label, float comboWidth)
{
    const float start = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(start + ComposerLabelWidth(), ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(comboWidth);
}

float RecipientWidth(float width)
{
    return std::min(ButtonWidth(WhisperRecipientHint()),
        std::max(1.0f, width - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x));
}

const char* ComposerSendLabel(const char* label, const char* compact)
{
    const float width = ImGui::GetContentRegionMax().x - ImGui::GetWindowContentRegionMin().x;
    return ButtonWidth(label) <= width ? label : compact;
}

int ComposerRows(float width)
{
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float combo = ComposerLabelWidth() + spacing + ComposerComboWidth(width);
    const auto rows = [&](std::initializer_list<float> items) {
        float used = 0;
        int count = 1;
        for (const float item : items) {
            if (!item) continue;
            if (!used) used = item;
            else if (used + spacing + item <= width) used += spacing + item;
            else { ++count; used = item; }
        }
        return count;
    };
    const float recipient = composer.destination == bridge::kWhisperChannel ? RecipientWidth(width) + spacing + ImGui::GetFrameHeight() : 0;
    const float status = std::max({ImGui::CalcTextSize(SendFailedLabel()).x, ImGui::CalcTextSize(SendRejectedLabel()).x,
        ImGui::CalcTextSize(Label("Submitting…", "提交中", "Отправка…")).x, ImGui::CalcTextSize(Label("Submitted", "已提交", "Отправлено")).x});
    return rows({combo, ButtonWidth(Label("Translate", "翻译", "Перевести")), ComposerCopyWidth()})
        + rows({combo, recipient, ButtonWidth(ComposerSendLabel(SendOriginalLabel(), Label("Original", "Original", "Оригинал"))),
            ButtonWidth(ComposerSendLabel(SendTranslationLabel(), Label("Translation", "Translation", "Перевод"))), status});
}

void DrawChatDestination(float width, float comboWidth)
{
    struct Destination { uint32_t channel; const char* en; const char* zh; const char* ru; };
    static constexpr Destination destinations[]{
        {bridge::kSayChannel, "Nearby", "附近", "Рядом"}, {36, "Map", "地图", "Карта"}, {37, "Party", "队伍", "Группа"}, {38, "Squad", "团队", "Отряд"},
        {40, "Team", "阵营", "Команда"}, {18, "Guild 1", "公会 G1", "Гильдия 1"}, {19, "Guild 2", "公会 G2", "Гильдия 2"},
        {20, "Guild 3", "公会 G3", "Гильдия 3"}, {21, "Guild 4", "公会 G4", "Гильдия 4"}, {22, "Guild 5", "公会 G5", "Гильдия 5"}, {23, "Guild 6", "公会 G6", "Гильдия 6"},
        {bridge::kWhisperChannel, "Whisper", "密语", "Личное сообщение"},
    };
    const auto selected = std::ranges::find(destinations, composer.destination, &Destination::channel);
    const auto* destinationLabel = selected == std::end(destinations) ? Label("Choose channel", "选择频道", "Выберите канал")
        : Label(selected->en, selected->zh, selected->ru);
    DrawComposerComboLabel(ComposeDestinationLabel(), comboWidth);
    if (ImGui::BeginCombo("##ChatDestination", destinationLabel, ImGuiComboFlags_HeightLargest)) {
        for (const auto& destination : destinations) {
            if (ImGui::Selectable(Label(destination.en, destination.zh, destination.ru), composer.destination == destination.channel))
                composer.destination = destination.channel;
        }
        ImGui::EndCombo();
    }
    if (composer.destination != bridge::kWhisperChannel) return;
    const auto recipientWidth = RecipientWidth(width);
    ComposerSameLine(recipientWidth + ImGui::GetStyle().ItemSpacing.x + ImGui::GetFrameHeight());
    ImGui::BeginGroup();
    ImGui::SetNextItemWidth(recipientWidth);
    ImGui::InputTextWithHint("##WhisperRecipient", WhisperRecipientHint(),
        composer.recipient.data(), composer.recipient.size());
    ImGui::SameLine();
    if (ImGui::BeginCombo("##RecentRecipients", nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_HeightRegular)) {
        std::array<std::string_view, 16> recent{};
        size_t count = 0;
        for (auto entry = history.rbegin(); entry != history.rend() && count < recent.size(); ++entry) {
            const auto& name = entry->message.recipient;
            const auto end = recent.begin() + count;
            if (name.empty() || std::find(recent.begin(), end, name) != end) continue;
            recent[count++] = name;
            const FontScope script(ContainsHangul(name) ? koreanFont.load() : nullptr);
            if (ImGui::Selectable(name.c_str(), name == composer.recipient.data()))
                strcpy_s(composer.recipient.data(), composer.recipient.size(), name.c_str());
        }
        if (!count) ImGui::TextDisabled("%s", Label("No recent players", "暂无最近聊天的玩家", "Недавних собеседников нет"));
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Label("Recent players", "最近聊天的玩家", "Недавние собеседники"));
    ImGui::EndGroup();
}

bool RunComposerAction(ComposerAction action, ComposerAction completed, bool clicked)
{
    if (!visible) return false;
    if (action == completed) return true;
    if (!clicked || composer.committing != ComposerAction::None) return false;
    if (!ime.Commit(action)) return false;
    composer.committing = action;
    composer.actionLanguage = composer.language;
    composer.actionDestination = composer.destination;
    composer.actionRecipient = composer.recipient.data();
    return false;
}

void DrawChatSendActions(std::string_view source, std::string_view translated, ComposerAction completed)
{
    using bridge::SendStatus;
    const auto destination = composer.destination;
    const bool whisper = destination == bridge::kWhisperChannel;
    const bool available = gameWindow && CanSendGameChat(destination);
    const auto send = [&](std::string_view text, const char* label, const char* emptyHint, ComposerAction action) {
        auto message = whisper ? BuildWhisperCommand(composer.recipient.data(), text) : BuildChannelMessage(text);
        const bool duplicate = composer.sendStatus == SendStatus::Submitted && destination == composer.lastDestination
            && message == composer.lastSent && GetTickCount64() - composer.submittedAt < 1000;
        const bool enabled = available && !message.empty() && composer.sendStatus != SendStatus::Pending && !duplicate;
        ComposerSameLine(ButtonWidth(label));
        const bool clicked = ActionButton(label, enabled && composer.committing == ComposerAction::None);
        const bool destinationMatches = destination == composer.actionDestination && (!whisper || composer.actionRecipient == composer.recipient.data());
        if (RunComposerAction(action, enabled && destinationMatches ? completed : ComposerAction::None, clicked)) {
            composer.lastDestination = destination;
            composer.sendStatus = SendGameChat(gameWindow, destination, message) ? SendStatus::Pending : SendStatus::Unavailable;
            composer.lastSent = std::move(message);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            const char* hint = !destination ? Label("Choose a channel first.", "请先选择频道。", "Сначала выберите канал.")
                : !available ? Label("Direct sending is unavailable for this channel.", "当前客户端暂不可发送到这个频道。", "В этот канал сейчас нельзя отправлять сообщения напрямую.")
                : text.empty() ? emptyHint
                : whisper && !composer.recipient.front() ? Label("Choose or enter a recipient.", "请选择或填写收件人。", "Выберите или введите получателя.")
                : message.empty() ? Label("Check the recipient and message format or length.", "请检查收件人、消息格式或长度。", "Проверьте получателя, формат и длину сообщения.") : nullptr;
            if (hint) ImGui::SetTooltip("%s", hint);
        }
    };
    send(source, ComposerSendLabel(SendOriginalLabel(), Label("Original", "Original", "Оригинал")), Label("Enter a message first.", "请先输入要发送的文字。", "Сначала введите сообщение."),
        ComposerAction::SendOriginal);
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
    send(translated, ComposerSendLabel(SendTranslationLabel(), Label("Translation", "Translation", "Перевод")), Label("Translate the current draft first.", "请先翻译当前草稿。", "Сначала переведите текущий черновик."),
        ComposerAction::SendTranslation);
    ImGui::PopStyleColor();
    if (composer.lastDestination != destination) return;
    if (const auto* status = SendStatusLabel(composer.sendStatus)) {
        ComposerSameLine(ImGui::CalcTextSize(status).x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", status);
        if (composer.sendStatus == SendStatus::Rejected && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", Label("Channel or recipient unavailable", "频道或收件人不可用", "Канал или получатель недоступен"));
    }
}

void DrawComposer(float draftHeight)
{
    ComposerAction completed = ComposerAction::None;
    if (ime.ReadDraft(composer.draft.data(), composer.draft.size(), &completed)) composer.ClearResult();
    if (completed != ComposerAction::None) {
        const auto requested = std::exchange(composer.committing, ComposerAction::None);
        if (requested == ComposerAction::None ? completed != ComposerAction::Translate
            : completed != requested || composer.language != composer.actionLanguage)
            completed = ComposerAction::None;
    }
    const auto width = ImGui::GetContentRegionAvail().x;
    const auto comboWidth = ComposerComboWidth(width);
    ImGui::SetWindowFontScale(textScale / 100.0f);
    // ImGui 1.80 exposes the multiline field with a placeholder through InputTextEx.
    if (ImGui::InputTextEx("##ComposeDraft", Label("Type a message to translate", "输入要翻译的文字", "Введите текст для перевода"),
        composer.draft.data(), static_cast<int>(composer.draft.size()),
        {ImGui::GetContentRegionAvail().x, draftHeight}, ImGuiInputTextFlags_Multiline | ImGuiInputTextFlags_ReadOnly)) {
        composer.ClearResult();
    }
    const bool activateDraft = std::exchange(focusComposer, false) || ImGui::IsItemClicked() || ImGui::IsItemActivated();
    ime.Edit(composer.draft.data(), activateDraft, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    ImGui::SetWindowFontScale(1.0f);
    DrawComposerComboLabel(ComposeLanguageLabel(), comboWidth);
    if (DrawLanguage("##ComposeLanguage", composer.language, CompactLanguageLabel(composer.language))) {
        composer.ClearResult();
        completed = ComposerAction::None;
    }

    const std::string_view source(composer.draft.data());
    const bool hasDraft = source.find_first_not_of(" \r\n\t") != std::string_view::npos;
    const bool canTranslate = hasDraft && !composer.pending && !provider.endpoint.empty();
    const auto* translateLabel = Label("Translate", "翻译", "Перевести");
    ComposerSameLine(ButtonWidth(translateLabel));
    const bool clicked = ActionButton(translateLabel, canTranslate && composer.committing == ComposerAction::None);
    if (canTranslate && RunComposerAction(ComposerAction::Translate, completed, clicked)) {
        composer.ClearResult();
        const auto id = ++nextId;
        composer.queueFull = !worker->Enqueue({id, provider, composer.language, std::string(source), false});
        if (!composer.queueFull) composer.pending = id;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Label("Translate draft (Ctrl+Enter)", "翻译草稿（Ctrl+Enter）", "Перевести черновик (Ctrl+Enter)"));
    ComposerSameLine(ComposerCopyWidth());
    const auto& translated = composer.result.text;
    const auto copy = std::string(composer.copied ? Label("Copied", "已复制", "Скопировано") : CopyTranslationLabel()) + "###ComposeCopy";
    const bool copyClicked = ActionButton(copy.c_str(), !translated.empty() && composer.committing == ComposerAction::None,
        {ComposerCopyWidth(), 0});
    if (!translated.empty() && RunComposerAction(ComposerAction::CopyTranslation, completed, copyClicked)) {
        ImGui::SetClipboardText(translated.c_str());
        composer.copied = true;
    }
    DrawChatDestination(width, comboWidth);
    DrawChatSendActions(source, translated, completed);

    const char* status = Label("Translate to preview your message.", "翻译后在这里预览译文。", "Переведите сообщение, чтобы увидеть результат.");
    if (provider.endpoint.empty()) status = ConfigureProviderHint();
    else if (composer.pending) status = Label("Translating…", "翻译中…", "Перевод…");
    else if (composer.queueFull) status = Label("Queue full. Retry later.", "队列已满，稍后重试。", "Очередь заполнена. Повторите позже.");
    else if (*FailureLabel(composer.result.failure)) status = FailureLabel(composer.result.failure);
    ImGui::BeginChild("ComposePreview", {0, 0});
    ImGui::SetWindowFontScale(textScale / 100.0f);
    if (translated.empty()) {
        ImGui::PushTextWrapPos();
        ImGui::TextDisabled("%s", status);
        ImGui::PopTextWrapPos();
    } else {
        const FontScope script(ContainsHangul(translated) ? koreanFont.load() : nullptr);
        ImGui::TextWrapped("%s", translated.c_str());
    }
    ImGui::EndChild();
}

void SyncTabs()
{
    const auto now = GetTickCount64();
    if (now < nextTabRead) return;
    nextTabRead = now + 400;
    auto next = ReadGameTabs();
    if (!std::ranges::equal(gameTabs.tabs, next.tabs, {}, &GameTab::id, &GameTab::id)) {
        ++tabLayoutVersion;
        selectSyncedTab = true;
        jumpToLatest = true;
    }
    if (next.selectedId && next.selectedId != gameTabs.selectedId) {
        activeTab = next.selectedId;
        selectSyncedTab = true;
        jumpToLatest = true;
    }
    if (std::ranges::find(next.tabs, activeTab, &GameTab::id) == next.tabs.end()) {
        activeTab = next.selectedId ? next.selectedId : next.tabs.empty() ? 0 : next.tabs.front().id;
        selectSyncedTab = true;
    }
    gameTabs = std::move(next);
}

uint64_t DrawTabs()
{
    ImGui::PushID(tabLayoutVersion);
    if (ImGui::BeginTabBar("Channels", ImGuiTabBarFlags_FittingPolicyScroll)) {
        if (gameTabs.tabs.empty()) {
            if (ImGui::BeginTabItem(Label("All###AllChannels", "全部###AllChannels", "Все###AllChannels"))) ImGui::EndTabItem();
        } else {
            const bool reselect = std::exchange(selectSyncedTab, false);
            for (const auto& tab : gameTabs.tabs) {
                std::string label = tab.name.empty() ? Label("Chat", "聊天", "Чат") : tab.name;
                // ImGui reserves two consecutive ASCII hashes as a label delimiter.
                for (size_t index = label.find("##"); index != std::string::npos; index = label.find("##", index))
                    label.replace(index, 1, "＃");
                label += "###GameTab" + std::to_string(tab.id);
                const auto flags = reselect && activeTab == tab.id ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
                const FontScope script(ContainsHangul(tab.name) ? koreanFont.load() : nullptr);
                if (ImGui::BeginTabItem(label.c_str(), nullptr, flags)) {
                    if (!reselect && activeTab != tab.id) {
                        activeTab = tab.id;
                        jumpToLatest = true;
                    }
                    ImGui::EndTabItem();
                }
            }
        }
        ImGui::EndTabBar();
    }
    ImGui::PopID();
    const auto selected = std::ranges::find(gameTabs.tabs, activeTab, &GameTab::id);
    return selected == gameTabs.tabs.end() ? UINT64_MAX : selected->channels;
}

void FlushNetworkLogs()
{
    DrainNetworkLogs([](bool warning, const char* message) {
        if (api && api->Log) api->Log(warning ? LOGL_WARNING : LOGL_INFO, kAddonName, message);
    });
}

void DrawOverlay()
{
    FlushNetworkLogs();
    if (!active) return;
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(api->ImguiContext));
    shortcutTextInput = ImGui::GetIO().WantTextInput;
    ime.BeginFrame();
    struct EndImeFrame { ~EndImeFrame() { ime.EndFrame(); } } endImeFrame;
    PollInputs();
    PumpGameChat();
    if (mapLinkAction.status == bridge::SendStatus::Pending) {
        mapLinkAction.status = TakeGameMapStatus();
        if (mapLinkAction.status != bridge::SendStatus::Pending) mapLinkAction.changedAt = ImGui::GetTime();
    }
    if (composer.sendStatus == bridge::SendStatus::Pending) {
        composer.sendStatus = TakeGameSendStatus();
        if (composer.sendStatus == bridge::SendStatus::Submitted) composer.submittedAt = GetTickCount64();
    }
    if (toggle.exchange(false)) {
        visible = !visible;
        if (visible) jumpToLatest = true;
    }
    const bool newMessages = UpdateHistory();
    UpdateScreenshotResults();
    if (!visible || !composerExpanded || screenshot.mode == ScreenshotMode::Selecting) {
        ComposerAction ignored = ComposerAction::None;
        if (ime.ReadDraft(composer.draft.data(), composer.draft.size(), &ignored)) composer.ClearResult();
        composer.committing = ComposerAction::None;
    }
    if (screenshot.mode == ScreenshotMode::Selecting) {
        const FontScope text;
        DrawScreenshot();
        return;
    }
    if (!visible) return;
    SyncTabs();
    const FontScope text;
    const auto size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({22.0f, size.y - 34.0f}, ImGuiCond_FirstUseEver, {0, 1});
    const float extraDraftHeight = 2 * ImGui::GetTextLineHeight() * textScale / 100.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 5);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {10, 7});
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 8);
    for (const auto& [slot, styleColor] : kChatColors) {
        auto color = styleColor;
        if (slot == ImGuiCol_WindowBg) color.w = (100 - backgroundTransparency) / 100.0f;
        ImGui::PushStyleColor(slot, color);
    }
    const auto* caption = Label(kAddonName, "聊天翻译", "Перевод чата");
    const float languageWidth = LanguageComboWidth(true);
    constexpr float minimumWidth = 120.0f;
    constexpr float maximumWidth = 720.0f;
    const float rowHeight = ImGui::GetFrameHeightWithSpacing();
    ImGui::SetNextWindowSize({510, 340}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints({minimumWidth, composerExpanded ? 265 + extraDraftHeight + rowHeight : 190.0f},
        {maximumWidth, FLT_MAX});
    const auto title = std::string(caption) + kWindow;
    if (ImGui::Begin(title.c_str(), &visible, ImGuiWindowFlags_NoTitleBar)) {
        DrawTitleBar(caption, languageWidth);
        const auto channelMask = DrawTabs();
        const float draftHeight = ImGui::GetFrameHeight() + extraDraftHeight;
        const float editorHeight = composerExpanded
            ? static_cast<float>(1 + ComposerRows(ImGui::GetContentRegionAvail().x)) * rowHeight
                + extraDraftHeight + 2 * ImGui::GetTextLineHeightWithSpacing()
            : 0.0f;
        const float footerWidth = ImGui::GetContentRegionAvail().x;
        const float emoteWidth = ButtonWidth(Label("Emotes", "表情", "Эмоции"));
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const auto* compactEntry = composerExpanded ? Label("Hide", "收起", "Свернуть") : Label("Write", "写消息", "Написать");
        const bool inlineEmotes = footerWidth >= ButtonWidth(compactEntry) + spacing + emoteWidth;
        const float footerHeight = (inlineEmotes ? rowHeight : 2 * rowHeight) + ImGui::GetStyle().ItemSpacing.y * 2 + 1 + editorHeight;
        ImGui::BeginChild("Messages", {0, -footerHeight});
        if (ImGui::IsWindowHovered() && ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0) {
            SetTextScale(textScale + (ImGui::GetIO().MouseWheel > 0 ? 10 : -10));
            ImGui::GetIO().MouseWheel = 0;
        }
        ImGui::SetWindowFontScale(textScale / 100.0f);
        const bool stick = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2;
        bool any = false;
        for (auto& entry : history) {
            if (!(channelMask & (uint64_t{1} << entry.message.nativeChannel))) continue;
            DrawEntry(entry);
            any = true;
        }
        if (!any) {
            const char* status = Label("No messages in this channel.", "此频道尚无消息。", "В этом канале пока нет сообщений.");
            if (captureStatus == CaptureStatus::UnsupportedClient)
                status = Label("Chat capture signatures could not be identified.", "无法识别聊天捕获特征。", "Не удалось распознать сигнатуры игрового чата.");
            else if (captureStatus == CaptureStatus::HookUnavailable)
                status = Label("Chat capture could not start.", "聊天捕获初始化失败。", "Не удалось запустить перехват чата.");
            else if (history.empty())
                status = Label("Waiting for new player chat.", "等待新的玩家消息。", "Ожидание новых сообщений игроков.");
            ImGui::TextDisabled("%s", status);
        }
        if (jumpToLatest || (newMessages && stick)) ImGui::SetScrollHereY(1);
        jumpToLatest = false;
        ImGui::EndChild();
        ImGui::Separator();
        const bool wasExpanded = composerExpanded;
        const auto* entryLabel = wasExpanded ? Label("Hide composer", "收起输入", "Свернуть поле ввода")
            : composer.draft[0] ? Label("Resume draft", "继续编辑草稿", "Вернуться к черновику") : Label("Write a message", "写消息", "Написать сообщение");
        float entryWidth = inlineEmotes ? footerWidth - emoteWidth - spacing : footerWidth;
        const auto* emoteStatus = composer.lastDestination == kEmoteDestination ? SendStatusLabel(composer.sendStatus) : nullptr;
        const float statusWidth = emoteStatus ? ImGui::CalcTextSize(emoteStatus).x + spacing : 0;
        const bool inlineStatus = emoteStatus && inlineEmotes && entryWidth - statusWidth >= ButtonWidth(compactEntry);
        if (inlineStatus) entryWidth -= statusWidth;
        if (ButtonWidth(entryLabel) > entryWidth) entryLabel = compactEntry;
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, {0.0f, 0.5f});
        ImGui::PushStyleColor(ImGuiCol_Button, {0.23f, 0.26f, 0.29f, 0.49f});
        const auto composeButton = std::string(entryLabel) + "###ComposerToggle";
        const bool toggleComposer = ImGui::Button(composeButton.c_str(), {entryWidth, 0});
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        if (inlineStatus) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", emoteStatus);
        }
        if (inlineEmotes) ImGui::SameLine();
        DrawEmoteMenu(emoteWidth, emoteStatus);
        if (toggleComposer) {
            composerExpanded = !wasExpanded;
            focusComposer = composerExpanded;
            if (stick) jumpToLatest = true;
        }
        if (wasExpanded && composerExpanded) DrawComposer(draftHeight);
    }
    ImGui::End();
    ImGui::PopStyleColor(static_cast<int>(std::size(kChatColors)));
    ImGui::PopStyleVar(4);
}

void* Alloc(size_t size, void* context)
{
    auto function = reinterpret_cast<void*(*)(size_t, void*)>(api->ImguiMalloc);
    return function(size, context);
}

void Free(void* pointer, void* context)
{
    auto function = reinterpret_cast<void(*)(void*, void*)>(api->ImguiFree);
    function(pointer, context);
}

void Load(AddonAPI_t* host)
{
    if (active || !host || !host->ImguiContext || !host->ImguiMalloc || !host->ImguiFree
        || !host->GUI_Register || !host->GUI_Deregister) return;
    try {
        if (host->Paths_GetAddonDirectory) {
            if (const auto* directory = host->Paths_GetAddonDirectory("ChatTranslator"); directory && *directory)
                settingsFile = std::filesystem::path(Wide(directory)) / L"provider.dat";
        }
        LoadProvider(settingsFile, provider);
        textScale = kTextScale.Load(settingsFile.parent_path());
        backgroundTransparency = kBackgroundTransparency.Load(settingsFile.parent_path());
        interfaceLanguage = LoadInterfaceLanguage(settingsFile.parent_path());
        interfaceLanguageSaveFailed = false;
        shortcutDraft = LoadShortcuts(settingsFile.parent_path());
        shortcutStatus = ShortcutStatus::None;
        glossaryStatus = GlossaryStatus::None;
        UseGlossaryDirectory(LoadGlossaryDirectory(settingsFile.parent_path()));
        std::promise<std::wstring> glossary;
        auto prompt = glossary.get_future().share();
        const auto dataDirectory = settingsFile.parent_path();
        auto incomingWorker = std::make_unique<Worker>(prompt, std::nullopt, dataDirectory);
        auto incomingScreenshotWorker = std::make_unique<Worker>(prompt, std::nullopt, dataDirectory);
        linksWorker = std::make_unique<Worker>(std::shared_future<std::wstring>{}, std::move(glossary), dataDirectory);
        screenshotWorker = std::move(incomingScreenshotWorker);
        worker = std::move(incomingWorker);
    } catch (const std::exception&) {
        if (host->Log) host->Log(LOGL_WARNING, kAddonName, "Could not initialize chat translator.");
        return;
    }
    api = host;
    ImGui::SetAllocatorFunctions(Alloc, Free);
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(host->ImguiContext));
    active = true;
    if (api->SwapChain) {
        DXGI_SWAP_CHAIN_DESC swap{};
        if (SUCCEEDED(static_cast<IDXGISwapChain*>(api->SwapChain)->GetDesc(&swap))) {
            gameWindow = swap.OutputWindow;
            ime.Attach(LoadGameIme(settingsFile.parent_path()), gameWindow);
        }
    }
    RegisterFont();
    captureStatus = StartGameChat(*api, OnChat, settingsFile.parent_path());
    if (api->Log) api->Log(captureStatus == CaptureStatus::Ready ? LOGL_INFO : LOGL_WARNING, kAddonName,
        captureStatus == CaptureStatus::Ready ? "Chat capture ready; NPC bridge v2, runtime reload enabled."
        : captureStatus == CaptureStatus::UnsupportedClient ? "Chat capture signatures could not be identified."
        : "Could not initialize the resident capture bridge or hook.");
    if (api->WndProc_Register && api->WndProc_Deregister) {
        api->WndProc_Register(OnCustomShortcut);
        shortcutInputRegistered = true;
    }
    ApplyShortcuts(shortcutInputRegistered ? shortcutDraft : Shortcuts{});
    if (api->Localization_Set) {
        api->Localization_Set(kBind, "en", "Show / hide chat translator");
        api->Localization_Set(kScreenshotBind, "en", "Screenshot translation");
    }
    api->GUI_Register(RT_PreRender, CaptureScreenshotFrame);
    api->GUI_Register(RT_Render, DrawOverlay);
    api->GUI_Register(RT_OptionsRender, DrawOptions);
}

void Unload()
{
    if (!active.exchange(false)) return;
    api->GUI_Deregister(CaptureScreenshotFrame);
    api->GUI_Deregister(DrawOverlay);
    api->GUI_Deregister(DrawOptions);
    if (shortcutInputRegistered) api->WndProc_Deregister(OnCustomShortcut);
    shortcutInputRegistered = false;
    for (size_t i = 0; i < nexusShortcutRegistered.size(); ++i)
        if (nexusShortcutRegistered[i]) api->InputBinds_Deregister(kShortcutIds[i]);
    nexusShortcutRegistered = {};
    shortcutState = 0;
    shortcutTextInput = false;
    ime.Reset();
    gameWindow = nullptr;
    mapLinkAction = {};
    StopGameChat(*api);
    if (worker) worker->RequestStop();
    if (screenshotWorker) screenshotWorker->RequestStop();
    if (linksWorker) linksWorker->RequestStop();
    worker.reset();
    screenshotWorker.reset();
    linksWorker.reset();
    FlushNetworkLogs();
    screenshotFrame.Reset();
    screenshot = {};
    requestScreenshot = false;
    {
        std::lock_guard lock(inputMutex);
        input.clear();
    }
    history.clear();
    composer = {};
    provider = {};
    settingsFile.clear();
    font = nullptr;
    koreanFont = nullptr;
    pluginFonts.Reset();
    fontWarning = false;
    toggle = false;
    gameTabs = {};
    activeTab = 0;
    tabLayoutVersion = 0;
    selectSyncedTab = false;
    nextTabRead = 0;
    visible = automatic = composerExpanded = focusComposer = settingsInitialized = removeKey = false;
    showOriginal = jumpToLatest = true;
    target = 0;
    settingsStatus = SettingsStatus::None;
    SecureZeroMemory(keyInput.data(), keyInput.size());
    ImGui::SetCurrentContext(nullptr);
    api = nullptr;
}
}
}

extern "C" __declspec(dllexport) AddonDefinition_t* GetAddonDef()
{
#ifdef CHAT_TRANSLATOR_TEST
    constexpr auto updateProvider = UP_None;
    constexpr const char* updateLink = nullptr;
#else
    constexpr auto updateProvider = UP_GitHub;
    static constexpr char updateLink[] = "https://github.com/bruceli0305/cos-chat-translator";
#endif
    static AddonDefinition_t definition{
        0x1ED78E83u, NEXUS_API_VERSION, chat::kAddonName, {0, 5, 35, 0}, "gw2.org.cn",
        "Translate Guild Wars 2 chat and screenshots.",
        chat::Load, chat::Unload, static_cast<EAddonFlags>(AF_None), updateProvider, updateLink,
    };
    return &definition;
}
