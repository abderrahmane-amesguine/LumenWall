#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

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
    [[nodiscard]] bool Paused() const noexcept { return paused_.load(); }

    [[nodiscard]] ID3D11ShaderResourceView* YView() const noexcept { return currentFrame_.yView.Get(); }
    [[nodiscard]] ID3D11ShaderResourceView* UVView() const noexcept { return currentFrame_.uvView.Get(); }
    [[nodiscard]] UINT Width() const noexcept { return width_.load(); }
    [[nodiscard]] UINT Height() const noexcept { return height_.load(); }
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
    };

    void WorkerMain(std::wstring path);
    bool WorkerInitialize(const std::wstring& path, std::wstring& errorMessage);
    bool TryOpenVariant(const std::wstring& path, bool advancedProcessing,
        std::wstring& errorMessage);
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

    // Shared state between the decode thread and the UI thread.
    std::mutex mutex_;
    std::condition_variable condition_;
    std::atomic<bool> stop_{ false };
    std::atomic<bool> paused_{ false };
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
