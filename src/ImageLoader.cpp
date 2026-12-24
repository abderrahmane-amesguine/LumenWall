#include "ImageLoader.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstring>
#include <cwchar>
#include <limits>
#include <new>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
constexpr UINT kMaximumDimension = 16384;
constexpr std::uint64_t kMaximumDecodedBytes = 512ull * 1024ull * 1024ull;

std::wstring HResultMessage(const wchar_t* operation, HRESULT hr) {
    wchar_t code[32]{};
    swprintf_s(code, L"0x%08X", static_cast<unsigned int>(hr));
    return std::wstring(operation) + L" failed (HRESULT " + code + L").";
}
}

bool LoadImageTexture(
    ID3D11Device* device,
    const std::wstring& filePath,
    DecodedImage& output,
    std::wstring& errorMessage) {

    if (!device) {
        errorMessage = L"The Direct3D device is not available.";
        return false;
    }

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the Windows Imaging Component factory", hr);
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromFilename(
        filePath.c_str(),
        nullptr,
        GENERIC_READ,
        WICDecodeMetadataCacheOnLoad,
        &decoder);
    if (FAILED(hr)) {
        errorMessage = L"Windows could not decode this image. Try a PNG, JPEG, BMP, GIF, or TIFF file.\n\n" +
            HResultMessage(L"Opening the image", hr);
        return false;
    }

    // Phase 1 deliberately loads only the first frame. Animated GIF playback is a later milestone.
    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Reading the first image frame", hr);
        return false;
    }

    UINT width = 0;
    UINT height = 0;
    hr = frame->GetSize(&width, &height);
    if (FAILED(hr) || width == 0 || height == 0) {
        errorMessage = L"The image has invalid dimensions.";
        return false;
    }

    if (width > kMaximumDimension || height > kMaximumDimension) {
        errorMessage = L"This image is larger than the Phase 1 limit of 16384 pixels on either axis.";
        return false;
    }

    const std::uint64_t stride64 = static_cast<std::uint64_t>(width) * 4ull;
    const std::uint64_t byteCount64 = stride64 * static_cast<std::uint64_t>(height);
    if (stride64 > std::numeric_limits<UINT>::max() || byteCount64 > kMaximumDecodedBytes) {
        errorMessage = L"This image requires too much decoded memory (Phase 1 limit: 512 MiB).";
        return false;
    }

    ComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(&converter);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the image format converter", hr);
        return false;
    }

    hr = converter->Initialize(
        frame.Get(),
        GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Converting the image to RGBA", hr);
        return false;
    }

    const UINT stride = static_cast<UINT>(stride64);
    const UINT byteCount = static_cast<UINT>(byteCount64);
    std::vector<std::uint8_t> pixels;
    try {
        pixels.resize(byteCount);
    } catch (const std::bad_alloc&) {
        errorMessage = L"There is not enough system memory to decode this image.";
        return false;
    }

    hr = converter->CopyPixels(nullptr, stride, byteCount, pixels.data());
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Copying decoded image pixels", hr);
        return false;
    }

    D3D11_TEXTURE2D_DESC textureDescription{};
    textureDescription.Width = width;
    textureDescription.Height = height;
    textureDescription.MipLevels = 1;
    textureDescription.ArraySize = 1;
    textureDescription.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDescription.SampleDesc.Count = 1;
    textureDescription.Usage = D3D11_USAGE_DEFAULT;
    textureDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initialData{};
    initialData.pSysMem = pixels.data();
    initialData.SysMemPitch = stride;
    initialData.SysMemSlicePitch = byteCount;

    ComPtr<ID3D11Texture2D> texture;
    hr = device->CreateTexture2D(&textureDescription, &initialData, &texture);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Uploading the image to the GPU", hr);
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC viewDescription{};
    viewDescription.Format = textureDescription.Format;
    viewDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    viewDescription.Texture2D.MipLevels = 1;

    DecodedImage loaded;
    hr = device->CreateShaderResourceView(texture.Get(), &viewDescription, &loaded.shaderResourceView);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the image texture view", hr);
        return false;
    }

    loaded.width = width;
    loaded.height = height;
    output = std::move(loaded);
    return true;
}

HBITMAP LoadBitmapFromResourceWIC(
    HINSTANCE instance,
    UINT resourceId,
    UINT& width,
    UINT& height) {

    width = 0;
    height = 0;

    HRSRC resource = FindResourceW(instance, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
    if (!resource) return nullptr;
    const DWORD resourceSize = SizeofResource(instance, resource);
    if (resourceSize == 0) return nullptr;

    HGLOBAL resourceData = LoadResource(instance, resource);
    if (!resourceData) return nullptr;
    const void* resourceBytes = LockResource(resourceData);
    if (!resourceBytes) return nullptr;

    HGLOBAL streamMemory = GlobalAlloc(GMEM_MOVEABLE, resourceSize);
    if (!streamMemory) return nullptr;
    void* streamBytes = GlobalLock(streamMemory);
    if (!streamBytes) {
        GlobalFree(streamMemory);
        return nullptr;
    }
    std::memcpy(streamBytes, resourceBytes, resourceSize);
    GlobalUnlock(streamMemory);

    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(streamMemory, TRUE, &stream))) {
        GlobalFree(streamMemory);
        return nullptr;
    }

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return nullptr;

    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromStream(
        stream.Get(),
        nullptr,
        WICDecodeMetadataCacheOnLoad,
        &decoder);
    if (FAILED(hr)) return nullptr;

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr)) return nullptr;

    UINT pixelWidth = 0;
    UINT pixelHeight = 0;
    hr = frame->GetSize(&pixelWidth, &pixelHeight);
    if (FAILED(hr) || pixelWidth == 0 || pixelHeight == 0) return nullptr;

    ComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(&converter);
    if (FAILED(hr)) return nullptr;

    hr = converter->Initialize(
        frame.Get(),
        GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) return nullptr;

    const std::uint64_t stride64 = static_cast<std::uint64_t>(pixelWidth) * 4ull;
    const std::uint64_t byteCount64 = stride64 * static_cast<std::uint64_t>(pixelHeight);
    if (stride64 > std::numeric_limits<UINT>::max() ||
        byteCount64 > std::numeric_limits<UINT>::max()) {
        return nullptr;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(pixelWidth);
    info.bmiHeader.biHeight = -static_cast<LONG>(pixelHeight);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* dibBits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    if (!bitmap || !dibBits) {
        if (bitmap) DeleteObject(bitmap);
        return nullptr;
    }

    hr = converter->CopyPixels(
        nullptr,
        static_cast<UINT>(stride64),
        static_cast<UINT>(byteCount64),
        static_cast<BYTE*>(dibBits));
    if (FAILED(hr)) {
        DeleteObject(bitmap);
        return nullptr;
    }

    width = pixelWidth;
    height = pixelHeight;
    return bitmap;
}
