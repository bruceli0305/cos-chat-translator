#pragma once

#include "Translation.h"

#include <d3d11.h>
#include <wrl/client.h>

namespace chat {
enum class SnapshotState { Pending, Ready, Failed };

class ScreenshotFrame {
public:
    bool Begin(IDXGISwapChain* chain);
    SnapshotState Poll();
    void Reset();
    ID3D11ShaderResourceView* View() const { return view_.Get(); }
    const std::shared_ptr<const ScreenshotPixels>& Pixels() const { return pixels_; }

private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view_;
    std::shared_ptr<const ScreenshotPixels> pixels_;
};
}
