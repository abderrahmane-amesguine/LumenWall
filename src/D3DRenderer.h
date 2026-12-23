#pragma once

#include "ImageLoader.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <string>

class D3DRenderer {
public:
    bool Initialize(HWND outputWindow, std::wstring& errorMessage);
    bool LoadImage(const std::wstring& filePath, std::wstring& errorMessage);
    void Resize(UINT width, UINT height);
    void Render();

    [[nodiscard]] ID3D11Device* Device() const noexcept { return device_.Get(); }

private:
    bool CreateDevice(std::wstring& errorMessage);
    bool CreateSwapChain(std::wstring& errorMessage);
    bool CreatePipeline(std::wstring& errorMessage);
    bool CreateRenderTarget(std::wstring& errorMessage);
    void UpdateFitConstants();

    HWND outputWindow_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> samplerState_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> fitConstantBuffer_;
    DecodedImage image_;
};
