#include "PluginFonts.h"

namespace chat {
bool PluginFonts::ValidDimensions(int width, int height, UINT limit)
{
    return width > 0 && height > 0 && static_cast<UINT>(width) <= limit && static_cast<UINT>(height) <= limit
        && static_cast<uint64_t>(width) * height <= 32ull * 1024 * 1024;
}

bool PluginFonts::Build()
{
    Reset();
    wchar_t windows[MAX_PATH]{};
    const auto length = GetWindowsDirectoryW(windows, MAX_PATH);
    if (!length || length >= MAX_PATH) return false;
    return Build(std::filesystem::path(windows) / L"Fonts");
}

bool PluginFonts::Build(const std::filesystem::path& root)
{
    Reset();
    const auto chinese = root / L"msyh.ttc";
    const auto korean = root / L"malgun.ttf";
    std::error_code error;
    const auto primary = std::filesystem::is_regular_file(chinese, error) ? chinese : root / L"segoeui.ttf";
    if (!std::filesystem::is_regular_file(primary, error)) return false;
    atlas_ = std::make_unique<ImFontAtlas>();
    atlas_->TexDesiredWidth = 4096;
    ImFontConfig config;
    config.OversampleH = config.OversampleV = 1;
    // These ranges belong only to this atlas; never publish them to Nexus localization.
    static constexpr ImWchar ranges[]{0x20, 0x052f, 0x2000, 0x206f, 0x3000, 0x30ff, 0x3400, 0x9fff, 0xff00, 0xffef, 0};
    font_ = atlas_->AddFontFromFileTTF(primary.string().c_str(), 16, &config, ranges);
    if (!font_) { Reset(); return false; }
    if (std::filesystem::is_regular_file(korean, error)) {
        static constexpr ImWchar hangul[]{0x1100, 0x11ff, 0x3130, 0x318f, 0xac00, 0xd7a3, 0};
        config.MergeMode = true;
        if (!atlas_->AddFontFromFileTTF(korean.string().c_str(), 16, &config, hangul)) { Reset(); return false; }
    }
    if (!atlas_->Build() || !ValidDimensions(atlas_->TexWidth, atlas_->TexHeight, D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)) {
        Reset();
        return false;
    }
    return true;
}

bool PluginFonts::EnsureTexture(ID3D11Device* device)
{
    if (!device || !atlas_ || !font_) return false;
    if (device_.Get() == device) return texture_ != nullptr;
    device_ = device;
    texture_.Reset();
    atlas_->SetTexID(nullptr);
    const auto feature = device->GetFeatureLevel();
    const UINT limit = feature >= D3D_FEATURE_LEVEL_11_0 ? 16384u
        : feature >= D3D_FEATURE_LEVEL_10_0 ? 8192u : feature >= D3D_FEATURE_LEVEL_9_3 ? 4096u : 2048u;
    if (!ValidDimensions(atlas_->TexWidth, atlas_->TexHeight, limit)) return false;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    atlas_->GetTexDataAsRGBA32(&pixels, &width, &height);
    if (!pixels || !ValidDimensions(width, height, limit)) return false;
    D3D11_TEXTURE2D_DESC description{};
    description.Width = static_cast<UINT>(width);
    description.Height = static_cast<UINT>(height);
    description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.Usage = D3D11_USAGE_IMMUTABLE;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = pixels;
    data.SysMemPitch = static_cast<UINT>(width) * 4;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&description, &data, &texture)) || !texture) return false;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)) || !view) return false;
    texture_ = std::move(view);
    atlas_->SetTexID(texture_.Get());
    return true;
}

void PluginFonts::Reset()
{
    if (atlas_) atlas_->SetTexID(nullptr);
    texture_.Reset();
    device_.Reset();
    font_ = nullptr;
    atlas_.reset();
}
}
