#include "VideoPlayer.h"

#include <mferror.h>

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace {constexpr DWORD kVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
constexpr LONGLONG kResyncThreshold100ns = 2500000; // 250 ms
constexpr LONGLONG kMaxWait100ns = 10000000;        // 1 s

std::wstring HResultMessage(const wchar_t* operation, HRESULT hr) {
    wchar_t code[32]{};
    swprintf_s(code, L"0x%08X", static_cast<unsigned int>(hr));
    return std::wstring(operation) + L" failed (HRESULT " + code + L").";
}

ULONGLONG QueryPerformanceNow() {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return static_cast<ULONGLONG>(counter.QuadPart);
}

LONGLONG QueryPerformanceFrequencyValue() {
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    return frequency.QuadPart > 0 ? frequency.QuadPart : 1;
}

LONGLONG QpcToHundredNs(ULONGLONG elapsedQpc, LONGLONG frequency) {
    return static_cast<LONGLONG>(
        (static_cast<double>(elapsedQpc) * 10000000.0) / static_cast<double>(frequency));
}
} // namespace

VideoPlayer::~VideoPlayer() {
    Close();
}

void VideoPlayer::Close() {
    stop_.store(true);
    condition_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        sharedFrame_ = {};
        frameCounter_ = 0;
        ready_ = false;
        initSucceeded_ = false;
        initError_.clear();
    }

    currentFrame_ = {};
    consumedFrameCounter_ = 0;
    pendingSample_.Reset();
    reader_.Reset();
    path_.clear();
    deviceManager_.Reset();
    resetToken_ = 0;
    ReleaseFrameSlots();
    device_.Reset();
    context_.Reset();
    width_.store(0);
    height_.store(0);
    pendingTimestamp_ = 0;
    playbackTime_ = 0;
    lastTickQpc_ = 0;
    qpcFrequency_ = 1;
    paused_.store(false);
    stop_.store(false);
}

bool VideoPlayer::Open(ID3D11Device* device, ID3D11DeviceContext* context,
    const std::wstring& path, std::wstring& errorMessage) {
    Close();
    if (!device || !context) {
        errorMessage = L"The Direct3D device is not available for video playback.";
        return false;
    }

    device_ = device;
    context_ = context;
    path_ = path;
    qpcFrequency_ = QueryPerformanceFrequencyValue();
    stop_.store(false);
    paused_.store(false);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        ready_ = false;
        initSucceeded_ = false;
        initError_.clear();
        sharedFrame_ = {};
        frameCounter_ = 0;
    }
    consumedFrameCounter_ = 0;

    worker_ = std::thread(&VideoPlayer::WorkerMain, this, path);

    bool succeeded = false;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        condition_.wait(lock, [this] { return ready_; });
        succeeded = initSucceeded_;
        if (!succeeded) {
            errorMessage = initError_.empty()
                ? std::wstring(L"Windows could not open this video with GPU decoding.")
                : initError_;
        }
    }

    if (!succeeded) {
        Close();
        return false;
    }

    // Latch the already-decoded first frame so the renderer has both NV12
    // plane views immediately after LoadMedia returns.
    Advance();
    return true;
}

