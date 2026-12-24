#include "WallpaperHost.h"

#include "D3DRenderer.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace {
constexpr wchar_t kWallpaperWindowClass[] = L"LumenWallWallpaperHost";
constexpr UINT_PTR kAnimationTimerId = 1;
constexpr UINT kAnimationTimerIntervalMs = 8;

struct MonitorEnumContext {
    HWND workerW = nullptr;
    std::vector<RECT> rects;
    std::vector<HMONITOR> handles;
};

BOOL CALLBACK EnumMonitorsCallback(HMONITOR monitor, HDC, LPRECT rect, LPARAM lParam) {
    auto* ctx = reinterpret_cast<MonitorEnumContext*>(lParam);
    if (!ctx || !rect) return TRUE;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        ctx->handles.push_back(monitor);
        ctx->rects.push_back(info.rcMonitor);
    } else {
        ctx->handles.push_back(monitor);
        ctx->rects.push_back(*rect);
    }
    return TRUE;
}
} // namespace

std::vector<WallpaperHost::MonitorWindow> WallpaperHost::EnumerateMonitorWindows() const {
    std::vector<MonitorWindow> result;
    MonitorEnumContext ctx;
    ctx.workerW = workerW_;
    EnumDisplayMonitors(nullptr, nullptr, EnumMonitorsCallback, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.rects.empty()) {
        MonitorWindow fallback;
        RECT workerRect{};
        if (workerW_) GetClientRect(workerW_, &workerRect);
        int width = workerRect.right - workerRect.left;
        int height = workerRect.bottom - workerRect.top;
        if (width <= 0) width = GetSystemMetrics(SM_CXSCREEN);
        if (height <= 0) height = GetSystemMetrics(SM_CYSCREEN);
        fallback.width = static_cast<UINT>(std::max(1, width));
        fallback.height = static_cast<UINT>(std::max(1, height));
        result.push_back(fallback);
        return result;
    }

    for (size_t i = 0; i < ctx.rects.size(); ++i) {
        const RECT& rc = ctx.rects[i];
        POINT topLeft{ rc.left, rc.top };
        if (workerW_) {
            ScreenToClient(workerW_, &topLeft);
        }
        MonitorWindow entry;
        entry.monitor = ctx.handles[i];
        entry.x = topLeft.x;
        entry.y = topLeft.y;
        entry.width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
        entry.height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        result.push_back(entry);
    }
    return result;
}

bool WallpaperHost::Create(HINSTANCE instance, HWND workerW, std::wstring& errorMessage) {
    instance_ = instance;
    workerW_ = workerW;
    paused_ = false;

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

    monitors_ = EnumerateMonitorWindows();
    std::vector<MonitorSurface> surfaces;
    surfaces.reserve(monitors_.size());

    for (MonitorWindow& mon : monitors_) {
        mon.window = CreateWindowExW(
            WS_EX_NOACTIVATE,
            kWallpaperWindowClass,
            L"LumenWall wallpaper surface",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            mon.x,
            mon.y,
            static_cast<int>(mon.width),
            static_cast<int>(mon.height),
            workerW_,
            nullptr,
            instance_,
            this);
        if (!mon.window) {
            errorMessage = L"Could not create the wallpaper surface window. Windows error: " +
                std::to_wstring(GetLastError());
            Destroy();
            return false;
        }
        SetWindowPos(mon.window, HWND_BOTTOM, mon.x, mon.y,
            static_cast<int>(mon.width), static_cast<int>(mon.height),
            SWP_NOACTIVATE | SWP_SHOWWINDOW);

        MonitorSurface surface;
        surface.monitor = mon.monitor;
        surface.window = mon.window;
        surface.width = mon.width;
        surface.height = mon.height;
        surfaces.push_back(surface);
    }

    timerWindow_ = monitors_.empty() ? nullptr : monitors_[0].window;

    auto renderer = std::make_unique<D3DRenderer>();
    if (!renderer->Initialize(surfaces, errorMessage)) {
        Destroy();
        return false;
    }
    renderer_ = renderer.release();
    return true;
}

void WallpaperHost::Destroy() {
    if (timerWindow_ && IsWindow(timerWindow_)) {
        KillTimer(timerWindow_, kAnimationTimerId);
    }
    timerWindow_ = nullptr;

    for (MonitorWindow& mon : monitors_) {
        if (mon.window && IsWindow(mon.window)) {
            DestroyWindow(mon.window);
        }
        mon.window = nullptr;
    }
    monitors_.clear();

    delete renderer_;
    renderer_ = nullptr;
    workerW_ = nullptr;
    paused_ = false;
}

void WallpaperHost::UpdateAnimationTimer() {
    if (!timerWindow_ || !IsWindow(timerWindow_)) return;
    if (renderer_ && renderer_->IsAnimated()) {
        SetTimer(timerWindow_, kAnimationTimerId, kAnimationTimerIntervalMs, nullptr);
    } else {
        KillTimer(timerWindow_, kAnimationTimerId);
    }
}

bool WallpaperHost::LoadWallpaper(const std::wstring& path, std::wstring& errorMessage) {
    if (!renderer_) {
        errorMessage = L"The wallpaper renderer is not initialized.";
        return false;
    }

    if (!renderer_->LoadMedia(path, errorMessage)) {
        return false;
    }

    paused_ = false;
    renderer_->SetPaused(false);
    UpdateAnimationTimer();
    return true;
}

