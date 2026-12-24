#include "D3DRenderer.h"

#include "MediaFile.h"

#include <d3d10.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cwchar>
#include <string>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace {
struct alignas(16) FitConstants {
    float coverageX = 1.0f;
    float coverageY = 1.0f;
    float videoMode = 0.0f;
    float padding = 0.0f;
};
static_assert(sizeof(FitConstants) == 16);

std::wstring HResultMessage(const wchar_t* operation, HRESULT hr) {
    wchar_t code[32]{};
    swprintf_s(code, L"0x%08X", static_cast<unsigned int>(hr));
    return std::wstring(operation) + L" failed (HRESULT " + code + L").";
}

std::wstring CompilerDiagnostics(ID3DBlob* blob) {
    if (!blob || !blob->GetBufferPointer() || blob->GetBufferSize() == 0) return L"";
    const char* bytes = static_cast<const char*>(blob->GetBufferPointer());
    const int byteCount = static_cast<int>(blob->GetBufferSize());
    const int characterCount = MultiByteToWideChar(CP_ACP, 0, bytes, byteCount, nullptr, 0);
    if (characterCount <= 0) return L"";
    std::wstring result(static_cast<size_t>(characterCount), L'\0');
    MultiByteToWideChar(CP_ACP, 0, bytes, byteCount, result.data(), characterCount);
    return result;
}

constexpr char kShaderSource[] = R"HLSL(
struct VertexOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

VertexOutput VSMain(uint vertexId : SV_VertexID) {
    VertexOutput output;
    if (vertexId == 0) {
        output.position = float4(-1.0,  1.0, 0.0, 1.0);
        output.uv       = float2( 0.0,  0.0);
    } else if (vertexId == 1) {
        output.position = float4( 3.0,  1.0, 0.0, 1.0);
        output.uv       = float2( 2.0,  0.0);
    } else {
        output.position = float4(-1.0, -3.0, 0.0, 1.0);
        output.uv       = float2( 0.0,  2.0);
    }
    return output;
}

Texture2D wallpaperTexture : register(t0);
Texture2D wallpaperTextureUV : register(t1);
SamplerState wallpaperSampler : register(s0);
cbuffer FitData : register(b0) {
    float2 imageCoverage;
    float videoMode;
    float padding;
};

float4 PSMain(VertexOutput input) : SV_TARGET {
    float2 localUv = (input.uv - (1.0 - imageCoverage) * 0.5) / imageCoverage;
    if (any(localUv < 0.0) || any(localUv > 1.0)) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    if (videoMode > 0.5) {
        // Native NV12 GPU textures: Y plane in t0, interleaved UV in t1.
        // Convert BT.709 limited range (16-235 / 16-240) to full-range RGB.
        float y = wallpaperTexture.Sample(wallpaperSampler, localUv).r;
        float2 uv = wallpaperTextureUV.Sample(wallpaperSampler, localUv).rg;
        y = (y - 16.0 / 255.0) * (255.0 / 219.0);
        uv = (uv - 128.0 / 255.0) * (255.0 / 224.0);
        float r = y + 1.5748 * uv.y;
        float g = y - 0.1873 * uv.x - 0.4681 * uv.y;
        float b = y + 1.8556 * uv.x;
        return float4(saturate(float3(r, g, b)), 1.0);
    }
    return wallpaperTexture.Sample(wallpaperSampler, localUv);
}
)HLSL";
}

D3DRenderer::~D3DRenderer() = default;

bool D3DRenderer::Initialize(HWND outputWindow, std::wstring& errorMessage) {
    outputWindow_ = outputWindow;
    RECT client{};
    GetClientRect(outputWindow_, &client);
    width_ = static_cast<UINT>(std::max<LONG>(1, client.right - client.left));
    height_ = static_cast<UINT>(std::max<LONG>(1, client.bottom - client.top));

    if (!CreateDevice(errorMessage)) return false;
    if (!CreateSwapChain(errorMessage)) return false;
    if (!CreatePipeline(errorMessage)) return false;
    if (!CreateRenderTarget(errorMessage)) return false;
    return true;
}