void VideoPlayer::WorkerMain(std::wstring path) {
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    std::wstring error;
    bool ok = WorkerInitialize(path, error);

    Frame firstFrame;
    if (ok) {
        if (!FillPending() || !pendingSample_) {
            ok = false;
            error = L"This video does not contain decodable GPU frames.";
        } else if (!CreateFrameFromSample(pendingSample_.Get(), firstFrame, &error)) {
            ok = false;
            if (error.empty()) {
                error = L"Windows did not provide a Direct3D NV12 frame for this video.";
            }
        }
    }

    if (ok) {
        playbackTime_ = pendingTimestamp_;
        lastTickQpc_ = QueryPerformanceNow();
        pendingSample_.Reset();
        PublishFrame(std::move(firstFrame));

        // Prime the read-ahead slot with the next frame.
        FillPending();
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        initSucceeded_ = ok;
        initError_ = ok ? std::wstring() : error;
        ready_ = true;
    }
    condition_.notify_all();

    if (!ok) {
        ReleaseReader();
        if (SUCCEEDED(comResult)) CoUninitialize();
        return;
    }

    while (!stop_.load()) {
        if (paused_.load()) {
            std::unique_lock<std::mutex> lock(mutex_);
            const ULONGLONG pauseStart = QueryPerformanceNow();
            condition_.wait(lock, [this] { return stop_.load() || !paused_.load(); });
            const ULONGLONG pauseEnd = QueryPerformanceNow();
            lock.unlock();
            if (stop_.load()) break;

            // Keep media time frozen while paused by shifting the clock anchor.
            lastTickQpc_ += pauseEnd - pauseStart;
            continue;
        }

        bool reopened = false;
        if (!pendingSample_) {
            if (!reader_) {
                // Reopen the file for seamless looping: seeking the source
                // reader after EOS can stay stuck in EOS on some hardware
                // decoders, so rebuild it while the last frame stays visible.
                std::wstring reopenError;
                if (!WorkerInitialize(path_, reopenError)) {
                    std::unique_lock<std::mutex> lock(mutex_);
                    condition_.wait_for(lock, std::chrono::milliseconds(100),
                        [this] { return stop_.load() || paused_.load(); });
                    continue;
                }
                playbackTime_ = 0;
                lastTickQpc_ = QueryPerformanceNow();
                reopened = true;
            }
            if (!FillPending()) {
                if (stop_.load()) break;
                if (!reader_) continue;
                std::unique_lock<std::mutex> lock(mutex_);
                condition_.wait_for(lock, std::chrono::milliseconds(10),
                    [this] { return stop_.load() || paused_.load(); });
                continue;
            }
            if (reopened) {
                playbackTime_ = pendingTimestamp_;
                lastTickQpc_ = QueryPerformanceNow();
            }
        }

        // Sleep until the pending timestamp is due, waking immediately for
        // pause/stop instead of spinning on the CPU.
        bool readyToPublish = true;
        for (;;) {
            if (stop_.load() || paused_.load()) {
                readyToPublish = false;
                break;
            }
            const ULONGLONG now = QueryPerformanceNow();
            const LONGLONG mediaTime =
                playbackTime_ + QpcToHundredNs(now - lastTickQpc_, qpcFrequency_);
            if (pendingTimestamp_ <= mediaTime) break;

            const LONGLONG remaining = std::min<LONGLONG>(
                pendingTimestamp_ - mediaTime, kMaxWait100ns);
            const auto waitDuration = std::chrono::nanoseconds(remaining * 100);
            std::unique_lock<std::mutex> lock(mutex_);
            condition_.wait_for(lock, waitDuration, [this] {
                return stop_.load() || paused_.load();
            });
        }
        if (!readyToPublish) continue;

        Frame frame;
        if (!CreateFrameFromSample(pendingSample_.Get(), frame)) {
            // Drop a malformed sample rather than stalling or falling back to CPU.
            pendingSample_.Reset();
            continue;
        }

        // If decoding fell behind real time, re-anchor the clock to the newest
        // frame instead of trying to decode an unbounded catch-up burst.
        const ULONGLONG publishNow = QueryPerformanceNow();
        const LONGLONG currentMedia =
            playbackTime_ + QpcToHundredNs(publishNow - lastTickQpc_, qpcFrequency_);
        if (currentMedia - pendingTimestamp_ > kResyncThreshold100ns) {
            playbackTime_ = pendingTimestamp_;
            lastTickQpc_ = publishNow;
        }

        PublishFrame(std::move(frame));
        pendingSample_.Reset();

        // Decode one frame ahead while the previous frame is being rendered.
        FillPending();
    }

    ReleaseReader();
    if (SUCCEEDED(comResult)) CoUninitialize();
}

bool VideoPlayer::WorkerInitialize(const std::wstring& path, std::wstring& errorMessage) {
    std::wstring lastError;
    if (TryOpenVariant(path, false, lastError)) return true;
    if (!lastError.empty()) errorMessage = lastError;
    if (TryOpenVariant(path, true, lastError)) return true;
    if (!lastError.empty()) errorMessage = lastError;
    if (errorMessage.empty()) {
        errorMessage = L"GPU video decoding is not available for this video.";
    }
    ReleaseReader();
    return false;
}

