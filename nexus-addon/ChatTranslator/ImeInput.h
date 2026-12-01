#pragma once
#include "ImeBridge.h"
#include "Translation.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <array>
#include <cstring>

namespace chat {
class ImeInput {
public:
    void Attach(const imebridge::Api* api, HWND window)
    {
        api_ = api;
        window_ = window;
        if (api_) session_ = api_->open(window);
    }
    void BeginFrame()
    {
        wanted_ = false;
    }
    bool ReadDraft(char* output, size_t capacity, imebridge::Action* action = nullptr)
    {
        std::array<wchar_t, 4096> text{};
        bool changed = false;
        if (!api_ || !session_) return false;
        const auto count = api_->take(session_, text.data(), text.size(), &changed, action);
        if (!changed) return false;
        std::wstring wide(text.data(), count);
        for (size_t at = 0; (at = wide.find(L"\r\n", at)) != std::wstring::npos;) wide.erase(at, 1);
        const auto utf8 = Utf8(wide);
        if (utf8.size() >= capacity || (!wide.empty() && utf8.empty())) {
            if (action) *action = imebridge::Action::None;
            return false;
        }
        if (utf8 == output) return false;
        std::memcpy(output, utf8.c_str(), utf8.size() + 1);
        return true;
    }
    bool Commit(imebridge::Action action) const
    {
        return api_ && session_ && api_->commit(session_, action);
    }
    void Edit(const char* text, bool focus, ImVec2 minimum, ImVec2 maximum)
    {
        wanted_ = true;
        if (!api_ || !session_) return;
        const auto wide = focus ? Wide(text) : std::wstring{};
        RECT bounds{static_cast<LONG>(minimum.x), static_cast<LONG>(minimum.y),
            static_cast<LONG>(maximum.x), static_cast<LONG>(maximum.y)};
        POINT origin{};
        ClientToScreen(window_, &origin);
        OffsetRect(&bounds, origin.x, origin.y);
        api_->update(session_, true, focus, bounds, static_cast<int>(ImGui::GetFontSize()), wide.data(), wide.size());
        if (focus) { ImGui::ClearActiveID(); ImGui::GetIO().MouseDown[0] = false; }
    }
    void EndFrame()
    {
        if (api_ && session_ && !wanted_) api_->update(session_, false, false, {}, 14, nullptr, 0);
    }
    void Reset()
    {
        if (api_ && session_) api_->close(session_);
        session_ = 0; api_ = nullptr;
    }
private:
    const imebridge::Api* api_ = nullptr;
    HWND window_ = nullptr;
    uint64_t session_ = 0;
    bool wanted_ = false;
};
}
