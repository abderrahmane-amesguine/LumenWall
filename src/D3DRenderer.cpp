#include "D3DRenderer.h"

#include "MediaFile.h"

#include <d3d10.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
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
    float yuvMatrix = 0.0f;     // 0 = BT.709, 1 = BT.601, 2 = BT.2020
    float fullRange = 0.0f;     // 0 = limited (16..235), 1 = full (0..255)
    float transferMode = 0.0f;  // 0 = SDR/709, 1 = PQ ST 2084, 2 = HLG
    float outputHdr = 0.0f;     // 0 = SDR B8G8R8A8, 1 = scRGB FP16
    float sdrWhiteScale = 1.0f; // SDR content scale in scRGB (nits / 80.0)
};
static_assert(sizeof(FitConstants) == 32);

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

float QueryMonitorSdrWhiteScale(const wchar_t* gdiDeviceName) {
    if (!gdiDeviceName || !*gdiDeviceName) return 2.5f;

    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS ||
        pathCount == 0) {
        return 2.5f;
    }

    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
            &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) {
        return 2.5f;
    }
    paths.resize(pathCount);

    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName{};
        sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sourceName.header.size = sizeof(sourceName);
        sourceName.header.adapterId = path.sourceInfo.adapterId;
        sourceName.header.id = path.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&sourceName.header) != ERROR_SUCCESS) continue;
        if (_wcsicmp(sourceName.viewGdiDeviceName, gdiDeviceName) != 0) continue;

        DISPLAYCONFIG_SDR_WHITE_LEVEL whiteLevel{};
        whiteLevel.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        whiteLevel.header.size = sizeof(whiteLevel);
        whiteLevel.header.adapterId = path.targetInfo.adapterId;
        whiteLevel.header.id = path.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&whiteLevel.header) == ERROR_SUCCESS &&
            whiteLevel.SDRWhiteLevel >= 1000) {
            return std::clamp(static_cast<float>(whiteLevel.SDRWhiteLevel) / 1000.0f, 1.0f, 10.0f);
        }
    }
    return 2.5f;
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
    float yuvMatrix;
    float fullRange;
    float transferMode;
    float outputHdr;
    float sdrWhiteScale;
};

float3 SrgbToLinear(float3 c) {
    c = max(c, 0.0);
    return (c <= 0.04045) ? (c / 12.92) : pow((c + 0.055) / 1.055, 2.4);
}

