#include "ImeBridge.h"
#include <imm.h>
#include <windowsx.h>
#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <process.h>
#include <ole2.h>

namespace {
using chat::imebridge::Action;
std::mutex gate;
HWND target = nullptr, popup = nullptr, edit = nullptr, dispatcher = nullptr;
WNDPROC editPrevious = nullptr;
HANDLE ready = nullptr;
HINSTANCE instance = nullptr;
HFONT font = nullptr;
HBRUSH background = nullptr;
UINT refresh = 0;
uint64_t generation = 0, current = 0;
uint64_t editSession = 0;
uint64_t activationSerial = 0;
bool fieldVisible = false, activate = false, active = false, dirty = false, destroyPending = false;
bool changing = false;
RECT rectangle{};
int height = 14, appliedHeight = 0;
std::wstring prefill, snapshot;
constexpr UINT kCommitAction = WM_APP + 1;
Action readyAction = Action::None;
Action waitingAction = Action::None;
bool imeComposing = false, suppressEnter = false;
constexpr int kScrollRailWidth = 10;
constexpr COLORREF kEditorBackground = RGB(31, 33, 27);
int scrollDragOffset = -1;
int wheelRemainder = 0;

struct EditorScroll {
    RECT rail{};
    int first = 0, page = 0, maxFirst = 0, thumbHeight = 0;

    int Travel() const { return rail.bottom - rail.top - thumbHeight; }
    int ThumbTop() const { return rail.top + MulDiv(first, Travel(), maxFirst); }
};

EditorScroll ReadEditorScroll(HWND window)
{
    EditorScroll scroll;
    GetClientRect(window, &scroll.rail);
    scroll.rail.left = scroll.rail.right - kScrollRailWidth;
    scroll.rail.top += 2;
    scroll.rail.bottom -= 2;
    if (!edit || scroll.rail.bottom <= scroll.rail.top) return scroll;
    RECT text{};
    SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&text));
    const auto dc = GetDC(edit);
    const auto oldFont = font ? SelectObject(dc, font) : nullptr;
    TEXTMETRICW metrics{};
    const bool measured = GetTextMetricsW(dc, &metrics) != FALSE;
    if (oldFont) SelectObject(dc, oldFont);
    ReleaseDC(edit, dc);
    if (!measured) return scroll;
    scroll.page = std::max(1L, (text.bottom - text.top) / std::max(1L, metrics.tmHeight));
    const int lines = static_cast<int>(SendMessageW(edit, EM_GETLINECOUNT, 0, 0));
    scroll.maxFirst = std::max(0, lines - scroll.page);
    if (!scroll.maxFirst) return scroll;
    scroll.first = std::clamp(static_cast<int>(SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0)), 0, scroll.maxFirst);
    const int track = scroll.rail.bottom - scroll.rail.top;
    scroll.thumbHeight = std::clamp(MulDiv(track, scroll.page, lines), std::min(12, track), track);
    return scroll;
}

void RedrawScrollbar()
{
    if (!popup) return;
    RECT rail{};
    GetClientRect(popup, &rail);
    rail.left = rail.right - kScrollRailWidth;
    InvalidateRect(popup, &rail, FALSE);
}

void MoveScrollThumb(const EditorScroll& scroll, int y)
{
    if (!scroll.maxFirst || scroll.Travel() <= 0) return;
    const int position = std::clamp(y - static_cast<int>(scroll.rail.top) - scrollDragOffset, 0, scroll.Travel());
    const int line = MulDiv(position, scroll.maxFirst, scroll.Travel());
    SendMessageW(edit, EM_LINESCROLL, 0, line - scroll.first);
    RedrawScrollbar();
}

void ScrollWheel(WPARAM delta)
{
    wheelRemainder += GET_WHEEL_DELTA_WPARAM(delta);
    const int steps = wheelRemainder / WHEEL_DELTA;
    wheelRemainder %= WHEEL_DELTA;
    if (!steps) return;
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    const auto scroll = ReadEditorScroll(popup);
    if (!scroll.maxFirst) return;
    const int amount = lines == WHEEL_PAGESCROLL ? scroll.page : static_cast<int>(std::min(lines, static_cast<UINT>(scroll.maxFirst)));
    SendMessageW(edit, EM_LINESCROLL, 0, -steps * amount);
    RedrawScrollbar();
}

void ReadEdit()
{
    if (!edit || changing) return;
    const auto length = GetWindowTextLengthW(edit);
    if (length < 0 || length > 4095) return;
    std::wstring value(static_cast<size_t>(length) + 1, L'\0');
    value.resize(GetWindowTextW(edit, value.data(), length + 1));
    const std::lock_guard lock(gate);
    if (current && current == editSession) { snapshot = std::move(value); dirty = true; }
}