bool VideoPlayer::TryOpenVariant(const std::wstring& path, bool advancedProcessing,
    std::wstring& errorMessage) {
    ReleaseReader();

    ComPtr<IMFAttributes> attributes;
    HRESULT hr = MFCreateAttributes(&attributes, 4);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating Media Foundation attributes", hr);
        return false;
    }

    hr = MFCreateDXGIDeviceManager(&resetToken_, &deviceManager_);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Creating the DXGI device manager", hr);
        return false;
    }
    hr = deviceManager_->ResetDevice(device_.Get(), resetToken_);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Attaching Media Foundation to Direct3D", hr);
        ReleaseReader();
        return false;
    }
    hr = attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, deviceManager_.Get());
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Configuring the D3D11 video decoder", hr);
        ReleaseReader();
        return false;
    }

    if (advancedProcessing) {
        attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }

    hr = MFCreateSourceReaderFromURL(path.c_str(), attributes.Get(), &reader_);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Opening the video file", hr);
        ReleaseReader();
        return false;
    }

    hr = reader_->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Preparing the video stream", hr);
        ReleaseReader();
        return false;
    }
    hr = reader_->SetStreamSelection(kVideoStream, TRUE);
    if (FAILED(hr)) {
        errorMessage = L"This file does not contain a readable video stream.";
        ReleaseReader();
        return false;
    }

    ComPtr<IMFMediaType> nativeType;
    hr = reader_->GetNativeMediaType(kVideoStream, 0, &nativeType);
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Reading the video format", hr);
        ReleaseReader();
        return false;
    }

    UINT32 frameWidth = 0;
    UINT32 frameHeight = 0;
    if (FAILED(MFGetAttributeSize(nativeType.Get(), MF_MT_FRAME_SIZE, &frameWidth, &frameHeight)) ||
        frameWidth == 0 || frameHeight == 0) {
        errorMessage = L"The video has invalid dimensions.";
        ReleaseReader();
        return false;
    }

    UINT32 parNumerator = 1;
    UINT32 parDenominator = 1;
    MFGetAttributeRatio(nativeType.Get(), MF_MT_PIXEL_ASPECT_RATIO, &parNumerator, &parDenominator);
    if (parNumerator == 0 || parDenominator == 0) {
        parNumerator = 1;
        parDenominator = 1;
    }

    auto selectNv12 = [&](bool includeGeometry) -> HRESULT {
        ComPtr<IMFMediaType> outputType;
        HRESULT typeHr = MFCreateMediaType(&outputType);
        if (FAILED(typeHr)) return typeHr;
        typeHr = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (FAILED(typeHr)) return typeHr;
        typeHr = outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        if (FAILED(typeHr)) return typeHr;
        if (includeGeometry) {
            MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, frameWidth, frameHeight);
            MFSetAttributeRatio(outputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, parNumerator, parDenominator);
        }
        return reader_->SetCurrentMediaType(kVideoStream, nullptr, outputType.Get());
    };

    // Prefer requesting NV12 at the native geometry, then let the decoder pick
    // its own aligned geometry if it rejects the explicit size.
    hr = selectNv12(true);
    if (FAILED(hr)) {
        hr = selectNv12(false);
    }
    if (FAILED(hr)) {
        errorMessage = HResultMessage(L"Selecting GPU NV12 video output", hr);
        ReleaseReader();
        return false;
    }

    UINT32 displayWidth = frameWidth;
    UINT32 displayHeight = frameHeight;
    UINT32 actualParNumerator = parNumerator;
    UINT32 actualParDenominator = parDenominator;
    ComPtr<IMFMediaType> currentType;
    if (SUCCEEDED(reader_->GetCurrentMediaType(kVideoStream, &currentType))) {
        UINT32 actualWidth = 0;
        UINT32 actualHeight = 0;
        if (SUCCEEDED(MFGetAttributeSize(currentType.Get(), MF_MT_FRAME_SIZE, &actualWidth, &actualHeight)) &&
            actualWidth != 0 && actualHeight != 0) {
            displayWidth = actualWidth;
            displayHeight = actualHeight;
        }
        UINT32 parN = 0;
        UINT32 parD = 0;
        if (SUCCEEDED(MFGetAttributeRatio(currentType.Get(), MF_MT_PIXEL_ASPECT_RATIO, &parN, &parD)) &&
            parN != 0 && parD != 0) {
            actualParNumerator = parN;
            actualParDenominator = parD;
        }
    }

    const UINT32 aspectAdjustedWidth = static_cast<UINT32>(std::max<UINT64>(
        1, (static_cast<UINT64>(displayWidth) * actualParNumerator + actualParDenominator / 2) /
               actualParDenominator));
    width_.store(aspectAdjustedWidth);
    height_.store(displayHeight);
    return true;
}