float3 LinearToSrgb(float3 c) {
    c = saturate(c);
    return (c <= 0.0031308) ? (c * 12.92) : (1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

// ST 2084 PQ EOTF -> linear display nits / 80.0 (Windows scRGB unit).
float3 PqToScRgb(float3 n) {
    n = saturate(n);
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    float3 np = pow(n, 1.0 / m2);
    float3 num = max(np - c1, 0.0);
    float3 den = max(c2 - c3 * np, 1e-6);
    float3 lin = pow(num / den, 1.0 / m1);
    return lin * (10000.0 / 80.0);
}

// HLG inverse OETF -> linear scRGB scaled for ~1000 nit peak.
float3 HlgToScRgb(float3 e) {
    e = saturate(e);
    const float a = 0.17883277;
    const float b = 0.28466892;
    const float c = 0.55991073;
    float3 lin;
    lin.r = (e.r <= 0.5) ? (e.r * e.r / 3.0) : ((exp((e.r - c) / a) + b) / 12.0);
    lin.g = (e.g <= 0.5) ? (e.g * e.g / 3.0) : ((exp((e.g - c) / a) + b) / 12.0);
    lin.b = (e.b <= 0.5) ? (e.b * e.b / 3.0) : ((exp((e.b - c) / a) + b) / 12.0);
    return lin * (1000.0 / 80.0);
}

float3 Bt2020ToBt709(float3 c) {
    float3 r;
    r.r =  1.660491 * c.r - 0.587641 * c.g - 0.072850 * c.b;
    r.g = -0.124550 * c.r + 1.132900 * c.g - 0.008349 * c.b;
    r.b = -0.018151 * c.r - 0.100579 * c.g + 1.118730 * c.b;
    return max(r, 0.0);
}

float3 YuvToRgb(float ySample, float2 uvSample) {
    float y = ySample;
    float2 uv = uvSample;
    if (fullRange > 0.5) {
        uv = uv - (128.0 / 255.0);
    } else {
        y = (y - 16.0 / 255.0) * (255.0 / 219.0);
        uv = (uv - 128.0 / 255.0) * (255.0 / 224.0);
    }

    float3 rgb;
    if (yuvMatrix > 1.5) {
        // BT.2020 NCL
        rgb.r = y + 1.4746 * uv.y;
        rgb.g = y - 0.16455 * uv.x - 0.57135 * uv.y;
        rgb.b = y + 1.8814 * uv.x;
    } else if (yuvMatrix > 0.5) {
        // BT.601
        rgb.r = y + 1.4020 * uv.y;
        rgb.g = y - 0.344136 * uv.x - 0.714136 * uv.y;
        rgb.b = y + 1.7720 * uv.x;
    } else {
        // BT.709
        rgb.r = y + 1.5748 * uv.y;
        rgb.g = y - 0.1873 * uv.x - 0.4681 * uv.y;
        rgb.b = y + 1.8556 * uv.x;
    }
    return saturate(rgb);
}

float4 PSMain(VertexOutput input) : SV_TARGET {
    float2 localUv = (input.uv - (1.0 - imageCoverage) * 0.5) / imageCoverage;
    if (any(localUv < 0.0) || any(localUv > 1.0)) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    float3 rgb;
    if (videoMode > 0.5) {
        float y = wallpaperTexture.Sample(wallpaperSampler, localUv).r;
        float2 uv = wallpaperTextureUV.Sample(wallpaperSampler, localUv).rg;
        rgb = YuvToRgb(y, uv);
    } else {
        rgb = wallpaperTexture.Sample(wallpaperSampler, localUv).rgb;
    }

    // Fast path for SDR content on SDR monitor with BT.709/BT.601 primaries.
    if (outputHdr < 0.5 && transferMode < 0.5 && yuvMatrix < 1.5) {
        return float4(rgb, 1.0);
    }

    float3 linearRgb;
    if (transferMode > 1.5) {
        linearRgb = HlgToScRgb(rgb);
    } else if (transferMode > 0.5) {
        linearRgb = PqToScRgb(rgb);
    } else {
        linearRgb = SrgbToLinear(rgb);
    }

    if (yuvMatrix > 1.5) {
        linearRgb = Bt2020ToBt709(linearRgb);
    }

    if (outputHdr > 0.5) {
        if (transferMode < 0.5) {
            linearRgb *= sdrWhiteScale;
        }
        return float4(linearRgb, 1.0);
    }

    // Tone-map HDR content down to SDR when displayed on an SDR monitor.
    if (transferMode >= 0.5) {
        float3 scaled = linearRgb / max(sdrWhiteScale, 1.0);
        linearRgb = scaled / (1.0 + scaled * 0.25);
    }
    return float4(LinearToSrgb(linearRgb), 1.0);
}
)HLSL";
} // namespace

D3DRenderer::~D3DRenderer() = default;

size_t D3DRenderer::HdrMonitorCount() const noexcept {
    size_t count = 0;
    for (const MonitorTarget& target : targets_) {
        if (target.isHdr) ++count;
    }
    return count;
}

bool D3DRenderer::Initialize(const std::vector<MonitorSurface>& surfaces, std::wstring& errorMessage) {
    if (surfaces.empty()) {
        errorMessage = L"No active display monitors were found.";
        return false;
    }

    if (!CreateDevice(errorMessage)) return false;
    if (!CreatePipeline(errorMessage)) return false;

    targets_.clear();
    targets_.reserve(surfaces.size());
    for (const MonitorSurface& surface : surfaces) {
        MonitorTarget target;
        target.monitor = surface.monitor;
        target.window = surface.window;
        target.width = std::max<UINT>(1, surface.width);
        target.height = std::max<UINT>(1, surface.height);
        if (!CreateSwapChainForTarget(target, errorMessage)) return false;
        if (!CreateRenderTargetForTarget(target, errorMessage)) return false;
        targets_.push_back(std::move(target));
    }
    return true;
}

