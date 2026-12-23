#pragma once

#include <Windows.h>

#include <string>

class D3DRenderer;

class WallpaperHost {
public:
    bool Create(HINSTANCE instance, HWND workerW, std::wstring& errorMessage);
    void Destroy();
    bool LoadImage(const std::wstring& path, std::wstring& errorMessage);
    [[nodiscard]] HWND Window() const noexcept { return window_; }

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    HINSTANCE instance_ = nullptr;
    HWND workerW_ = nullptr;
    HWND window_ = nullptr;
    D3DRenderer* renderer_ = nullptr;
};