bool VideoPlayer::FillPending() {
    if (!reader_) return false;
    if (pendingSample_) return true;

    for (int attempt = 0; attempt < 32; ++attempt) {
        if (stop_.load()) return false;

        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        const HRESULT hr = reader_->ReadSample(
            kVideoStream, 0, &streamIndex, &flags, &timestamp, &sample);
        if (FAILED(hr)) return false;

        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
            // Signal the worker loop to reopen the clip from the start.
            ReleaseReader();
            playbackTime_ = 0;
            lastTickQpc_ = QueryPerformanceNow();
            return false;
        }

        if (sample) {
            pendingSample_ = sample;
            pendingTimestamp_ = timestamp;
            return true;
        }
        // Stream tick or no-sample notification: read again.
    }
    return false;
}

bool VideoPlayer::EnsureFrameSlots(ID3D11Texture2D* source, std::wstring* error) {
    auto fail = [&](const std::wstring& message) {
        if (error) *error = message;
        return false;
    };
    if (!device_ || !source) return fail(L"The Direct3D device is not available.");

    D3D11_TEXTURE2D_DESC sourceDescription{};
    source->GetDesc(&sourceDescription);

    if (frameSlots_[0].texture &&
        frameSlots_[0].width == sourceDescription.Width &&
        frameSlots_[0].height == sourceDescription.Height) {
        return true;
    }

    ReleaseFrameSlots();

    D3D11_TEXTURE2D_DESC description{};
    description.Width = sourceDescription.Width;
    description.Height = sourceDescription.Height;
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_NV12;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    for (FrameSlot& slot : frameSlots_) {
        HRESULT hr = device_->CreateTexture2D(&description, nullptr, &slot.texture);
        if (FAILED(hr) || !slot.texture) {
            ReleaseFrameSlots();
            return fail(HResultMessage(L"Creating the GPU video frame texture", hr));
        }
        slot.width = description.Width;
        slot.height = description.Height;
        if (!CreatePlaneViews(slot.texture.Get(), slot, error)) {
            ReleaseFrameSlots();
            return false;
        }
    }

    nextSlot_ = 0;
    lastPublishedSlot_ = -1;
    heldSlot_.store(-1);
    return true;
}

bool VideoPlayer::CreateFrameFromSample(IMFSample* sample, Frame& frame,
    std::wstring* error) {
    auto fail = [&](const std::wstring& message) {
        if (error) *error = message;
        return false;
    };

    if (!sample || !device_ || !context_) return fail(L"The decoded video frame is empty.");

    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = sample->GetBufferByIndex(0, &buffer);
    if (FAILED(hr) || !buffer) {
        return fail(HResultMessage(L"Reading the decoded video frame buffer", hr));
    }

    ComPtr<IMFDXGIBuffer> dxgiBuffer;
    hr = buffer.As(&dxgiBuffer);
    if (FAILED(hr) || !dxgiBuffer) {
        return fail(L"The decoded video frame is not a Direct3D texture buffer.");
    }

    ComPtr<ID3D11Texture2D> texture;
    hr = dxgiBuffer->GetResource(IID_PPV_ARGS(&texture));
    if (FAILED(hr) || !texture) {
        return fail(HResultMessage(L"Opening the decoded Direct3D texture", hr));
    }

    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    if (description.Format != DXGI_FORMAT_NV12 || description.Width == 0 || description.Height == 0) {
        wchar_t detail[160]{};
        swprintf_s(detail, L" (format %u, %ux%u)", static_cast<unsigned int>(description.Format),
            description.Width, description.Height);
        return fail(std::wstring(L"The decoded frame is not an NV12 Direct3D texture.") + detail);
    }

    UINT subresourceIndex = 0;
    dxgiBuffer->GetSubresourceIndex(&subresourceIndex);
    if (subresourceIndex >= description.ArraySize) {
        wchar_t detail[128]{};
        swprintf_s(detail, L" (slice %u, array size %u)", subresourceIndex, description.ArraySize);
        return fail(std::wstring(L"The decoded video texture slice is out of range.") + detail);
    }

    if (!EnsureFrameSlots(texture.Get(), error)) return false;

    // The Media Foundation decoder's own textures are decoder-bound (not
    // shader-readable), so copy the NV12 slice GPU-to-GPU into our ring of
    // shader-readable NV12 textures. No pixel data ever visits the CPU.
    const int held = heldSlot_.load();
    int chosen = -1;
    for (size_t i = 0; i < kFrameSlotCount; ++i) {
        const int candidate = static_cast<int>((nextSlot_ + i) % kFrameSlotCount);
        if (candidate != held && candidate != lastPublishedSlot_) {
            chosen = candidate;
            break;
        }
    }
    if (chosen < 0) chosen = static_cast<int>(nextSlot_);
    nextSlot_ = (static_cast<size_t>(chosen) + 1) % kFrameSlotCount;

    FrameSlot& slot = frameSlots_[chosen];
    context_->CopySubresourceRegion(
        slot.texture.Get(), 0, 0, 0, 0, texture.Get(), subresourceIndex, nullptr);

    Frame created;
    created.yView = slot.yView;
    created.uvView = slot.uvView;
    created.width = slot.width;
    created.height = slot.height;
    created.slot = chosen;
    frame = std::move(created);
    return true;
}