bool D3DRenderer::CreateDevice(std::wstring& errorMessage) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    constexpr std::array<D3D_FEATURE_LEVEL, 4> levels = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };

    D3D_FEATURE_LEVEL selectedLevel{};
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        flags,
        levels.data(),
        static_cast<UINT>(levels.size()),
        D3D11_SDK_VERSION,
        &device_,
        &selectedLevel,
        &context_);

    // Older SDK/runtime combinations can reject the 11_1 entry with E_INVALIDARG.
    if (hr == E_INVALIDARG) {
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            flags,
            levels.data() + 1,
            static_cast<UINT>(levels.size() - 1),
            D3D11_SDK_VERSION,
            &device_,
            &selectedLevel,
            &context_);
    }

    if (FAILED(hr) && (flags & D3D11_CREATE_DEVICE_DEBUG) != 0) {
        // The optional debug layer is not installed on every Windows machine. Retry hardware without it.
        device_.Reset();
        context_.Reset();
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            levels.data() + 1,
            static_cast<UINT>(levels.size() - 1),
            D3D11_SDK_VERSION,
            &device_,
            &selectedLevel,
            &context_);
    }

    if (FAILED(hr)) {
        // Older drivers can reject the video-support flag; keep hardware
        // rendering working for images and report video decode errors clearly.
        device_.Reset();
        context_.Reset();
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels.data() + 1,
            static_cast<UINT>(levels.size() - 1),
            D3D11_SDK_VERSION,
            &device_,
            &selectedLevel,
            &context_);
    }

    if (FAILED(hr)) {
        // WARP is a compatibility fallback, not the preferred path for a wallpaper engine.
        device_.Reset();
        context_.Reset();
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels.data() + 1,
            static_cast<UINT>(levels.size() - 1),
            D3D11_SDK_VERSION,
            &device_,
            &selectedLevel,
            &context_);
    }

    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the Direct3D 11 device", hr);
        return false;
    }

    // The decode worker and the UI renderer share this device, and Media
    // Foundation's hardware decoder requires multithread protection.
    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(device_.As(&multithread))) {
        multithread->SetMultithreadProtected(TRUE);
    }
    return true;
}

bool D3DRenderer::CreateSwapChain(std::wstring& errorMessage) {
    ComPtr<IDXGIDevice> dxgiDevice;
    HRESULT hr = device_.As(&dxgiDevice);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Querying the DXGI device", hr);
        return false;
    }

    ComPtr<IDXGIAdapter> adapter;
    hr = dxgiDevice->GetAdapter(&adapter);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Getting the graphics adapter", hr);
        return false;
    }

    ComPtr<IDXGIFactory2> factory;
    hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Getting the DXGI factory", hr);
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = width_;
    description.Height = height_;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.Stereo = FALSE;
    description.SampleDesc.Count = 1;
    description.SampleDesc.Quality = 0;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.Scaling = DXGI_SCALING_STRETCH;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    description.Flags = 0;

    hr = factory->CreateSwapChainForHwnd(
        device_.Get(),
        outputWindow_,
        &description,
        nullptr,
        nullptr,
        &swapChain_);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the Direct3D swap chain", hr) +
            L"\n\nIf this persists, the current Windows shell may not support the WorkerW child-window presentation path.";
        return false;
    }

    factory->MakeWindowAssociation(outputWindow_, DXGI_MWA_NO_ALT_ENTER);
    return true;
}

