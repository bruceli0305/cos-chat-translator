#pragma once
#include <windows.h>
#include <cstdint>

namespace chat::imebridge {
enum class Action { None, Translate, CopyTranslation, SendOriginal, SendTranslation };

struct Api {
    uint32_t version;
    uint64_t (*open)(HWND);
    void (*update)(uint64_t, bool, bool, RECT, int, const wchar_t*, size_t);
    size_t (*take)(uint64_t, wchar_t*, size_t, bool*, Action*);
    void (*close)(uint64_t);
    bool (*commit)(uint64_t, Action);
};
using GetApi = const Api* (*)();
}