bool D3DRenderer::SyncSurfaces(const std::vector<MonitorSurface>& surfaces) {
    if (!device_ || surfaces.empty()) return false;

    std::vector<MonitorTarget> nextTargets;
    nextTargets.reserve(surfaces.size());

    for (const MonitorSurface& surface : surfaces) {
        bool reused = false;
        for (auto it = targets_.begin(); it != targets_.end(); ++it) {
            if (it->window == surface.window && it->swapChain) {
                MonitorTarget existing = std::move(*it);
                targets_.erase(it);
                existing.monitor = surface.monitor;

                bool nowHdr = false;
                float nowWhite = 2.5f;
                QueryMonitorHdrState(existing.monitor, nowHdr, nowWhite);
                existing.sdrWhiteScale = nowWhite;

                const UINT newWidth = std::max<UINT>(1, surface.width);
                const UINT newHeight = std::max<UINT>(1, surface.height);
                if (nowHdr != existing.isHdr) {
                    existing.renderTargetView.Reset();
                    existing.swapChain.Reset();
                    existing.width = newWidth;
                    existing.height = newHeight;
                    std::wstring ignored;
                    if (CreateSwapChainForTarget(existing, ignored) &&
                        CreateRenderTargetForTarget(existing, ignored)) {
                        nextTargets.push_back(std::move(existing));
                        reused = true;
                    }
                } else {
                    if (newWidth != existing.width || newHeight != existing.height) {
                        existing.width = newWidth;
                        existing.height = newHeight;
                        existing.renderTargetView.Reset();
                        if (context_) context_->OMSetRenderTargets(0, nullptr, nullptr);
                        if (FAILED(existing.swapChain->ResizeBuffers(
                                0, existing.width, existing.height, DXGI_FORMAT_UNKNOWN, 0))) {
                            existing.swapChain.Reset();
                            std::wstring ignored;
                            CreateSwapChainForTarget(existing, ignored);
                        }
                        std::wstring ignored;
                        CreateRenderTargetForTarget(existing, ignored);
                    }
                    nextTargets.push_back(std::move(existing));
                    reused = true;
                }
                break;
            }
        }

        if (!reused) {
            MonitorTarget created;
            created.monitor = surface.monitor;
            created.window = surface.window;
            created.width = std::max<UINT>(1, surface.width);
            created.height = std::max<UINT>(1, surface.height);
            std::wstring ignored;
            if (CreateSwapChainForTarget(created, ignored) &&
                CreateRenderTargetForTarget(created, ignored)) {
                nextTargets.push_back(std::move(created));
            }
        }
    }

    targets_ = std::move(nextTargets);
    Render();
    return !targets_.empty();
}

void D3DRenderer::QueryMonitorHdrState(HMONITOR monitor, bool& isHdr, float& sdrWhiteScale) const {
    isHdr = false;
    sdrWhiteScale = 2.5f;
    if (!device_ || !monitor) return;

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(device_.As(&dxgiDevice))) return;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter))) return;

    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIOutput> output;
        if (adapter->EnumOutputs(i, &output) == DXGI_ERROR_NOT_FOUND) break;
        if (!output) continue;

        ComPtr<IDXGIOutput6> output6;
        if (SUCCEEDED(output.As(&output6))) {
            DXGI_OUTPUT_DESC1 desc1{};
            if (SUCCEEDED(output6->GetDesc1(&desc1)) && desc1.Monitor == monitor) {
                isHdr = (desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
                if (isHdr) {
                    sdrWhiteScale = QueryMonitorSdrWhiteScale(desc1.DeviceName);
                }
                return;
            }
        }
    }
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

    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(device_.As(&multithread))) {
        multithread->SetMultithreadProtected(TRUE);
    }
    return true;
}

