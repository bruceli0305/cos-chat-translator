#pragma once
#include <d3d11.h>
#include <imgui.h>
#include <filesystem>
#include <memory>
#include <cstdint>
#include <wrl/client.h>

namespace chat {
class PluginFonts {
public:
    bool Build();
    bool Build(const std::filesystem::path& fontDirectory);
    bool EnsureTexture(ID3D11Device* device);
    void Reset();
    ImFont* Font() const { return texture_ ? font_ : nullptr; }
    int Width() const { return atlas_ ? atlas_->TexWidth : 0; }
    int Height() const { return atlas_ ? atlas_->TexHeight : 0; }
    static bool ValidDimensions(int width, int height, UINT limit);
private:
    std::unique_ptr<ImFontAtlas> atlas_;
    ImFont* font_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture_;
};
}
