#include "ScreenshotFrame.h"

#include <algorithm>
#include <cstring>

namespace chat {
namespace {
using Microsoft::WRL::ComPtr;

bool IsRgba(DXGI_FORMAT format)
{
    return format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
}

bool IsBgra(DXGI_FORMAT format)
{
    return format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
        || format == DXGI_FORMAT_B8G8R8X8_UNORM || format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
}
}

bool ScreenshotFrame::Begin(IDXGISwapChain* chain)
{
    Reset();
    ComPtr<ID3D11Texture2D> backBuffer;
    if (!chain || FAILED(chain->GetBuffer(0, IID_PPV_ARGS(backBuffer.GetAddressOf())))) return false;
    D3D11_TEXTURE2D_DESC desc{};
    backBuffer->GetDesc(&desc);
    if ((!IsRgba(desc.Format) && !IsBgra(desc.Format)) || desc.SampleDesc.Count != 1
        || !desc.Width || !desc.Height || static_cast<uint64_t>(desc.Width) * desc.Height > 16u * 1024u * 1024u)
        return false;
    backBuffer->GetDevice(device_.GetAddressOf());
    device_->GetImmediateContext(context_.GetAddressOf());
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, staging_.GetAddressOf()))) {
        Reset();
        return false;
    }
    context_->CopyResource(staging_.Get(), backBuffer.Get());
    return true;
}

SnapshotState ScreenshotFrame::Poll()
{
    if (!staging_) return SnapshotState::Failed;
    D3D11_TEXTURE2D_DESC desc{};
    staging_->GetDesc(&desc);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const auto status = context_->Map(staging_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (status == DXGI_ERROR_WAS_STILL_DRAWING) return SnapshotState::Pending;
    if (FAILED(status)) {
        Reset();
        return SnapshotState::Failed;
    }
    struct Unmap {
        ID3D11DeviceContext* context;
        ID3D11Texture2D* texture;
        ~Unmap() { context->Unmap(texture, 0); }
    };
    std::shared_ptr<ScreenshotPixels> pixels;
    {
        const Unmap unmap{context_.Get(), staging_.Get()};
        pixels = std::make_shared<ScreenshotPixels>();
        pixels->width = static_cast<int>(desc.Width);
        pixels->height = static_cast<int>(desc.Height);
        const auto rowBytes = static_cast<size_t>(desc.Width) * 4;
        pixels->bgra.resize(rowBytes * desc.Height);
        const bool rgba = IsRgba(desc.Format);
        for (UINT row = 0; row < desc.Height; ++row) {
            auto* dest = pixels->bgra.data() + row * rowBytes;
            std::memcpy(dest, static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(row) * mapped.RowPitch, rowBytes);
            for (size_t byte = 0; byte < rowBytes; byte += 4) {
                if (rgba) std::swap(dest[byte], dest[byte + 2]);
                dest[byte + 3] = 255;
            }
        }
    }
    staging_.Reset();
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    const D3D11_SUBRESOURCE_DATA source{pixels->bgra.data(), desc.Width * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device_->CreateTexture2D(&desc, &source, texture.GetAddressOf()))
        || FAILED(device_->CreateShaderResourceView(texture.Get(), nullptr, view_.GetAddressOf()))) {
        Reset();
        return SnapshotState::Failed;
    }
    pixels_ = std::move(pixels);
    context_.Reset();
    device_.Reset();
    return SnapshotState::Ready;
}

void ScreenshotFrame::Reset()
{
    staging_.Reset();
    view_.Reset();
    pixels_.reset();
    context_.Reset();
    device_.Reset();
}
}
