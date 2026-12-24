#pragma once

#include "ImageLoader.h"
#include "VideoPlayer.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

enum class FitMode {
    Fill,
    Fit
};

struct MonitorSurface {
    HMONITOR monitor = nullptr;
    HWND window = nullptr;
    UINT width = 0;
    UINT height = 0;
};

class D3DRenderer {
public:
    ~D3DRenderer();

    bool Initialize(const std::vector<MonitorSurface>& surfaces, std::wstring& errorMessage);
    bool SyncSurfaces(const std::vector<MonitorSurface>& surfaces);
    bool LoadMedia(const std::wstring& filePath, std::wstring& errorMessage);
    bool LoadImage(const std::wstring& filePath, std::wstring& errorMessage);
    void ClearMedia();
    void Resize(HWND window, UINT width, UINT height);
    void Render();
    bool Tick();
    void SetFitMode(FitMode mode);
    void SetPaused(bool paused);
    void SetVolume(float volume);
    void SetMuted(bool muted);

    [[nodiscard]] FitMode Mode() const noexcept { return fitMode_; }
    [[nodiscard]] bool IsVideo() const noexcept { return contentKind_ == ContentKind::Video; }
    [[nodiscard]] bool IsAnimated() const noexcept {
        return contentKind_ == ContentKind::Video ||
            (contentKind_ == ContentKind::Image && image_.IsAnimated());
    }
    [[nodiscard]] bool HasAudio() const noexcept { return video_ && video_->HasAudio(); }
    [[nodiscard]] size_t MonitorCount() const noexcept { return targets_.size(); }
    [[nodiscard]] size_t HdrMonitorCount() const noexcept;

    [[nodiscard]] ID3D11Device* Device() const noexcept { return device_.Get(); }

private:
    enum class ContentKind {
        None,
        Image,
        Video
    };

    struct MonitorTarget {
        HMONITOR monitor = nullptr;
        HWND window = nullptr;
        UINT width = 0;
        UINT height = 0;
        bool isHdr = false;
        float sdrWhiteScale = 2.5f;
        Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView;
    };

    bool CreateDevice(std::wstring& errorMessage);
    bool CreateSwapChainForTarget(MonitorTarget& target, std::wstring& errorMessage);
    bool CreateRenderTargetForTarget(MonitorTarget& target, std::wstring& errorMessage);
    bool CreatePipeline(std::wstring& errorMessage);
    void QueryMonitorHdrState(HMONITOR monitor, bool& isHdr, float& sdrWhiteScale) const;
    void UpdateConstantsForTarget(const MonitorTarget& target);
    void RenderTarget(MonitorTarget& target);

    FitMode fitMode_ = FitMode::Fill;
    ContentKind contentKind_ = ContentKind::None;
    float volume_ = 0.7f;
    bool muted_ = false;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> samplerState_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> fitConstantBuffer_;

    std::vector<MonitorTarget> targets_;
    DecodedImage image_;
    size_t gifFrameIndex_ = 0;
    ULONGLONG nextGifFrameAt_ = 0;
    std::unique_ptr<VideoPlayer> video_;
};