bool D3DRenderer::CreatePipeline(std::wstring& errorMessage) {
    ComPtr<ID3DBlob> vertexBytecode;
    ComPtr<ID3DBlob> pixelBytecode;
    ComPtr<ID3DBlob> compileErrors;

    HRESULT hr = D3DCompile(
        kShaderSource,
        sizeof(kShaderSource) - 1,
        "LumenWall.hlsl",
        nullptr,
        nullptr,
        "VSMain",
        "vs_4_0",
        D3DCOMPILE_ENABLE_STRICTNESS,
        0,
        &vertexBytecode,
        &compileErrors);
    if (FAILED(hr)) {
        errorMessage = L"Compiling the vertex shader failed.\n" +
            CompilerDiagnostics(compileErrors.Get()) + L"\n" +
            HResultMessage(L"D3DCompile (vertex shader)", hr);
        return false;
    }

    compileErrors.Reset();
    hr = D3DCompile(
        kShaderSource,
        sizeof(kShaderSource) - 1,
        "LumenWall.hlsl",
        nullptr,
        nullptr,
        "PSMain",
        "ps_4_0",
        D3DCOMPILE_ENABLE_STRICTNESS,
        0,
        &pixelBytecode,
        &compileErrors);
    if (FAILED(hr)) {
        errorMessage = L"Compiling the pixel shader failed.\n" +
            CompilerDiagnostics(compileErrors.Get()) + L"\n" +
            HResultMessage(L"D3DCompile (pixel shader)", hr);
        return false;
    }

    hr = device_->CreateVertexShader(
        vertexBytecode->GetBufferPointer(),
        vertexBytecode->GetBufferSize(),
        nullptr,
        &vertexShader_);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the vertex shader", hr);
        return false;
    }

    hr = device_->CreatePixelShader(
        pixelBytecode->GetBufferPointer(),
        pixelBytecode->GetBufferSize(),
        nullptr,
        &pixelShader_);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the pixel shader", hr);
        return false;
    }

    D3D11_SAMPLER_DESC samplerDescription{};
    samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.ComparisonFunc = D3D11_COMPARISON_NEVER;
    samplerDescription.MinLOD = 0.0f;
    samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;

    hr = device_->CreateSamplerState(&samplerDescription, &samplerState_);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the texture sampler", hr);
        return false;
    }

    D3D11_BUFFER_DESC bufferDescription{};
    bufferDescription.ByteWidth = sizeof(FitConstants);
    bufferDescription.Usage = D3D11_USAGE_DEFAULT;
    bufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

    hr = device_->CreateBuffer(&bufferDescription, nullptr, &fitConstantBuffer_);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the fit-mode constant buffer", hr);
        return false;
    }

    return true;
}

bool D3DRenderer::CreateRenderTarget(std::wstring& errorMessage) {
    ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Getting the swap-chain back buffer", hr);
        return false;
    }

    hr = device_->CreateRenderTargetView(backBuffer.Get(), nullptr, &renderTargetView_);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the render-target view", hr);
        return false;
    }
    return true;
}

bool D3DRenderer::LoadImage(const std::wstring& filePath, std::wstring& errorMessage) {
    return LoadMedia(filePath, errorMessage);
}

bool D3DRenderer::LoadMedia(const std::wstring& filePath, std::wstring& errorMessage) {
    if (!device_ || !context_) {
        errorMessage = L"The Direct3D renderer is not initialized.";
        return false;
    }

    if (IsVideoFilePath(filePath)) {
        auto video = std::make_unique<VideoPlayer>();
        if (!video->Open(device_.Get(), context_.Get(), filePath, errorMessage)) {
            return false;
        }
        video_ = std::move(video);
        image_ = {};
        contentKind_ = ContentKind::Video;
        UpdateFitConstants();
        Render();
        return true;
    }

    DecodedImage loaded;
    if (!LoadImageTexture(device_.Get(), filePath, loaded, errorMessage)) {
        return false;
    }

    video_.reset();
    image_ = std::move(loaded);
    contentKind_ = ContentKind::Image;
    UpdateFitConstants();
    Render();
    return true;
}

void D3DRenderer::Resize(UINT width, UINT height) {
    if (!swapChain_ || width == 0 || height == 0) return;
    if (width == width_ && height == height_) return;

    width_ = width;
    height_ = height;
    renderTargetView_.Reset();
    if (context_) context_->OMSetRenderTargets(0, nullptr, nullptr);

    HRESULT hr = swapChain_->ResizeBuffers(0, width_, height_, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) {
        // The swap chain can become unusable after a display topology change.
        // Rebuild it against the same surface window before giving up.
        swapChain_.Reset();
        std::wstring ignored;
        if (!CreateSwapChain(ignored)) return;
    }

    std::wstring ignored;
    if (!CreateRenderTarget(ignored)) return;
    UpdateFitConstants();
    Render();
}

