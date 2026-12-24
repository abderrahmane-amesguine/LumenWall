#pragma once

#include "D3DRenderer.h"

#include <Windows.h>

#include <string>

class WallpaperHost {
public:
    bool Create(HINSTANCE instance, HWND workerW, std::wstring& errorMessage);
    void Destroy();
    bool LoadWallpaper(const std::wstring& path, std::wstring& errorMessage);
    void SetFitMode(FitMode mode);
    void SetPaused(bool paused);
    void SyncBounds();
    [[nodiscard]] bool IsAttached() const noexcept;
    [[nodiscard]] bool IsPaused() const noexcept { return paused_; }
    [[nodiscard]] bool IsVideo() const noexcept;
    [[nodiscard]] HWND Window() const noexcept { return window_; }

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    HINSTANCE instance_ = nullptr;
    HWND workerW_ = nullptr;
    HWND window_ = nullptr;
    D3DRenderer* renderer_ = nullptr;
    bool paused_ = false;
};
