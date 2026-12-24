#pragma once

#include "D3DRenderer.h"

#include <Windows.h>

#include <cstddef>
#include <string>
#include <vector>

class WallpaperHost {
public:
    bool Create(HINSTANCE instance, HWND workerW, std::wstring& errorMessage);
    void Destroy();
    bool LoadWallpaper(const std::wstring& path, std::wstring& errorMessage);
    void ClearWallpaper();
    void SetFitMode(FitMode mode);
    void SetPaused(bool paused);
    void SetVolume(float volume);
    void SetMuted(bool muted);
    void SyncBounds();
    [[nodiscard]] bool IsAttached() const noexcept;
    [[nodiscard]] bool IsPaused() const noexcept { return paused_; }
    [[nodiscard]] bool IsVideo() const noexcept;
    [[nodiscard]] bool IsAnimated() const noexcept;
    [[nodiscard]] bool HasAudio() const noexcept;
    [[nodiscard]] size_t MonitorCount() const noexcept;
    [[nodiscard]] size_t HdrMonitorCount() const noexcept;
    [[nodiscard]] HWND Window() const noexcept {
        return monitors_.empty() ? nullptr : monitors_[0].window;
    }

private:
    struct MonitorWindow {
        HMONITOR monitor = nullptr;
        HWND window = nullptr;
        int x = 0;
        int y = 0;
        UINT width = 0;
        UINT height = 0;
    };

    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    std::vector<MonitorWindow> EnumerateMonitorWindows() const;
    void UpdateAnimationTimer();

    HINSTANCE instance_ = nullptr;
    HWND workerW_ = nullptr;
    HWND timerWindow_ = nullptr;
    std::vector<MonitorWindow> monitors_;
    D3DRenderer* renderer_ = nullptr;
    bool paused_ = false;
};