void D3DRenderer::SetFitMode(FitMode mode) {
    fitMode_ = mode;
    UpdateFitConstants();
    Render();
}

void D3DRenderer::SetPaused(bool paused) {
    if (video_) video_->SetPaused(paused);
}

bool D3DRenderer::Tick() {
    if (!video_) return false;
    if (!video_->Advance()) return false;
    if (!video_->YView() || !video_->UVView()) return false;
    Render();
    return true;
}

void D3DRenderer::UpdateFitConstants() {
    if (!fitConstantBuffer_ || width_ == 0 || height_ == 0) return;

    UINT contentWidth = 0;
    UINT contentHeight = 0;
    if (contentKind_ == ContentKind::Video && video_) {
        contentWidth = video_->Width();
        contentHeight = video_->Height();
    } else if (contentKind_ == ContentKind::Image) {
        contentWidth = image_.width;
        contentHeight = image_.height;
    }
    if (contentWidth == 0 || contentHeight == 0) return;

    const float imageAspect = static_cast<float>(contentWidth) / static_cast<float>(contentHeight);
    const float viewportAspect = static_cast<float>(width_) / static_cast<float>(height_);

    FitConstants constants{};
    constants.videoMode = contentKind_ == ContentKind::Video ? 1.0f : 0.0f;
    if (fitMode_ == FitMode::Fill) {
        // Scale up and crop the overflowing axis so the desktop is fully covered.
        if (imageAspect > viewportAspect) {
            constants.coverageX = imageAspect / viewportAspect;
        } else {
            constants.coverageY = viewportAspect / imageAspect;
        }
    } else {
        // Show the whole wallpaper and add black bars on the leftover axis.
        if (imageAspect > viewportAspect) {
            constants.coverageY = viewportAspect / imageAspect;
        } else {
            constants.coverageX = imageAspect / viewportAspect;
        }
    }
    context_->UpdateSubresource(fitConstantBuffer_.Get(), 0, nullptr, &constants, 0, 0);
}

void D3DRenderer::Render() {
    if (!context_ || !swapChain_ || !renderTargetView_ || width_ == 0 || height_ == 0) {
        return;
    }

    ID3D11ShaderResourceView* textureViews[2] = { nullptr, nullptr };
    if (contentKind_ == ContentKind::Video && video_) {
        textureViews[0] = video_->YView();
        textureViews[1] = video_->UVView();
        if (!textureViews[0] || !textureViews[1]) return;
    } else if (contentKind_ == ContentKind::Image) {
        textureViews[0] = image_.shaderResourceView.Get();
        if (!textureViews[0]) return;
    } else {
        return;
    }

    const FLOAT clearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    context_->OMSetRenderTargets(1, renderTargetView_.GetAddressOf(), nullptr);
    context_->ClearRenderTargetView(renderTargetView_.Get(), clearColor);

    D3D11_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(width_);
    viewport.Height = static_cast<float>(height_);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &viewport);

    context_->IASetInputLayout(nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context_->PSSetShader(pixelShader_.Get(), nullptr, 0);

    context_->PSSetShaderResources(0, 2, textureViews);
    ID3D11SamplerState* sampler = samplerState_.Get();
    context_->PSSetSamplers(0, 1, &sampler);
    ID3D11Buffer* constants = fitConstantBuffer_.Get();
    context_->PSSetConstantBuffers(0, 1, &constants);

    context_->Draw(3, 0);

    // Unbind the textures before a later frame or image replacement releases them.
    ID3D11ShaderResourceView* nullViews[2] = { nullptr, nullptr };
    context_->PSSetShaderResources(0, 2, nullViews);

    // Static images present with vsync; video uses a timer-paced non-blocking present.
    swapChain_->Present(contentKind_ == ContentKind::Video ? 0 : 1, 0);
}
