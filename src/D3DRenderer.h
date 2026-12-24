#pragma once

#include "ImageLoader.h"
#include "VideoPlayer.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <memory>
#include <string>

enum class FitMode {
    Fill,
    Fit
};

class D3DRenderer {
public:
    ~D3DRenderer();

    bool Initialize(HWND outputWindow, std::wstring& errorMessage);
    bool LoadMedia(const std::wstring& filePath, std::wstring& errorMessage);
    bool LoadImage(const std::wstring& filePath, std::wstring& errorMessage);
    void Resize(UINT width, UINT height);
    void Render();
    bool Tick();
    void SetFitMode(FitMode mode);
    void SetPaused(bool paused);
    [[nodiscard]] FitMode Mode() const noexcept { return fitMode_; }
    [[nodiscard]] bool IsVideo() const noexcept { return contentKind_ == ContentKind::Video; }

    [[nodiscard]] ID3D11Device* Device() const noexcept { return device_.Get(); }

private:
    enum class ContentKind {
        None,
        Image,
        Video
    };

    bool CreateDevice(std::wstring& errorMessage);
    bool CreateSwapChain(std::wstring& errorMessage);
    bool CreatePipeline(std::wstring& errorMessage);
    bool CreateRenderTarget(std::wstring& errorMessage);
    void UpdateFitConstants();

    HWND outputWindow_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;
    FitMode fitMode_ = FitMode::Fill;
    ContentKind contentKind_ = ContentKind::None;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> samplerState_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> fitConstantBuffer_;
    DecodedImage image_;
    std::unique_ptr<VideoPlayer> video_;
};