bool IsComposing(HWND window)
{
    const auto context = ImmGetContext(window);
    const bool hasText = context && ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0) > 0;
    if (context) ImmReleaseContext(window, context);
    return imeComposing || hasText;
}

void CompleteAction(uint64_t token, Action action)
{
    {
        const std::lock_guard lock(gate);
        if (token != current || !token) return;
    }
    if (active && editSession == token && IsComposing(edit)) { waitingAction = action; return; }
    ReadEdit();
    const std::lock_guard lock(gate);
    if (current == token) readyAction = action;
}

void ResumeAction()
{
    if (waitingAction != Action::None)
        PostMessageW(dispatcher, kCommitAction, editSession, static_cast<LPARAM>(std::exchange(waitingAction, Action::None)));
}

void HideEditor()
{
    ReadEdit();
    HWND owner;
    { const std::lock_guard lock(gate); owner = target; }
    const bool restoreFocus = GetFocus() == edit && (GetForegroundWindow() == popup || GetForegroundWindow() == owner);
    active = false;
    imeComposing = suppressEnter = false;
    scrollDragOffset = -1;
    wheelRemainder = 0;
    if (GetCapture() == popup) ReleaseCapture();
    if (popup) ShowWindow(popup, SW_HIDE);
    if (restoreFocus && IsWindowVisible(owner)) SetForegroundWindow(owner);
    ResumeAction();
}

LRESULT CALLBACK EditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_MOUSEWHEEL) { ScrollWheel(wParam); return 0; }
    if (message == WM_IME_STARTCOMPOSITION) imeComposing = true;
    if (message == WM_CHAR && suppressEnter && (wParam == L'\r' || wParam == L'\n')) {
        suppressEnter = false;
        return 0;
    }
    if (message == WM_KEYDOWN) {
        suppressEnter = false;
        if (wParam == VK_ESCAPE && !IsComposing(window)) {
            PostMessageW(popup, WM_CLOSE, 0, 0);
            return 0;
        }
        if (wParam == VK_RETURN && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0 && !IsComposing(window)) {
            suppressEnter = true;
            if (!(lParam & (1L << 30)) && waitingAction == Action::None) CompleteAction(editSession, Action::Translate);
            return 0;
        }
    }
    const auto result = CallWindowProcW(editPrevious, window, message, wParam, lParam);
    if (message == WM_IME_ENDCOMPOSITION) { imeComposing = false; ResumeAction(); }
    // Multiline EDIT does not emit EN_CHANGE for WM_SETTEXT.
    if (message == WM_SETTEXT && result) ReadEdit();
    switch (message) {
    case WM_KEYDOWN: case WM_SETTEXT: case WM_SETFONT: case WM_SIZE:
    case WM_IME_COMPOSITION: case EM_LINESCROLL: case WM_VSCROLL: RedrawScrollbar(); break;
    }
    return result;
}

LRESULT CALLBACK PopupProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_COMMAND && HIWORD(wParam) == EN_CHANGE) { ReadEdit(); RedrawScrollbar(); return 0; }
    if (message == WM_CTLCOLOREDIT) {
        SetTextColor(reinterpret_cast<HDC>(wParam), RGB(232, 232, 224));
        SetBkColor(reinterpret_cast<HDC>(wParam), kEditorBackground);
        return reinterpret_cast<LRESULT>(background);
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        const auto scroll = ReadEditorScroll(window);
        FillRect(dc, &paint.rcPaint, background);
        if (scroll.maxFirst) {
            const int top = scroll.ThumbTop();
            const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
            const auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
            SetDCBrushColor(dc, scrollDragOffset >= 0 ? RGB(175, 153, 108) : RGB(117, 107, 82));
            RoundRect(dc, scroll.rail.left + 2, top, scroll.rail.right - 2, top + scroll.thumbHeight, 6, 6);
            SelectObject(dc, pen);
            SelectObject(dc, brush);
        }
        EndPaint(window, &paint);
        return 0;
    }
    if (message == WM_LBUTTONDOWN) {
        const auto scroll = ReadEditorScroll(window);
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (scroll.maxFirst && PtInRect(&scroll.rail, point)) {
            const int offset = point.y - scroll.ThumbTop();
            scrollDragOffset = offset >= 0 && offset < scroll.thumbHeight ? offset : scroll.thumbHeight / 2;
            SetCapture(window);
            MoveScrollThumb(scroll, point.y);
        }
        return 0;
    }
    if (message == WM_MOUSEMOVE && scrollDragOffset >= 0) {
        MoveScrollThumb(ReadEditorScroll(window), GET_Y_LPARAM(lParam));
        return 0;
    }
    if (message == WM_LBUTTONUP && scrollDragOffset >= 0) {
        scrollDragOffset = -1;
        if (GetCapture() == window) ReleaseCapture();
        RedrawScrollbar();
        return 0;
    }
    if (message == WM_CAPTURECHANGED) { scrollDragOffset = -1; RedrawScrollbar(); }
    if (message == WM_MOUSEWHEEL) { ScrollWheel(wParam); return 0; }
    if (message == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE && active) { HideEditor(); return 0; }
    if (message == WM_CLOSE) { HideEditor(); return 0; }
    if (message == WM_NCDESTROY && window == popup) { popup = edit = nullptr; active = false; appliedHeight = 0; }
    return DefWindowProcW(window, message, wParam, lParam);
}