bool D3DRenderer::CreateSwapChainForTarget(MonitorTarget& target, std::wstring& errorMessage) {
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

    QueryMonitorHdrState(target.monitor, target.isHdr, target.sdrWhiteScale);

    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = target.width;
    description.Height = target.height;
    description.Format = target.isHdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
    description.Stereo = FALSE;
    description.SampleDesc.Count = 1;
    description.SampleDesc.Quality = 0;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.Scaling = DXGI_SCALING_STRETCH;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    description.Flags = 0;

    ComPtr<IDXGISwapChain1> swapChain1;
    hr = factory->CreateSwapChainForHwnd(
        device_.Get(),
        target.window,
        &description,
        nullptr,
        nullptr,
        &swapChain1);
    if (FAILED(hr) && target.isHdr) {
        target.isHdr = false;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        hr = factory->CreateSwapChainForHwnd(
            device_.Get(),
            target.window,
            &description,
            nullptr,
            nullptr,
            &swapChain1);
    }
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the Direct3D swap chain", hr) +
            L"\n\nIf this persists, the current Windows shell may not support the WorkerW child-window presentation path.";
        return false;
    }

    hr = swapChain1.As(&target.swapChain);
    if (FAILED(hr) || !target.swapChain) {
        errorMessage = HResultMessage(L"Querying IDXGISwapChain3", hr);
        return false;
    }

    if (target.isHdr) {
        if (FAILED(target.swapChain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709))) {
            target.isHdr = false;
        }
    } else {
        target.swapChain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    }

    factory->MakeWindowAssociation(target.window, DXGI_MWA_NO_ALT_ENTER);
    return true;
}

bool D3DRenderer::CreateRenderTargetForTarget(MonitorTarget& target, std::wstring& errorMessage) {
    if (!target.swapChain) return false;
    ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT hr = target.swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Getting the swap-chain back buffer", hr);
        return false;
    }

    hr = device_->CreateRenderTargetView(backBuffer.Get(), nullptr, &target.renderTargetView);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the render-target view", hr);
        return false;
    }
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
        video->SetVolume(volume_);
        video->SetMuted(muted_);
        if (!video->Open(device_.Get(), context_.Get(), filePath, errorMessage)) {
            return false;
        }
        video_ = std::move(video);
        image_ = {};
        gifFrameIndex_ = 0;
        nextGifFrameAt_ = 0;
        contentKind_ = ContentKind::Video;
        Render();
        return true;
    }

    DecodedImage loaded;
    if (!LoadImageTexture(device_.Get(), filePath, loaded, errorMessage)) {
        return false;
    }

    video_.reset();
    image_ = std::move(loaded);
    gifFrameIndex_ = 0;
    nextGifFrameAt_ = image_.IsAnimated()
        ? (GetTickCount64() + image_.frames[0].delayMs)
        : 0;
    contentKind_ = ContentKind::Image;
    Render();
    return true;
}

void D3DRenderer::ClearMedia() {
    video_.reset();
    image_ = {};
    gifFrameIndex_ = 0;
    nextGifFrameAt_ = 0;
    contentKind_ = ContentKind::None;

    if (!context_) return;
    const FLOAT clearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    for (MonitorTarget& target : targets_) {
        if (target.renderTargetView && target.swapChain && target.width > 0 && target.height > 0) {
            ID3D11RenderTargetView* rtv = target.renderTargetView.Get();
            context_->OMSetRenderTargets(1, &rtv, nullptr);
            context_->ClearRenderTargetView(rtv, clearColor);
            context_->OMSetRenderTargets(0, nullptr, nullptr);
            target.swapChain->Present(1, 0);
        }
    }
}

void D3DRenderer::Resize(HWND window, UINT width, UINT height) {
    if (width == 0 || height == 0) return;

    for (MonitorTarget& target : targets_) {
        if (target.window != window || !target.swapChain) continue;
        if (target.width == width && target.height == height) return;

        target.width = width;
        target.height = height;
        target.renderTargetView.Reset();
        if (context_) context_->OMSetRenderTargets(0, nullptr, nullptr);

        HRESULT hr = target.swapChain->ResizeBuffers(0, target.width, target.height, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            target.swapChain.Reset();
            std::wstring ignored;
            if (!CreateSwapChainForTarget(target, ignored)) return;
        }
        std::wstring ignored;
        if (!CreateRenderTargetForTarget(target, ignored)) return;
        RenderTarget(target);
        return;
    }
}

void D3DRenderer::SetFitMode(FitMode mode) {
    fitMode_ = mode;
    Render();
}

void D3DRenderer::SetPaused(bool paused) {
    if (video_) video_->SetPaused(paused);
    if (!paused && contentKind_ == ContentKind::Image && image_.IsAnimated()) {
        const UINT delay = gifFrameIndex_ < image_.frames.size() ? image_.frames[gifFrameIndex_].delayMs : 100;
        nextGifFrameAt_ = GetTickCount64() + delay;
    }
}

void D3DRenderer::SetVolume(float volume) {
    volume_ = std::clamp(volume, 0.0f, 1.0f);
    if (video_) video_->SetVolume(volume_);
}

