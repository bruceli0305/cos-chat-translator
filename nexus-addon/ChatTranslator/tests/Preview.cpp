#include <windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <Nexus.h>
#include <wrl/client.h>
#include <imgui.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>

#include <filesystem>
#include <deque>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {
struct PointerButton {
    ImVec2 position;
    bool down;
};
std::deque<PointerButton> previewButtons;

void Check(HRESULT result)
{
    if (FAILED(result)) throw std::runtime_error("Could not render the native chat preview.");
}

LRESULT CALLBACK PreviewWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_LBUTTONDBLCLK) {
        const ImVec2 point{static_cast<float>(GET_X_LPARAM(lParam)), static_cast<float>(GET_Y_LPARAM(lParam))};
        previewButtons.push_back({point, message != WM_LBUTTONUP});
    }
    if (ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam)) return 1;
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND CreateDesktopWindow(int width, int height)
{
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = PreviewWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = L"TyriaAtlasChatPreview";
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&windowClass)) throw std::runtime_error("Could not register the preview window.");
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rect{0, 0, width, height};
    AdjustWindowRect(&rect, style, FALSE);
    return CreateWindowW(windowClass.lpszClassName, L"协同学院 · 聊天翻译测试", style,
        CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
}

using Microsoft::WRL::ComPtr;
struct TestGraphics {
    ComPtr<IDXGISwapChain> chain;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> buffer;
    ComPtr<ID3D11RenderTargetView> view;

    TestGraphics(HWND window, UINT width, UINT height)
    {
        DXGI_SWAP_CHAIN_DESC swap{};
        swap.BufferDesc.Width = width;
        swap.BufferDesc.Height = height;
        swap.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        swap.SampleDesc.Count = 1;
        swap.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swap.BufferCount = 1;
        swap.OutputWindow = window;
        swap.Windowed = TRUE;
        Check(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
            &swap, &chain, &device, nullptr, &context));
        Check(chain->GetBuffer(0, IID_PPV_ARGS(&buffer)));
        Check(device->CreateRenderTargetView(buffer.Get(), nullptr, &view));
    }
};

std::vector<uint8_t> SampleFrame(UINT width, UINT height)
{
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    struct GdiFrame {
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bitmap = nullptr;
        HGDIOBJ previous = nullptr;
        ~GdiFrame()
        {
            if (previous) SelectObject(dc, previous);
            if (bitmap) DeleteObject(bitmap);
            if (dc) DeleteDC(dc);
        }
    } frame;
    void* raw = nullptr;
    if (frame.dc) frame.bitmap = CreateDIBSection(frame.dc, &info, DIB_RGB_COLORS, &raw, nullptr, 0);
    if (!frame.bitmap || !raw) return {};
    frame.previous = SelectObject(frame.dc, frame.bitmap);
    SetDCBrushColor(frame.dc, RGB(44, 56, 44));
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    RECT canvas{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    FillRect(frame.dc, &canvas, brush);
    SetDCBrushColor(frame.dc, RGB(33, 32, 25));
    RECT panel{55, 118, static_cast<LONG>(width) - 55, 213};
    FillRect(frame.dc, &panel, brush);
    SetDCBrushColor(frame.dc, RGB(170, 143, 87));
    FrameRect(frame.dc, &panel, brush);
    SetBkMode(frame.dc, TRANSPARENT);
    SetTextColor(frame.dc, RGB(236, 201, 126));
    SelectObject(frame.dc, GetStockObject(DEFAULT_GUI_FONT));
    constexpr wchar_t title[] = L"Defend the supply depot";
    TextOutW(frame.dc, 71, 135, title, static_cast<int>(std::size(title)) - 1);
    SetTextColor(frame.dc, RGB(239, 231, 215));
    constexpr wchar_t line[] = L"Keep the eastern gate clear until reinforcements arrive.";
    TextOutW(frame.dc, 71, 167, line, static_cast<int>(std::size(line)) - 1);
    GdiFlush();
    const auto* pixels = static_cast<const uint8_t*>(raw);
    std::vector<uint8_t> result(pixels, pixels + static_cast<size_t>(width) * height * 4);
    for (size_t byte = 0; byte < result.size(); byte += 4) {
        std::swap(result[byte], result[byte + 2]);
        result[byte + 3] = 255;
    }
    return result;
}
}

