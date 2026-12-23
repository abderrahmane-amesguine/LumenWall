#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <string>

struct DecodedImage {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> shaderResourceView;
    UINT width = 0;
    UINT height = 0;
};

bool LoadImageTexture(
    ID3D11Device* device,
    const std::wstring& filePath,
    DecodedImage& output,
    std::wstring& errorMessage);
