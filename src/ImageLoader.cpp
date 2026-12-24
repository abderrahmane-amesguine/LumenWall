#include "ImageLoader.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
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
constexpr UINT kMaximumAnimatedFrames = 300;
constexpr UINT kDefaultGifDelayMs = 100;
constexpr UINT kMinimumGifDelayMs = 20;

std::wstring HResultMessage(const wchar_t* operation, HRESULT hr) {
    wchar_t code[32]{};
    swprintf_s(code, L"0x%08X", static_cast<unsigned int>(hr));
    return std::wstring(operation) + L" failed (HRESULT " + code + L").";
}

bool CreateRgbaTextureView(
    ID3D11Device* device,
    UINT width,
    UINT height,
    const std::uint8_t* pixels,
    ComPtr<ID3D11ShaderResourceView>& outView,
    std::wstring& errorMessage) {

    const UINT stride = width * 4u;
    const UINT byteCount = stride * height;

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
    initialData.pSysMem = pixels;
    initialData.SysMemPitch = stride;
    initialData.SysMemSlicePitch = byteCount;

    ComPtr<ID3D11Texture2D> texture;
    HRESULT hr = device->CreateTexture2D(&textureDescription, &initialData, &texture);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Uploading the image to the GPU", hr);
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC viewDescription{};
    viewDescription.Format = textureDescription.Format;
    viewDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    viewDescription.Texture2D.MipLevels = 1;

    hr = device->CreateShaderResourceView(texture.Get(), &viewDescription, &outView);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the image texture view", hr);
        return false;
    }
    return true;
}

bool ReadMetadataUInt(IWICMetadataQueryReader* reader, const wchar_t* query, UINT& value) {
    if (!reader) return false;
    PROPVARIANT prop;
    PropVariantInit(&prop);
    const HRESULT hr = reader->GetMetadataByName(query, &prop);
    bool ok = false;
    if (SUCCEEDED(hr)) {
        if (prop.vt == VT_UI1) {
            value = prop.bVal;
            ok = true;
        } else if (prop.vt == VT_UI2) {
            value = prop.uiVal;
            ok = true;
        } else if (prop.vt == VT_UI4) {
            value = prop.ulVal;
            ok = true;
        }
    }
    PropVariantClear(&prop);
    return ok;
}

void CompositeRgbaOver(
    std::vector<std::uint8_t>& canvas,
    UINT canvasWidth,
    UINT canvasHeight,
    const std::vector<std::uint8_t>& patch,
    UINT patchLeft,
    UINT patchTop,
    UINT patchWidth,
    UINT patchHeight) {

    const UINT maxX = std::min(canvasWidth, patchLeft + patchWidth);
    const UINT maxY = std::min(canvasHeight, patchTop + patchHeight);
    for (UINT y = patchTop; y < maxY; ++y) {
        const UINT srcY = y - patchTop;
        for (UINT x = patchLeft; x < maxX; ++x) {
            const UINT srcX = x - patchLeft;
            const size_t srcIdx = (static_cast<size_t>(srcY) * patchWidth + srcX) * 4u;
            const size_t dstIdx = (static_cast<size_t>(y) * canvasWidth + x) * 4u;
            const std::uint8_t srcA = patch[srcIdx + 3];
            if (srcA == 0) continue;
            if (srcA == 255) {
                canvas[dstIdx + 0] = patch[srcIdx + 0];
                canvas[dstIdx + 1] = patch[srcIdx + 1];
                canvas[dstIdx + 2] = patch[srcIdx + 2];
                canvas[dstIdx + 3] = 255;
            } else {
                const std::uint32_t invA = 255u - srcA;
                const std::uint32_t dstA = canvas[dstIdx + 3];
                const std::uint32_t outA = srcA + (dstA * invA + 127u) / 255u;
                for (size_t c = 0; c < 3; ++c) {
                    const std::uint32_t num =
                        static_cast<std::uint32_t>(patch[srcIdx + c]) * srcA +
                        static_cast<std::uint32_t>(canvas[dstIdx + c]) * ((dstA * invA + 127u) / 255u);
                    canvas[dstIdx + c] = outA > 0 ? static_cast<std::uint8_t>(std::min<std::uint32_t>(255u, num / outA)) : 0;
                }
                canvas[dstIdx + 3] = static_cast<std::uint8_t>(outA);
            }
        }
    }
}

