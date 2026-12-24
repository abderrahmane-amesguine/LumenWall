#pragma once

#include <Windows.h>
#include <audioclient.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct VideoColorInfo {
    int matrix = 0;          // 0 = BT.709, 1 = BT.601, 2 = BT.2020
    bool fullRange = false;  // true = 0..255, false = 16..235
    int transfer = 0;        // 0 = SDR, 1 = PQ (ST 2084), 2 = HLG
    bool bt2020Primaries = false;
};

class VideoPlayer {
public:
    VideoPlayer() = default;
    ~VideoPlayer();
    VideoPlayer(const VideoPlayer&) = delete;
    VideoPlayer& operator=(const VideoPlayer&) = delete;

    bool Open(ID3D11Device* device, ID3D11DeviceContext* context,
        const std::wstring& path, std::wstring& errorMessage);
    void Close();

    // Non-blocking on the UI thread. Returns true when a newer decoded frame
    // is available and has been latched for rendering.
    bool Advance();
    void SetPaused(bool paused);
    void SetVolume(float volume);
    void SetMuted(bool muted);
    [[nodiscard]] bool Paused() const noexcept { return paused_.load(); }
    [[nodiscard]] bool HasAudio() const noexcept { return hasAudio_.load(); }

    [[nodiscard]] ID3D11ShaderResourceView* YView() const noexcept { return currentFrame_.yView.Get(); }
    [[nodiscard]] ID3D11ShaderResourceView* UVView() const noexcept { return currentFrame_.uvView.Get(); }
    [[nodiscard]] UINT Width() const noexcept { return width_.load(); }
    [[nodiscard]] UINT Height() const noexcept { return height_.load(); }
    [[nodiscard]] VideoColorInfo ColorInfo() const noexcept {
        std::lock_guard<std::mutex> lock(colorMutex_);
        return colorInfo_;
    }
    [[nodiscard]] float Aspect() const noexcept {
        const UINT h = height_.load();
        return h == 0 ? 0.0f : static_cast<float>(width_.load()) / static_cast<float>(h);
    }

private:
    static constexpr size_t kFrameSlotCount = 4;

    struct Frame {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> yView;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> uvView;
        UINT width = 0;
        UINT height = 0;
        int slot = -1;
    };

    struct FrameSlot {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> yView;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> uvView;
        UINT width = 0;
        UINT height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_NV12;
    };

    void WorkerMain(std::wstring path);
    bool WorkerInitialize(const std::wstring& path, std::wstring& errorMessage);
    bool TryOpenVariant(const std::wstring& path, bool advancedProcessing,
        std::wstring& errorMessage);
    void InitializeAudioStream();
    void ShutdownAudio();
    void WriteAudioSample(IMFSample* sample);
    bool FillPending();
    bool EnsureFrameSlots(ID3D11Texture2D* source, std::wstring* error);
    bool CreateFrameFromSample(IMFSample* sample, Frame& frame,
        std::wstring* error = nullptr);
    bool CreatePlaneViews(ID3D11Texture2D* texture, FrameSlot& slot,
        std::wstring* error = nullptr);
    void PublishFrame(Frame frame);
    void ReleaseReader();
    void ReleaseFrameSlots();

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;

    // Worker-thread state.
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> deviceManager_;
    UINT resetToken_ = 0;
    Microsoft::WRL::ComPtr<IMFSourceReader> reader_;
    std::wstring path_;
    Microsoft::WRL::ComPtr<IMFSample> pendingSample_;
    LONGLONG pendingTimestamp_ = 0;
    LONGLONG playbackTime_ = 0;
    ULONGLONG lastTickQpc_ = 0;
    LONGLONG qpcFrequency_ = 1;
    FrameSlot frameSlots_[kFrameSlotCount];
    size_t nextSlot_ = 0;
    int lastPublishedSlot_ = -1;
    std::atomic<int> heldSlot_{ -1 };

    // Audio worker state (WASAPI shared-mode float renderer).
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> audioEnumerator_;
    Microsoft::WRL::ComPtr<IMMDevice> audioDevice_;
    Microsoft::WRL::ComPtr<IAudioClient> audioClient_;
    Microsoft::WRL::ComPtr<IAudioRenderClient> audioRenderClient_;
    UINT32 audioBufferFrames_ = 0;
    UINT32 audioChannels_ = 0;
    UINT32 audioSampleRate_ = 0;
    bool audioStarted_ = false;
    bool audioEnded_ = false;
    std::vector<float> audioScratch_;

    // Shared state between the decode thread and the UI thread.
    mutable std::mutex colorMutex_;
    VideoColorInfo colorInfo_{};
    std::mutex mutex_;
    std::condition_variable condition_;
    std::atomic<bool> stop_{ false };
    std::atomic<bool> paused_{ false };
    std::atomic<bool> hasAudio_{ false };
    std::atomic<float> volume_{ 0.7f };
    std::atomic<bool> muted_{ false };
    std::atomic<UINT> width_{ 0 };
    std::atomic<UINT> height_{ 0 };
    bool ready_ = false;
    bool initSucceeded_ = false;
    std::wstring initError_;
    Frame sharedFrame_;
    uint64_t frameCounter_ = 0;

    // UI-thread state.
    Frame currentFrame_;
    uint64_t consumedFrameCounter_ = 0;
    std::thread worker_;
};