void D3DRenderer::SetMuted(bool muted) {
    muted_ = muted;
    if (video_) video_->SetMuted(muted_);
}

bool D3DRenderer::Tick() {
    if (contentKind_ == ContentKind::Video && video_) {
        if (!video_->Advance()) return false;
        if (!video_->YView() || !video_->UVView()) return false;
        Render();
        return true;
    }

    if (contentKind_ == ContentKind::Image && image_.IsAnimated()) {
        const ULONGLONG now = GetTickCount64();
        if (now < nextGifFrameAt_) return false;
        gifFrameIndex_ = (gifFrameIndex_ + 1) % image_.frames.size();
        nextGifFrameAt_ = now + image_.frames[gifFrameIndex_].delayMs;
        Render();
        return true;
    }

    return false;
}

void D3DRenderer::UpdateConstantsForTarget(const MonitorTarget& target) {
    if (!fitConstantBuffer_ || target.width == 0 || target.height == 0) return;

    UINT contentWidth = 0;
    UINT contentHeight = 0;
    VideoColorInfo videoColor{};
    if (contentKind_ == ContentKind::Video && video_) {
        contentWidth = video_->Width();
        contentHeight = video_->Height();
        videoColor = video_->ColorInfo();
    } else if (contentKind_ == ContentKind::Image) {
        contentWidth = image_.width;
        contentHeight = image_.height;
    }
    if (contentWidth == 0 || contentHeight == 0) return;

    const float imageAspect = static_cast<float>(contentWidth) / static_cast<float>(contentHeight);
    const float viewportAspect = static_cast<float>(target.width) / static_cast<float>(target.height);

    FitConstants constants{};
    constants.videoMode = contentKind_ == ContentKind::Video ? 1.0f : 0.0f;
    constants.yuvMatrix = static_cast<float>(videoColor.matrix);
    constants.fullRange = videoColor.fullRange ? 1.0f : 0.0f;
    constants.transferMode = static_cast<float>(videoColor.transfer);
    constants.outputHdr = target.isHdr ? 1.0f : 0.0f;
    constants.sdrWhiteScale = target.isHdr ? target.sdrWhiteScale : 1.0f;

    if (fitMode_ == FitMode::Fill) {
        if (imageAspect > viewportAspect) {
            constants.coverageX = imageAspect / viewportAspect;
        } else {
            constants.coverageY = viewportAspect / imageAspect;
        }
    } else {
        if (imageAspect > viewportAspect) {
            constants.coverageY = viewportAspect / imageAspect;
        } else {
            constants.coverageX = imageAspect / viewportAspect;
        }
    }
    context_->UpdateSubresource(fitConstantBuffer_.Get(), 0, nullptr, &constants, 0, 0);
}

void D3DRenderer::RenderTarget(MonitorTarget& target) {
    if (!context_ || !target.swapChain || !target.renderTargetView ||
        target.width == 0 || target.height == 0) {
        return;
    }

    ID3D11ShaderResourceView* textureViews[2] = { nullptr, nullptr };
    if (contentKind_ == ContentKind::Video && video_) {
        textureViews[0] = video_->YView();
        textureViews[1] = video_->UVView();
        if (!textureViews[0] || !textureViews[1]) return;
    } else if (contentKind_ == ContentKind::Image) {
        textureViews[0] = image_.FrameView(gifFrameIndex_);
        if (!textureViews[0]) return;
    } else {
        return;
    }

    UpdateConstantsForTarget(target);

    const FLOAT clearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    context_->OMSetRenderTargets(1, target.renderTargetView.GetAddressOf(), nullptr);
    context_->ClearRenderTargetView(target.renderTargetView.Get(), clearColor);

    D3D11_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(target.width);
    viewport.Height = static_cast<float>(target.height);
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

    ID3D11ShaderResourceView* nullViews[2] = { nullptr, nullptr };
    context_->PSSetShaderResources(0, 2, nullViews);
    context_->OMSetRenderTargets(0, nullptr, nullptr);

    const UINT syncInterval = IsAnimated() ? 0 : 1;
    target.swapChain->Present(syncInterval, 0);
}

void D3DRenderer::Render() {
    for (MonitorTarget& target : targets_) {
        RenderTarget(target);
    }
}