void ClearCanvasRect(
    std::vector<std::uint8_t>& canvas,
    UINT canvasWidth,
    UINT canvasHeight,
    UINT rectLeft,
    UINT rectTop,
    UINT rectWidth,
    UINT rectHeight) {

    const UINT maxX = std::min(canvasWidth, rectLeft + rectWidth);
    const UINT maxY = std::min(canvasHeight, rectTop + rectHeight);
    for (UINT y = rectTop; y < maxY; ++y) {
        std::uint8_t* row = canvas.data() + (static_cast<size_t>(y) * canvasWidth + rectLeft) * 4u;
        std::memset(row, 0, static_cast<size_t>(maxX - rectLeft) * 4u);
    }
}
} // namespace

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
        errorMessage = L"Windows could not decode this image. Try a PNG, JPEG, BMP, GIF, TIFF, or WebP file.\n\n" +
            HResultMessage(L"Opening the image", hr);
        return false;
    }

    UINT frameCount = 0;
    if (FAILED(decoder->GetFrameCount(&frameCount)) || frameCount == 0) {
        errorMessage = L"This image contains no decodable frames.";
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> firstFrame;
    hr = decoder->GetFrame(0, &firstFrame);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Reading the first image frame", hr);
        return false;
    }

    UINT firstWidth = 0;
    UINT firstHeight = 0;
    hr = firstFrame->GetSize(&firstWidth, &firstHeight);
    if (FAILED(hr) || firstWidth == 0 || firstHeight == 0) {
        errorMessage = L"The image has invalid dimensions.";
        return false;
    }

    UINT canvasWidth = firstWidth;
    UINT canvasHeight = firstHeight;
    if (frameCount > 1) {
        ComPtr<IWICMetadataQueryReader> globalMeta;
        if (SUCCEEDED(decoder->GetMetadataQueryReader(&globalMeta)) && globalMeta) {
            UINT logicalW = 0;
            UINT logicalH = 0;
            if (ReadMetadataUInt(globalMeta.Get(), L"/logscrdesc/Width", logicalW) && logicalW > 0) {
                canvasWidth = logicalW;
            }
            if (ReadMetadataUInt(globalMeta.Get(), L"/logscrdesc/Height", logicalH) && logicalH > 0) {
                canvasHeight = logicalH;
            }
        }
    }

    if (canvasWidth > kMaximumDimension || canvasHeight > kMaximumDimension) {
        errorMessage = L"This image is larger than the 16384-pixel limit on either axis.";
        return false;
    }

    const std::uint64_t stride64 = static_cast<std::uint64_t>(canvasWidth) * 4ull;
    const std::uint64_t frameBytes64 = stride64 * static_cast<std::uint64_t>(canvasHeight);
    if (stride64 > std::numeric_limits<UINT>::max() || frameBytes64 > kMaximumDecodedBytes) {
        errorMessage = L"This image requires too much decoded memory (limit: 512 MiB).";
        return false;
    }

    if (frameCount == 1) {
        ComPtr<IWICFormatConverter> converter;
        hr = factory->CreateFormatConverter(&converter);
        if (FAILED(hr)) {
            errorMessage = HResultMessage(L"Creating the image format converter", hr);
            return false;
        }

        hr = converter->Initialize(
            firstFrame.Get(),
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
        const UINT byteCount = static_cast<UINT>(frameBytes64);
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

        ImageFrame frameItem;
        if (!CreateRgbaTextureView(device, canvasWidth, canvasHeight, pixels.data(),
                frameItem.shaderResourceView, errorMessage)) {
            return false;
        }

        DecodedImage loaded;
        loaded.width = canvasWidth;
        loaded.height = canvasHeight;
        loaded.frames.push_back(std::move(frameItem));
        output = std::move(loaded);
        return true;
    }

    // Animated image (e.g., multi-frame GIF): composite each frame onto the logical canvas.
    const UINT maxFramesByMem = static_cast<UINT>(std::max<std::uint64_t>(
        1, kMaximumDecodedBytes / std::max<std::uint64_t>(1, frameBytes64)));
    const UINT framesToDecode = std::min({ frameCount, kMaximumAnimatedFrames, maxFramesByMem });

    std::vector<std::uint8_t> canvas;
    std::vector<std::uint8_t> previousCanvas;
    try {
        canvas.assign(static_cast<size_t>(frameBytes64), 0);
    } catch (const std::bad_alloc&) {
        errorMessage = L"There is not enough system memory to decode this animated image.";
        return false;
    }

    DecodedImage loaded;
    loaded.width = canvasWidth;
    loaded.height = canvasHeight;
    loaded.frames.reserve(framesToDecode);

    for (UINT i = 0; i < framesToDecode; ++i) {
        ComPtr<IWICBitmapFrameDecode> frame;
        if (i == 0) {
            frame = firstFrame;
        } else if (FAILED(decoder->GetFrame(i, &frame)) || !frame) {
            break;
        }

        UINT frameW = 0;
        UINT frameH = 0;
        if (FAILED(frame->GetSize(&frameW, &frameH)) || frameW == 0 || frameH == 0) continue;

        UINT frameLeft = 0;
        UINT frameTop = 0;
        UINT delayCentisec = 0;
        UINT disposal = 0;
        ComPtr<IWICMetadataQueryReader> frameMeta;
        if (SUCCEEDED(frame->GetMetadataQueryReader(&frameMeta)) && frameMeta) {
            ReadMetadataUInt(frameMeta.Get(), L"/imgdesc/Left", frameLeft);
            ReadMetadataUInt(frameMeta.Get(), L"/imgdesc/Top", frameTop);
            ReadMetadataUInt(frameMeta.Get(), L"/grctlext/Delay", delayCentisec);
            ReadMetadataUInt(frameMeta.Get(), L"/grctlext/Disposal", disposal);
        }

        if (disposal == 3) {
            previousCanvas = canvas;
        }

        ComPtr<IWICFormatConverter> converter;
        hr = factory->CreateFormatConverter(&converter);
        if (FAILED(hr)) break;
        hr = converter->Initialize(
            frame.Get(),
            GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom);
        if (FAILED(hr)) break;

        const std::uint64_t patchStride64 = static_cast<std::uint64_t>(frameW) * 4ull;
        const std::uint64_t patchBytes64 = patchStride64 * static_cast<std::uint64_t>(frameH);
        if (patchBytes64 > kMaximumDecodedBytes) break;

        std::vector<std::uint8_t> patch(static_cast<size_t>(patchBytes64));
        hr = converter->CopyPixels(nullptr, static_cast<UINT>(patchStride64),
            static_cast<UINT>(patchBytes64), patch.data());
        if (FAILED(hr)) break;

        CompositeRgbaOver(canvas, canvasWidth, canvasHeight, patch, frameLeft, frameTop, frameW, frameH);

        ImageFrame uploaded;
        uploaded.delayMs = delayCentisec == 0
            ? kDefaultGifDelayMs
            : std::max(kMinimumGifDelayMs, delayCentisec * 10u);
        if (!CreateRgbaTextureView(device, canvasWidth, canvasHeight, canvas.data(),
                uploaded.shaderResourceView, errorMessage)) {
            return false;
        }
        loaded.frames.push_back(std::move(uploaded));

        if (disposal == 2) {
            ClearCanvasRect(canvas, canvasWidth, canvasHeight, frameLeft, frameTop, frameW, frameH);
        } else if (disposal == 3 && !previousCanvas.empty()) {
            canvas = std::move(previousCanvas);
        }
    }

    if (loaded.frames.empty()) {
        errorMessage = L"Could not decode any frames from this animated image.";
        return false;
    }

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
