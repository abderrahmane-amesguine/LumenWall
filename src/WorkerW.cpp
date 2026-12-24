#include "WorkerW.h"

namespace {
constexpr UINT kSpawnWorkerMessage = 0x052C; // Undocumented Explorer message used by live-wallpaper applications.

struct WorkerSearch {
    HWND worker = nullptr;
};

BOOL CALLBACK EnumWindowsProc(HWND topLevel, LPARAM parameter) {
    auto* search = reinterpret_cast<WorkerSearch*>(parameter);
    if (!search) return TRUE;

    // Explorer's desktop icon view is hosted by a top-level window containing
    // SHELLDLL_DefView. The wallpaper WorkerW is normally the next WorkerW
    // window in top-level z-order.
    HWND shellView = FindWindowExW(topLevel, nullptr, L"SHELLDLL_DefView", nullptr);
    if (!shellView) return TRUE;

    HWND candidate = FindWindowExW(nullptr, topLevel, L"WorkerW", nullptr);
    while (candidate) {
        if (IsWindow(candidate) && IsWindowVisible(candidate)) {
            search->worker = candidate;
            return FALSE; // Stop only after finding a usable wallpaper surface.
        }
        candidate = FindWindowExW(nullptr, candidate, L"WorkerW", nullptr);
    }

    // Do not stop enumeration merely because a shell view was found. Some
    // Explorer layouts contain more than one shell-related top-level window.
    return TRUE;
}

HWND SearchForWallpaperWorker() {
    WorkerSearch search{};
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&search));
    return search.worker;
}
}

HWND FindDesktopWorkerW() {
    HWND programManager = FindWindowW(L"Progman", nullptr);
    if (!programManager) return nullptr;

    // Windows 11 keeps the wallpaper WorkerW directly under Progman.
    auto findProgmanWorker = [&]() -> HWND {
        HWND child = FindWindowExW(programManager, nullptr, L"WorkerW", nullptr);
        while (child) {
            if (IsWindow(child) && IsWindowVisible(child)) return child;
            child = FindWindowExW(programManager, child, L"WorkerW", nullptr);
        }
        return nullptr;
    };
    if (HWND childWorker = findProgmanWorker()) {
        return childWorker;
    }

    // Classic Windows 10 layout: Explorer needs a spawn request before the
    // wallpaper WorkerW exists as a top-level sibling of Progman.
    constexpr LPARAM kSpawnRequests[] = { 0, 0xD };

    for (LPARAM request : kSpawnRequests) {
        DWORD_PTR ignored = 0;
        SendMessageTimeoutW(
            programManager,
            kSpawnWorkerMessage,
            0,
            request,
            SMTO_ABORTIFHUNG,
            1500,
            &ignored);

        // Allow Explorer to finish creating the window before enumerating.
        Sleep(100);

        if (HWND worker = findProgmanWorker()) {
            return worker;
        }
        if (HWND worker = SearchForWallpaperWorker()) {
            return worker;
        }

        // Progman can be recreated during an Explorer restart. Refresh the
        // handle before the next attempt rather than reusing a stale HWND.
        programManager = FindWindowW(L"Progman", nullptr);
        if (!programManager) return nullptr;
    }

    if (HWND worker = findProgmanWorker()) return worker;
    if (programManager && IsWindow(programManager)) {
        return FindWindowExW(programManager, nullptr, L"WorkerW", nullptr);
    }
    return nullptr;
}
