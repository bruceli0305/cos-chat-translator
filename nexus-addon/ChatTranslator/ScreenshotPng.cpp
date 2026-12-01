#include "ScreenshotPng.h"

#include <windows.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <wrl/client.h>

#include <algorithm>

namespace chat {
std::optional<ScreenshotPng> EncodeScreenshot(const ScreenshotInput& input)
{
    using Microsoft::WRL::ComPtr;
    if (!input.pixels) return {};
    const auto& pixels = *input.pixels;
    const auto& crop = input.crop;
    if (pixels.width <= 0 || pixels.height <= 0 || pixels.width > 16384 || pixels.height > 16384
        || crop.left < 0 || crop.top < 0
        || crop.right > pixels.width || crop.bottom > pixels.height || crop.left >= crop.right || crop.top >= crop.bottom
        || pixels.bgra.size() != static_cast<size_t>(pixels.width) * pixels.height * 4
        || pixels.bgra.size() > 64u * 1024u * 1024u) return {};

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(factory.GetAddressOf())))) return {};
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmapFromMemory(static_cast<UINT>(pixels.width), static_cast<UINT>(pixels.height),
        GUID_WICPixelFormat32bppBGRA, static_cast<UINT>(pixels.width) * 4, static_cast<UINT>(pixels.bgra.size()),
        const_cast<BYTE*>(pixels.bgra.data()), bitmap.GetAddressOf()))) return {};
    ComPtr<IWICBitmapClipper> clipper;
    const WICRect rect{crop.left, crop.top, crop.Width(), crop.Height()};
    if (FAILED(factory->CreateBitmapClipper(clipper.GetAddressOf()))
        || FAILED(clipper->Initialize(bitmap.Get(), &rect))) return {};
    IWICBitmapSource* source = clipper.Get();
    ComPtr<IWICBitmapScaler> scaler;
    constexpr int kMaxEdge = 1024;
    const auto edge = std::max(rect.Width, rect.Height);
    const auto width = static_cast<UINT>(std::max(1, rect.Width * std::min(edge, kMaxEdge) / edge));
    const auto height = static_cast<UINT>(std::max(1, rect.Height * std::min(edge, kMaxEdge) / edge));
    if (edge > kMaxEdge) {
        if (FAILED(factory->CreateBitmapScaler(scaler.GetAddressOf()))
            || FAILED(scaler->Initialize(source, width, height, WICBitmapInterpolationModeFant))) return {};
        source = scaler.Get();
    }

    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    auto format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf()))
        || FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf()))
        || FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))
        || FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), nullptr))
        || FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(width, height))
        || FAILED(frame->SetPixelFormat(&format)) || FAILED(frame->WriteSource(source, nullptr))
        || FAILED(frame->Commit()) || FAILED(encoder->Commit())) return {};
    STATSTG info{};
    if (FAILED(stream->Stat(&info, STATFLAG_NONAME)) || !info.cbSize.QuadPart || info.cbSize.QuadPart > 5u * 1024u * 1024u
        || FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) return {};
    const auto length = static_cast<ULONG>(info.cbSize.QuadPart);
    std::vector<BYTE> png(length);
    ULONG read = 0;
    if (FAILED(stream->Read(png.data(), length, &read)) || read != length) return {};

    DWORD size = 0;
    constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    if (!CryptBinaryToStringA(png.data(), length, flags, nullptr, &size) || !size) return {};
    std::string base64(size, '\0');
    if (!CryptBinaryToStringA(png.data(), length, flags, base64.data(), &size)) return {};
    base64.resize(std::char_traits<char>::length(base64.c_str()));
    return ScreenshotPng{width, height, std::move(base64)};
}
}