void CapturePreview(const std::filesystem::path& file, IDXGISwapChain& swapChain, void (*frame)(), ImVec2 position, ImVec2 size)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    // The addon's private font texture belongs to the test swap chain's device.
    Check(swapChain.GetDevice(IID_PPV_ARGS(&device)));
    device->GetImmediateContext(&context);
    ImGui_ImplDX11_Init(device.Get(), context.Get());
    struct BackendCleanup {
        ~BackendCleanup() { ImGui_ImplDX11_Shutdown(); }
    } cleanup;
    ImGui_ImplDX11_NewFrame();
    frame();

    const auto display = ImGui::GetIO().DisplaySize;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(display.x);
    desc.Height = static_cast<UINT>(display.y);
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target;
    ComPtr<ID3D11RenderTargetView> view;
    Check(device->CreateTexture2D(&desc, nullptr, &target));
    Check(device->CreateRenderTargetView(target.Get(), nullptr, &view));
    ComPtr<ID3D11RenderTargetView> previousTarget;
    ComPtr<ID3D11DepthStencilView> previousDepth;
    context->OMGetRenderTargets(1, &previousTarget, &previousDepth);
    context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
    const float background[]{0.15f, 0.17f, 0.15f, 1.0f};
    context->ClearRenderTargetView(view.Get(), background);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    context->OMSetRenderTargets(1, previousTarget.GetAddressOf(), previousDepth.Get());

    constexpr UINT padding = 8;
    const auto left = static_cast<UINT>(position.x) - padding;
    const auto top = static_cast<UINT>(position.y) - padding;
    desc.Width = static_cast<UINT>(size.x) + 2 * padding;
    desc.Height = static_cast<UINT>(size.y) + 2 * padding;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    Check(device->CreateTexture2D(&desc, nullptr, &staging));
    const D3D11_BOX crop{left, top, 0, left + desc.Width, top + desc.Height, 1};
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, target.Get(), 0, &crop);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(info);
    header.bfSize = header.bfOffBits + desc.Width * desc.Height * 4;
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(desc.Width);
    info.biHeight = -static_cast<LONG>(desc.Height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    for (UINT y = 0; y < desc.Height; ++y)
        out.write(static_cast<const char*>(mapped.pData) + y * mapped.RowPitch, desc.Width * 4);
    context->Unmap(staging.Get(), 0);
    if (!out) throw std::runtime_error("Could not save the native chat preview.");
}

void WithTestBackBuffer(AddonAPI_t& api, const std::function<void()>& test, bool desktop)
{
    const auto size = ImGui::GetIO().DisplaySize;
    const auto width = static_cast<UINT>(size.x), height = static_cast<UINT>(size.y);
    const auto window = desktop ? CreateDesktopWindow(width, height)
        : CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, width, height, nullptr, nullptr, nullptr, nullptr);
    if (!window) throw std::runtime_error("Could not create the screenshot test window.");
    struct Cleanup {
        AddonAPI_t& api;
        HWND window;
        void* previous;
        ~Cleanup() { api.SwapChain = previous; if (IsWindow(window)) DestroyWindow(window); }
    } cleanup{api, window, api.SwapChain};
    TestGraphics graphics(window, width, height);
    api.SwapChain = graphics.chain.Get();
    const float clear[]{1.0f, 0.0f, 0.0f, 0.0f};
    graphics.context->ClearRenderTargetView(graphics.view.Get(), clear);
    graphics.context->Flush();
    test();
}

void RunDesktopPreview(AddonAPI_t& api, void (*preRender)(), void (*frame)(), void (*pump)())
{
    auto* chain = static_cast<IDXGISwapChain*>(api.SwapChain);
    DXGI_SWAP_CHAIN_DESC desc{};
    Check(chain->GetDesc(&desc));
    const auto window = desc.OutputWindow;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> buffer;
    ComPtr<ID3D11RenderTargetView> view;
    Check(chain->GetDevice(IID_PPV_ARGS(&device)));
    device->GetImmediateContext(&context);
    Check(chain->GetBuffer(0, IID_PPV_ARGS(&buffer)));
    Check(device->CreateRenderTargetView(buffer.Get(), nullptr, &view));
    struct Cleanup {
        bool platform = false;
        bool renderer = false;
        ~Cleanup()
        {
            if (renderer) ImGui_ImplDX11_Shutdown();
            if (platform) ImGui_ImplWin32_Shutdown();
        }
    } cleanup;
    const auto width = desc.BufferDesc.Width, height = desc.BufferDesc.Height;
    const auto scene = SampleFrame(width, height);
    cleanup.platform = ImGui_ImplWin32_Init(window);
    cleanup.renderer = cleanup.platform && ImGui_ImplDX11_Init(device.Get(), context.Get());
    if (!cleanup.renderer)
        throw std::runtime_error("Could not initialize the desktop preview.");
    previewButtons.clear();
    bool leftDown = false;
    ShowWindow(window, SW_SHOWNORMAL);
    while (IsWindow(window)) {
        pump();
        if (!IsWindow(window)) break;
        context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
        if (!scene.empty()) context->UpdateSubresource(buffer.Get(), 0, nullptr, scene.data(), width * 4, 0);
        else {
            const float background[]{0.09f, 0.09f, 0.085f, 1.0f};
            context->ClearRenderTargetView(view.Get(), background);
        }
        preRender();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        // Preserve both positions when a fast drag arrives between two WARP frames.
        auto& io = ImGui::GetIO();
        if (!previewButtons.empty()) {
            const auto transition = previewButtons.front();
            previewButtons.pop_front();
            io.MousePos = transition.position;
            leftDown = transition.down;
        }
        io.MouseDown[0] = leftDown;
        frame();
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        Check(chain->Present(1, 0));
        Sleep(8);
    }
}