bool VideoPlayer::CreatePlaneViews(ID3D11Texture2D* texture, FrameSlot& slot,
    std::wstring* error) {
    auto fail = [&](const std::wstring& message) {
        if (error) *error = message;
        return false;
    };
    if (!device_ || !texture) return fail(L"The Direct3D device is not available.");

    D3D11_SHADER_RESOURCE_VIEW_DESC viewDescription{};
    viewDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    viewDescription.Texture2D.MostDetailedMip = 0;
    viewDescription.Texture2D.MipLevels = 1;

    // For NV12 textures the SRV format selects the plane: R8 is the Y plane
    // and R8G8 is the interleaved UV plane.
    viewDescription.Format = DXGI_FORMAT_R8_UNORM;
    HRESULT hr = device_->CreateShaderResourceView(texture, &viewDescription, &slot.yView);
    if (FAILED(hr)) {
        return fail(HResultMessage(L"Creating the NV12 luma view", hr));
    }

    viewDescription.Format = DXGI_FORMAT_R8G8_UNORM;
    hr = device_->CreateShaderResourceView(texture, &viewDescription, &slot.uvView);
    if (FAILED(hr)) {
        return fail(HResultMessage(L"Creating the NV12 chroma view", hr));
    }
    return true;
}

void VideoPlayer::PublishFrame(Frame frame) {
    const int slot = frame.slot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sharedFrame_ = std::move(frame);
        ++frameCounter_;
    }
    lastPublishedSlot_ = slot;
    condition_.notify_all();
}

void VideoPlayer::ReleaseFrameSlots() {
    for (FrameSlot& slot : frameSlots_) {
        slot.uvView.Reset();
        slot.yView.Reset();
        slot.texture.Reset();
        slot.width = 0;
        slot.height = 0;
    }
    nextSlot_ = 0;
    lastPublishedSlot_ = -1;
    heldSlot_.store(-1);
}

void VideoPlayer::ReleaseReader() {
    pendingSample_.Reset();
    reader_.Reset();
    deviceManager_.Reset();
    resetToken_ = 0;
}

bool VideoPlayer::Advance() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (frameCounter_ == consumedFrameCounter_) return false;
    if (!sharedFrame_.yView || !sharedFrame_.uvView) return false;

    currentFrame_.yView = sharedFrame_.yView;
    currentFrame_.uvView = sharedFrame_.uvView;
    currentFrame_.width = sharedFrame_.width;
    currentFrame_.height = sharedFrame_.height;
    currentFrame_.slot = sharedFrame_.slot;
    heldSlot_.store(currentFrame_.slot);
    consumedFrameCounter_ = frameCounter_;
    return true;
}

void VideoPlayer::SetPaused(bool paused) {
    if (paused_.exchange(paused) == paused) return;
    condition_.notify_all();
}
