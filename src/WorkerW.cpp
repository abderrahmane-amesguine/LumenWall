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
    if (candidate && IsWindow(candidate)) {
        search->worker = candidate;
        return FALSE; // Stop only after finding a usable wallpaper surface.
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

    // Explorer may need a moment to create/rearrange its wallpaper WorkerW.
    // Try the commonly used spawn request first, then the alternate lParam
    // used by some Explorer builds.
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

        if (HWND worker = SearchForWallpaperWorker()) {
            return worker;
        }

        // Progman can be recreated during an Explorer restart. Refresh the
        // handle before the next attempt rather than reusing a stale HWND.
        programManager = FindWindowW(L"Progman", nullptr);
        if (!programManager) return nullptr;
    }

    return nullptr;
}