void DestroyEditor()
{
    changing = true;
    editSession = 0;
    active = false;
    waitingAction = Action::None;
    imeComposing = suppressEnter = false;
    if (popup) DestroyWindow(popup);
    popup = edit = nullptr;
    if (font) DeleteObject(font);
    font = nullptr;
    appliedHeight = 0;
    changing = false;
}

void Apply()
{
    bool visible, focus, destroy;
    RECT bounds;
    int textHeight;
    uint64_t token;
    uint64_t serial;
    HWND owner;
    std::wstring initial;
    {
        const std::lock_guard lock(gate);
        token = current;
        serial = activationSerial;
        owner = target;
        visible = current && fieldVisible;
        focus = visible && activate;
        activate = false;
        bounds = rectangle; textHeight = height;
        if (focus) initial = prefill;
        destroy = destroyPending;
        destroyPending = false;
    }
    if (destroy) DestroyEditor();
    if (!visible) { HideEditor(); return; }
    if (focus) ActivateKeyboardLayout(GetKeyboardLayout(GetWindowThreadProcessId(owner, nullptr)), 0);
    if (!popup && focus) {
        popup = CreateWindowExW(WS_EX_TOOLWINDOW, L"TyriaAtlas.NativeInput.v3", L"", WS_POPUP | WS_BORDER | WS_CLIPCHILDREN,
            0, 0, 100, 60, owner, nullptr, instance, nullptr);
        if (!popup) return;
        edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE
            | ES_AUTOVSCROLL | ES_WANTRETURN, 0, 0, 100, 60, popup, nullptr, instance, nullptr);
        if (!edit) { DestroyEditor(); return; }
        SendMessageW(edit, EM_SETLIMITTEXT, 1023, 0);
        editPrevious = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditProc)));
    }
    if (!popup) return;
    POINT point{bounds.left, bounds.top};
    const int width = std::max(40L, bounds.right - bounds.left), size = std::max(25L, bounds.bottom - bounds.top);
    SetWindowPos(popup, HWND_TOP, point.x, point.y, width, size, SWP_NOACTIVATE);
    RECT client{};
    GetClientRect(popup, &client);
    SetWindowPos(edit, nullptr, 0, 0, std::max(1L, client.right - kScrollRailWidth), client.bottom, SWP_NOACTIVATE | SWP_NOZORDER);
    if (textHeight != appliedHeight) {
        const auto next = CreateFontW(-textHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        if (next) {
            SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
            if (font) DeleteObject(font);
            font = next; appliedHeight = textHeight;
        }
    }
    if (focus) {
        editSession = token;
        SetWindowTextW(edit, initial.c_str());
        SendMessageW(edit, EM_SETSEL, initial.size(), initial.size());
        active = true;
        const auto foreground = GetForegroundWindow();
        if (IsWindowVisible(owner) && (foreground == owner || foreground == popup)) {
            ShowWindow(popup, SW_SHOWNOACTIVATE);
            SetForegroundWindow(popup);
            SetFocus(edit);
        }
        const auto language = PRIMARYLANGID(LOWORD(GetKeyboardLayout(0)));
        if (language == LANG_CHINESE || language == LANG_JAPANESE || language == LANG_KOREAN) {
            auto context = ImmGetContext(edit);
            if (!context && ImmAssociateContextEx(edit, nullptr, IACE_DEFAULT)) context = ImmGetContext(edit);
            if (context) {
                DWORD conversion = 0, sentence = 0;
                ImmGetConversionStatus(context, &conversion, &sentence);
                ImmSetOpenStatus(context, TRUE);
                ImmSetConversionStatus(context, conversion | IME_CMODE_NATIVE, sentence);
                ImmReleaseContext(edit, context);
            }
        }
        SetPropW(popup, L"TyriaAtlas.Input.Ready", reinterpret_cast<HANDLE>(serial));
    }
}

