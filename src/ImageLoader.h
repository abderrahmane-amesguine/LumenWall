#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <string>
#include <vector>

struct ImageFrame {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> shaderResourceView;
    UINT delayMs = 100;
};

struct DecodedImage {
    std::vector<ImageFrame> frames;
    UINT width = 0;
    UINT height = 0;

    [[nodiscard]] bool IsAnimated() const noexcept { return frames.size() > 1; }
    [[nodiscard]] ID3D11ShaderResourceView* FrameView(size_t index) const noexcept {
        return index < frames.size() ? frames[index].shaderResourceView.Get() : nullptr;
    }
};

bool LoadImageTexture(
    ID3D11Device* device,
    const std::wstring& filePath,
    DecodedImage& output,
    std::wstring& errorMessage);

// Decodes a PNG RCDATA resource through WIC into a premultiplied 32-bit DIB
// section suitable for AlphaBlend. Returns nullptr on failure.
HBITMAP LoadBitmapFromResourceWIC(
    HINSTANCE instance,
    UINT resourceId,
    UINT& width,
    UINT& height);
