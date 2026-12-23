#include "WallpaperHost.h"

#include "D3DRenderer.h"

#include <memory>
#include <utility>

namespace {
constexpr wchar_t kWallpaperWindowClass[] = L"LumenWallWallpaperHost";
}

bool WallpaperHost::Create(HINSTANCE instance, HWND workerW, std::wstring& errorMessage) {
    instance_ = instance;
    workerW_ = workerW;

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WallpaperHost::WindowProc;
    windowClass.hInstance = instance_;
    windowClass.lpszClassName = kWallpaperWindowClass;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);

    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        errorMessage = L"Could not register the wallpaper window class.";
        return false;
    }

    RECT workerRect{};
    GetClientRect(workerW_, &workerRect);
    int width = workerRect.right - workerRect.left;
    int height = workerRect.bottom - workerRect.top;
    if (width <= 0) width = GetSystemMetrics(SM_CXSCREEN);
    if (height <= 0) height = GetSystemMetrics(SM_CYSCREEN);

    window_ = CreateWindowExW(
        WS_EX_NOACTIVATE,
        kWallpaperWindowClass,
        L"LumenWall wallpaper surface",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0,
        0,
        width,
        height,
        workerW_,
        nullptr,
        instance_,
        this);

    if (!window_) {
        errorMessage = L"Could not create the wallpaper surface window. Windows error: " + std::to_wstring(GetLastError());
        return false;
    }

    SetWindowPos(window_, HWND_BOTTOM, 0, 0, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);

    auto renderer = std::make_unique<D3DRenderer>();
    if (!renderer->Initialize(window_, errorMessage)) {
        DestroyWindow(window_);
        window_ = nullptr;
        return false;
    }
    renderer_ = renderer.release();
    return true;
}

void WallpaperHost::Destroy() {
    if (window_ && IsWindow(window_)) {
        DestroyWindow(window_);
    }
    window_ = nullptr;
    delete renderer_;
    renderer_ = nullptr;
}

bool WallpaperHost::LoadImage(const std::wstring& path, std::wstring& errorMessage) {
    if (!renderer_) {
        errorMessage = L"The wallpaper renderer is not initialized.";
        return false;
    }
    return renderer_->LoadImage(path, errorMessage);
}

LRESULT CALLBACK WallpaperHost::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    WallpaperHost* self = reinterpret_cast<WallpaperHost*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<WallpaperHost*>(create->lpCreateParams);
        if (self) {
            self->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
    }

    if (self) return self->HandleMessage(message, wParam, lParam);
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT WallpaperHost::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_SIZE:
        if (renderer_) {
            renderer_->Resize(LOWORD(lParam), HIWORD(lParam));
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window_, &paint);
        if (renderer_) renderer_->Render();
        EndPaint(window_, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_DISPLAYCHANGE: {
        RECT rect{};
        GetClientRect(workerW_, &rect);
        const int width = rect.right - rect.left;
        const int height = rect.bottom - rect.top;
        if (width > 0 && height > 0) {
            SetWindowPos(window_, HWND_BOTTOM, 0, 0, width, height, SWP_NOACTIVATE);
        }
        return 0;
    }

    default:
        return DefWindowProcW(window_, message, wParam, lParam);
    }
}