LRESULT CALLBACK DispatchProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == refresh) { Apply(); return 0; }
    if (message == kCommitAction) { CompleteAction(wParam, static_cast<Action>(lParam)); return 0; }
    return DefWindowProcW(window, message, wParam, lParam);
}

unsigned __stdcall InputThread(void*)
{
    const auto initialized = OleInitialize(nullptr);
    if (SUCCEEDED(initialized)) dispatcher = CreateWindowExW(0, L"TyriaAtlas.NativeInput.Dispatch.v3", L"", 0,
        0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    SetEvent(ready);
    if (dispatcher) {
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (SUCCEEDED(initialized)) OleUninitialize();
    return 0;
}

uint64_t Open(HWND window)
{
    if (!window || !IsWindow(window)) return 0;
    const std::lock_guard lock(gate);
    if (target != window) {
        if (target && IsWindow(target)) return 0;
        target = window;
    }
    current = ++generation; fieldVisible = activate = dirty = false;
    readyAction = Action::None;
    snapshot.clear(); prefill.clear();
    return current;
}
void Update(uint64_t token, bool visible, bool focus, RECT bounds, int size, const wchar_t* text, size_t length)
{
    HWND window;
    {
        const std::lock_guard lock(gate);
        if (!token || token != current || length > 4095 || (length && !text)) return;
        if (!focus && fieldVisible == visible && rectangle.left == bounds.left && rectangle.top == bounds.top
            && rectangle.right == bounds.right && rectangle.bottom == bounds.bottom && height == size) return;
        fieldVisible = visible; rectangle = bounds; height = std::clamp(size, 8, 64);
        if (focus) { activate = true; ++activationSerial; prefill.assign(text ? text : L"", length); }
        window = dispatcher;
    }
    PostMessageW(window, refresh, 0, 0);
}
size_t Take(uint64_t token, wchar_t* output, size_t capacity, bool* changed, Action* action)
{
    if (changed) *changed = false;
    if (action) *action = Action::None;
    const std::lock_guard lock(gate);
    if (!token || token != current || !output || capacity < snapshot.size()) return 0;
    if (action) *action = std::exchange(readyAction, Action::None);
    if (!dirty) return 0;
    if (changed) *changed = true;
    const auto size = snapshot.size();
    std::copy(snapshot.begin(), snapshot.end(), output);
    dirty = false;
    return size;
}
bool Commit(uint64_t token, Action action)
{
    const std::lock_guard lock(gate);
    return token && token == current && action != Action::None
        && PostMessageW(dispatcher, kCommitAction, token, static_cast<LPARAM>(action));
}
void Close(uint64_t token)
{
    HWND window;
    { const std::lock_guard lock(gate); if (token != current) return; current = 0; fieldVisible = activate = false;
        dirty = false; snapshot.clear(); destroyPending = true; window = dispatcher; }
    PostMessageW(window, refresh, 0, 0);
}
}

extern "C" __declspec(dllexport) const chat::imebridge::Api* GetChatImeBridge()
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(DispatchProc), &module)) return nullptr;
    const std::lock_guard lock(gate);
    if (!instance) {
        instance = module;
        refresh = RegisterWindowMessageW(L"TyriaAtlas.NativeInput.Refresh.v3");
        background = CreateSolidBrush(kEditorBackground);
        WNDCLASSW type{}; type.hInstance = instance; type.lpfnWndProc = PopupProc;
        type.lpszClassName = L"TyriaAtlas.NativeInput.v3"; type.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
        if (!refresh || !background || !RegisterClassW(&type)) return nullptr;
        type.lpszClassName = L"TyriaAtlas.NativeInput.Dispatch.v3"; type.lpfnWndProc = DispatchProc;
        if (!RegisterClassW(&type)) return nullptr;
        ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const auto thread = ready ? reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, InputThread, nullptr, 0, nullptr)) : nullptr;
        if (!thread) return nullptr;
        CloseHandle(thread); // The pinned bridge owns one idle message-loop thread for the process lifetime.
        const auto started = WaitForSingleObject(ready, 3000) == WAIT_OBJECT_0 && dispatcher;
        if (!started) return nullptr;
        CloseHandle(ready); ready = nullptr;
    }
    if (!dispatcher) return nullptr;
    static const chat::imebridge::Api api{3, Open, Update, Take, Close, Commit};
    return &api;
}