void WallpaperHost::ClearWallpaper() {
    if (timerWindow_ && IsWindow(timerWindow_)) {
        KillTimer(timerWindow_, kAnimationTimerId);
    }
    paused_ = false;
    if (renderer_) {
        renderer_->SetPaused(false);
        renderer_->ClearMedia();
    }
}

void WallpaperHost::SetFitMode(FitMode mode) {
    if (renderer_) renderer_->SetFitMode(mode);
}

void WallpaperHost::SetPaused(bool paused) {
    paused_ = paused;
    if (renderer_) renderer_->SetPaused(paused);
}

void WallpaperHost::SetVolume(float volume) {
    if (renderer_) renderer_->SetVolume(volume);
}

void WallpaperHost::SetMuted(bool muted) {
    if (renderer_) renderer_->SetMuted(muted);
}

bool WallpaperHost::IsAttached() const noexcept {
    if (workerW_ == nullptr || !IsWindow(workerW_) || monitors_.empty()) return false;
    for (const MonitorWindow& mon : monitors_) {
        if (!mon.window || !IsWindow(mon.window)) return false;
    }
    return true;
}

bool WallpaperHost::IsVideo() const noexcept {
    return renderer_ && renderer_->IsVideo();
}

bool WallpaperHost::IsAnimated() const noexcept {
    return renderer_ && renderer_->IsAnimated();
}

bool WallpaperHost::HasAudio() const noexcept {
    return renderer_ && renderer_->HasAudio();
}

size_t WallpaperHost::MonitorCount() const noexcept {
    return renderer_ ? renderer_->MonitorCount() : monitors_.size();
}

size_t WallpaperHost::HdrMonitorCount() const noexcept {
    return renderer_ ? renderer_->HdrMonitorCount() : 0;
}

void WallpaperHost::SyncBounds() {
    if (!workerW_ || !IsWindow(workerW_)) return;

    std::vector<MonitorWindow> desired = EnumerateMonitorWindows();
    std::vector<MonitorWindow> updated;
    updated.reserve(desired.size());

    for (MonitorWindow& next : desired) {
        HWND reusedWindow = nullptr;
        for (auto it = monitors_.begin(); it != monitors_.end(); ++it) {
            if (it->monitor == next.monitor && it->window && IsWindow(it->window)) {
                reusedWindow = it->window;
                monitors_.erase(it);
                break;
            }
        }
        if (!reusedWindow && !monitors_.empty()) {
            for (auto it = monitors_.begin(); it != monitors_.end(); ++it) {
                if (it->window && IsWindow(it->window)) {
                    reusedWindow = it->window;
                    monitors_.erase(it);
                    break;
                }
            }
        }

        if (reusedWindow) {
            next.window = reusedWindow;
            SetWindowPos(next.window, HWND_BOTTOM, next.x, next.y,
                static_cast<int>(next.width), static_cast<int>(next.height),
                SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            next.window = CreateWindowExW(
                WS_EX_NOACTIVATE,
                kWallpaperWindowClass,
                L"LumenWall wallpaper surface",
                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                next.x,
                next.y,
                static_cast<int>(next.width),
                static_cast<int>(next.height),
                workerW_,
                nullptr,
                instance_,
                this);
            if (next.window) {
                SetWindowPos(next.window, HWND_BOTTOM, next.x, next.y,
                    static_cast<int>(next.width), static_cast<int>(next.height),
                    SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }

        if (next.window) {
            updated.push_back(next);
        }
    }

    for (MonitorWindow& leftover : monitors_) {
        if (leftover.window && IsWindow(leftover.window)) {
            if (leftover.window == timerWindow_) {
                KillTimer(timerWindow_, kAnimationTimerId);
                timerWindow_ = nullptr;
            }
            DestroyWindow(leftover.window);
        }
    }

    monitors_ = std::move(updated);
    HWND newTimerWindow = monitors_.empty() ? nullptr : monitors_[0].window;
    if (timerWindow_ != newTimerWindow) {
        if (timerWindow_ && IsWindow(timerWindow_)) {
            KillTimer(timerWindow_, kAnimationTimerId);
        }
        timerWindow_ = newTimerWindow;
        UpdateAnimationTimer();
    }

    if (renderer_) {
        std::vector<MonitorSurface> surfaces;
        surfaces.reserve(monitors_.size());
        for (const MonitorWindow& mon : monitors_) {
            surfaces.push_back(MonitorSurface{ mon.monitor, mon.window, mon.width, mon.height });
        }
        renderer_->SyncSurfaces(surfaces);
    }
}

LRESULT CALLBACK WallpaperHost::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    WallpaperHost* self = reinterpret_cast<WallpaperHost*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<WallpaperHost*>(create->lpCreateParams);
        if (self) {
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
    }

    if (self) {
        return self->HandleMessage(window, message, wParam, lParam);
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT WallpaperHost::HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_SIZE:
        if (renderer_) {
            renderer_->Resize(window, LOWORD(lParam), HIWORD(lParam));
        }
        return 0;

    case WM_TIMER:
        if (wParam == kAnimationTimerId && window == timerWindow_ && renderer_ && !paused_) {
            renderer_->Tick();
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);
        if (renderer_) renderer_->Render();
        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_DISPLAYCHANGE:
        if (window == timerWindow_) {
            SyncBounds();
        }
        return 0;

    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}
