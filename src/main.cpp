#include "ImageLoader.h"
#include "Library.h"
#include "MediaFile.h"
#include "WallpaperHost.h"
#include "WorkerW.h"
#include "resource.h"

#include <Windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <mfapi.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <winreg.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <vector>

namespace {
constexpr wchar_t kControlWindowClass[] = L"LumenWallControlWindow";
constexpr wchar_t kMainWindowClass[] = L"LumenWallMainWindow";
constexpr UINT kTrayMessage = WM_APP + 10;
constexpr UINT kCommandOpen = 1000;
constexpr UINT kCommandChooseImage = 1001;
constexpr UINT kCommandOpenSettings = 1002;
constexpr UINT kCommandExit = 1003;
constexpr UINT kCommandOpenLibrary = 1004;
constexpr UINT kButtonChooseImage = 2001;
constexpr UINT kButtonOpenSettings = 2002;
constexpr UINT kButtonOpenLibrary = 2003;
constexpr UINT kButtonFill = 2004;
constexpr UINT kButtonFit = 2005;
constexpr UINT kButtonStartup = 2006;
constexpr UINT kButtonOpenLibraryFolder = 2007;
constexpr UINT kTrayIconId = 1;
constexpr UINT_PTR kWatchdogTimer = 1;
constexpr UINT kWatchdogIntervalMs = 900;
constexpr int kSidebarWidth = 230;
constexpr int kContentLeft = 252;
constexpr int kContentRightPadding = 28;

constexpr COLORREF kWindowBackground = RGB(18, 20, 25);
constexpr COLORREF kSidebarBackground = RGB(22, 25, 31);
constexpr COLORREF kCardBackground = RGB(29, 33, 41);
constexpr COLORREF kCardBorder = RGB(48, 54, 65);
constexpr COLORREF kTextPrimary = RGB(238, 241, 247);
constexpr COLORREF kTextSecondary = RGB(151, 160, 175);
constexpr COLORREF kAccent = RGB(91, 151, 255);
constexpr COLORREF kAccentPressed = RGB(64, 119, 213);
constexpr COLORREF kButtonSecondary = RGB(48, 55, 67);

enum class View {
    Overview,
    Library,
    Settings
};

HINSTANCE gInstance = nullptr;
HWND gControlWindow = nullptr;
HWND gMainWindow = nullptr;
HWND gChooseButton = nullptr;
HWND gLibraryButton = nullptr;
HWND gSettingsButton = nullptr;
HWND gFillButton = nullptr;
HWND gFitButton = nullptr;
HWND gStartupButton = nullptr;
HWND gLibraryFolderButton = nullptr;
WallpaperHost gWallpaper;
NOTIFYICONDATAW gTrayIcon{};
UINT gTaskbarCreatedMessage = 0;
std::wstring gSettingsFile;
std::wstring gCurrentWallpaper;
HBITMAP gPreviewBitmap = nullptr;
HBITMAP gBrandingLogo = nullptr;
UINT gBrandingLogoWidth = 0;
UINT gBrandingLogoHeight = 0;
HICON gAppLargeIcon = nullptr;
HICON gAppSmallIcon = nullptr;
HFONT gButtonFont = nullptr;
HFONT gTitleFont = nullptr;
HFONT gHeadingFont = nullptr;
HFONT gBodyFont = nullptr;
HFONT gSmallFont = nullptr;
HFONT gCardTitleFont = nullptr;
View gCurrentView = View::Overview;
FitMode gFitMode = FitMode::Fill;
bool gStartupEnabled = false;
bool gPaused = false;
ULONGLONG gLastAttachAttempt = 0;
std::vector<LibraryItem> gLibrary;
int gLibraryScroll = 0;
int gLibraryMaxScroll = 0;

std::wstring GetSettingsDirectory() {
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData))) {
        return L"";
    }

    std::wstring directory(localAppData);
    CoTaskMemFree(localAppData);
    directory += L"\\LumenWall";
    CreateDirectoryW(directory.c_str(), nullptr);
    return directory;
}

std::wstring GetSettingsFilePath() {
    const std::wstring directory = GetSettingsDirectory();
    return directory.empty() ? L"" : directory + L"\\settings.ini";
}

std::wstring ReadSetting(const wchar_t* section, const wchar_t* key) {
    if (gSettingsFile.empty()) return L"";
    std::array<wchar_t, 32768> buffer{};
    GetPrivateProfileStringW(section, key, L"", buffer.data(),
        static_cast<DWORD>(buffer.size()), gSettingsFile.c_str());
    return buffer.data();
}

void WriteSetting(const wchar_t* section, const wchar_t* key, const std::wstring& value) {
    if (!gSettingsFile.empty()) {
        WritePrivateProfileStringW(section, key, value.c_str(), gSettingsFile.c_str());
    }
}

FitMode ReadFitModeSetting() {
    const std::wstring value = ReadSetting(L"Display", L"FitMode");
    return _wcsicmp(value.c_str(), L"fit") == 0 ? FitMode::Fit : FitMode::Fill;
}

void SaveFitModeSetting(FitMode mode) {
    WriteSetting(L"Display", L"FitMode", mode == FitMode::Fit ? L"fit" : L"fill");
}

std::wstring GetExecutablePath() {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return L"";
    return std::wstring(path.data(), length);
}

bool IsStartupEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    const LONG result = RegQueryValueExW(key, L"LumenWall", nullptr, &type, nullptr, &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && type == REG_SZ && size > 0;
}

bool SetStartupEnabled(bool enable) {
    const wchar_t* runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    if (!enable) {
        const LONG result = RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, L"LumenWall");
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }

    const std::wstring executable = GetExecutablePath();
    if (executable.empty()) return false;
    const std::wstring command = L"\"" + executable + L"\"";
    const LONG result = RegSetKeyValueW(HKEY_CURRENT_USER, runKey, L"LumenWall", REG_SZ,
        command.c_str(), static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    return result == ERROR_SUCCESS;
}

std::wstring ChooseMediaFile(HWND owner) {
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter =
        L"Supported wallpapers\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.webp;*.mp4;*.m4v;*.mov;*.wmv;*.avi\0"
        L"Images\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.webp\0"
        L"Videos\0*.mp4;*.m4v;*.mov;*.wmv;*.avi;*.mkv;*.webm\0"
        L"All files\0*.*\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Choose a wallpaper image or video";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&dialog) ? std::wstring(path.data()) : L"";
}

void ShowError(const std::wstring& message) {
    MessageBoxW(gMainWindow ? gMainWindow : gControlWindow, message.c_str(),
        L"LumenWall", MB_OK | MB_ICONERROR);
}

std::wstring FileNameFromPath(const std::wstring& path) {
    const size_t separator = path.find_last_of(L"\\/");
    return separator == std::wstring::npos ? path : path.substr(separator + 1);
}

void UpdatePreviewBitmap(const std::wstring& path) {
    if (gPreviewBitmap) {
        DeleteObject(gPreviewBitmap);
        gPreviewBitmap = nullptr;
    }
    if (path.empty()) return;
    gPreviewBitmap = CreateShellThumbnail(path, 360, 220);
}

bool IsForegroundFullscreenApp() {
    HWND foreground = GetForegroundWindow();
    if (!foreground || !IsWindowVisible(foreground)) return false;

    DWORD processId = 0;
    GetWindowThreadProcessId(foreground, &processId);
    if (processId == GetCurrentProcessId()) return false;

    wchar_t className[256]{};
    if (GetClassNameW(foreground, className, static_cast<int>(std::size(className))) > 0) {
        if (wcscmp(className, L"Progman") == 0 ||
            wcscmp(className, L"WorkerW") == 0 ||
            wcscmp(className, L"Shell_TrayWnd") == 0 ||
            wcscmp(className, L"Shell_SecondaryTrayWnd") == 0 ||
            wcscmp(className, L"MultitaskingViewFrame") == 0 ||
            wcscmp(className, L"ForegroundStaging") == 0) {
            return false;
        }
    }

    if (IsZoomed(foreground)) return false;

    RECT windowRect{};
    if (!GetWindowRect(foreground, &windowRect)) return false;
    HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (!monitor || !GetMonitorInfoW(monitor, &monitorInfo)) return false;

    const RECT& bounds = monitorInfo.rcMonitor;
    constexpr int tolerance = 2;
    return windowRect.left <= bounds.left + tolerance &&
        windowRect.top <= bounds.top + tolerance &&
        windowRect.right >= bounds.right - tolerance &&
        windowRect.bottom >= bounds.bottom - tolerance;
}

bool TryAttachWallpaper(std::wstring* errorOut) {
    if (gWallpaper.IsAttached()) return true;

    HWND workerW = FindDesktopWorkerW();
    if (!workerW) {
        if (errorOut) *errorOut = L"Waiting for the Windows desktop surface (Explorer WorkerW).";
        return false;
    }

    gWallpaper.Destroy();
    std::wstring error;
    if (!gWallpaper.Create(gInstance, workerW, error)) {
        if (errorOut) *errorOut = error;
        return false;
    }

    gWallpaper.SetFitMode(gFitMode);
    gPaused = false;
    gWallpaper.SetPaused(false);

    if (!gCurrentWallpaper.empty() &&
        GetFileAttributesW(gCurrentWallpaper.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring loadError;
        if (!gWallpaper.LoadWallpaper(gCurrentWallpaper, loadError) && errorOut) {
            *errorOut = loadError;
        }
    }
    return true;
}

bool ApplyMedia(const std::wstring& path) {
    if (path.empty()) return false;
    if (!gWallpaper.IsAttached()) {
        std::wstring ignored;
        TryAttachWallpaper(&ignored);
    }

    const bool attached = gWallpaper.IsAttached();
    if (attached) {
        std::wstring error;
        if (!gWallpaper.LoadWallpaper(path, error)) {
            ShowError(error);
            return false;
        }
    }

    gCurrentWallpaper = path;
    WriteSetting(L"Wallpaper", L"LastImage", path);
    UpdatePreviewBitmap(path);
    gPaused = false;
    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
    return true;
}

void ChooseAndApplyMedia() {
    const std::wstring selected = ChooseMediaFile(gMainWindow ? gMainWindow : gControlWindow);
    if (selected.empty()) return;

    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::wstring libraryPath = ImportIntoLibrary(selected);
    if (libraryPath.empty()) libraryPath = selected;
    RefreshLibrary(gLibrary);
    gLibraryScroll = 0;
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    ApplyMedia(libraryPath);
}

void OpenFolder(const std::wstring& directory) {
    if (!directory.empty()) {
        ShellExecuteW(gMainWindow, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void OpenSettingsFolder() {
    OpenFolder(GetSettingsDirectory());
}

void OpenLibraryFolder() {
    OpenFolder(GetLibraryDirectory());
}

void DrawRoundedPanel(HDC dc, const RECT& rect, COLORREF fill, COLORREF border, int radius = 14) {
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);
}

void DrawTextLine(HDC dc, const wchar_t* text, RECT rect, HFONT font,
    COLORREF color, UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &rect, format | DT_NOPREFIX);
    if (oldFont) SelectObject(dc, oldFont);
}

void DrawTextLine(HDC dc, const std::wstring& text, RECT rect, HFONT font,
    COLORREF color, UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    DrawTextLine(dc, text.c_str(), rect, font, color, format);
}

HFONT MakeFont(int pointSize, int weight = FW_NORMAL) {
    return CreateFontW(-MulDiv(pointSize, 96, 72), 0, 0, 0, weight,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI");
}

void DrawBitmapCover(HDC dc, HBITMAP bitmap, const RECT& destination) {
    if (!bitmap) return;
    BITMAP info{};
    if (GetObjectW(bitmap, sizeof(info), &info) != sizeof(info) || info.bmWidth <= 0 || info.bmHeight <= 0) {
        return;
    }

    const int dstWidth = destination.right - destination.left;
    const int dstHeight = destination.bottom - destination.top;
    if (dstWidth <= 0 || dstHeight <= 0) return;

    const double srcAspect = static_cast<double>(info.bmWidth) / info.bmHeight;
    const double dstAspect = static_cast<double>(dstWidth) / dstHeight;
    int srcWidth = info.bmWidth;
    int srcHeight = info.bmHeight;
    int srcX = 0;
    int srcY = 0;
    if (srcAspect > dstAspect) {
        srcWidth = static_cast<int>(info.bmHeight * dstAspect + 0.5);
        srcX = (info.bmWidth - srcWidth) / 2;
    } else {
        srcHeight = static_cast<int>(info.bmWidth / dstAspect + 0.5);
        srcY = (info.bmHeight - srcHeight) / 2;
    }

    HDC memoryDc = CreateCompatibleDC(dc);
    if (!memoryDc) return;
    HGDIOBJ oldBitmap = SelectObject(memoryDc, bitmap);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, destination.left, destination.top, nullptr);
    StretchBlt(dc, destination.left, destination.top, dstWidth, dstHeight,
        memoryDc, srcX, srcY, srcWidth, srcHeight, SRCCOPY);
    SelectObject(memoryDc, oldBitmap);
    DeleteDC(memoryDc);
}

void DrawAlphaBitmap(HDC dc, HBITMAP bitmap, int sourceWidth, int sourceHeight, const RECT& destination) {
    if (!bitmap || sourceWidth <= 0 || sourceHeight <= 0) return;
    const int destWidth = destination.right - destination.left;
    const int destHeight = destination.bottom - destination.top;
    if (destWidth <= 0 || destHeight <= 0) return;

    const double scale = std::min(
        static_cast<double>(destWidth) / sourceWidth,
        static_cast<double>(destHeight) / sourceHeight);
    const int drawWidth = std::max(1, static_cast<int>(sourceWidth * scale + 0.5));
    const int drawHeight = std::max(1, static_cast<int>(sourceHeight * scale + 0.5));
    const int drawX = destination.left + (destWidth - drawWidth) / 2;
    const int drawY = destination.top + (destHeight - drawHeight) / 2;

    HDC memoryDc = CreateCompatibleDC(dc);
    if (!memoryDc) return;
    HGDIOBJ oldBitmap = SelectObject(memoryDc, bitmap);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, drawX, drawY, nullptr);
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    AlphaBlend(dc, drawX, drawY, drawWidth, drawHeight,
        memoryDc, 0, 0, sourceWidth, sourceHeight, blend);
    SelectObject(memoryDc, oldBitmap);
    DeleteDC(memoryDc);
}

void DrawPreview(HDC dc, const RECT& rect) {
    DrawRoundedPanel(dc, rect, RGB(15, 17, 22), kCardBorder, 10);
    const int inset = 8;
    RECT inner{ rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset };
    if (!gPreviewBitmap) {
        const bool video = IsVideoFilePath(gCurrentWallpaper);
        DrawTextLine(dc, gCurrentWallpaper.empty() ? L"NO PREVIEW" : (video ? L"VIDEO" : L"NO PREVIEW"),
            inner, gCardTitleFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    const int saved = SaveDC(dc);
    if (saved) {
        IntersectClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
        DrawBitmapCover(dc, gPreviewBitmap, inner);
        RestoreDC(dc, saved);
    }
}

int ContentRight(const RECT& client) {
    return client.right - kContentRightPadding;
}

void GetOverviewMetrics(const RECT& client, RECT& hero, RECT& bottomLeft, RECT& bottomRight) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const int contentRight = width - kContentRightPadding;
    const int contentBottom = height - 46;
    const int bottomCardHeight = 140;
    const int bottomTop = contentBottom - bottomCardHeight;
    const int heroTop = 108;
    const int heroBottom = bottomTop - 16;

    hero = { kContentLeft, heroTop, contentRight, heroBottom };
    const int gap = 16;
    const int cardWidth = (contentRight - kContentLeft - gap) / 2;
    bottomLeft = { kContentLeft, bottomTop, kContentLeft + cardWidth, bottomTop + bottomCardHeight };
    bottomRight = { kContentLeft + cardWidth + gap, bottomTop, contentRight, bottomTop + bottomCardHeight };
}

struct LibraryLayout {
    int left = 0;
    int right = 0;
    int top = 0;
    int bottom = 0;
    int gap = 16;
    int columns = 3;
    int tileWidth = 0;
    int thumbHeight = 0;
    int tileHeight = 0;
};

LibraryLayout GetLibraryLayout(const RECT& client) {
    LibraryLayout layout;
    layout.left = kContentLeft;
    layout.right = client.right - kContentRightPadding;
    layout.top = 104;
    layout.bottom = client.bottom - 48;
    const int availableWidth = layout.right - layout.left - layout.gap * (layout.columns - 1);
    layout.tileWidth = availableWidth / layout.columns;
    layout.thumbHeight = (layout.tileWidth * 9) / 16;
    layout.tileHeight = layout.thumbHeight + 44;
    return layout;
}

void UpdateLibraryScrollLimit(const RECT& client) {
    const LibraryLayout layout = GetLibraryLayout(client);
    const int rows = static_cast<int>((gLibrary.size() + layout.columns - 1) / layout.columns);
    const int contentHeight = rows == 0 ? 0 : rows * layout.tileHeight + (rows - 1) * layout.gap;
    const int viewHeight = layout.bottom - layout.top;
    gLibraryMaxScroll = std::max(0, contentHeight - viewHeight);
    gLibraryScroll = std::min(std::max(0, gLibraryScroll), gLibraryMaxScroll);
}

int HitLibraryTile(const RECT& client, POINT point) {
    const LibraryLayout layout = GetLibraryLayout(client);
    if (point.x < layout.left || point.x >= layout.right ||
        point.y < layout.top || point.y >= layout.bottom) {
        return -1;
    }
    for (size_t index = 0; index < gLibrary.size(); ++index) {
        const int row = static_cast<int>(index) / layout.columns;
        const int column = static_cast<int>(index) % layout.columns;
        RECT tile{
            layout.left + column * (layout.tileWidth + layout.gap),
            layout.top + row * (layout.tileHeight + layout.gap) - gLibraryScroll,
            layout.left + column * (layout.tileWidth + layout.gap) + layout.tileWidth,
            layout.top + row * (layout.tileHeight + layout.gap) - gLibraryScroll + layout.tileHeight
        };
        if (PtInRect(&tile, point)) return static_cast<int>(index);
    }
    return -1;
}

RECT GetSidebarNavRect(int index) {
    const int top = 122 + index * 52;
    return RECT{ 14, top, kSidebarWidth - 16, top + 44 };
}

int HitSidebarNav(POINT point) {
    for (int index = 0; index < 3; ++index) {
        RECT rect = GetSidebarNavRect(index);
        if (PtInRect(&rect, point)) return index;
    }
    return -1;
}

void DrawSidebar(HDC dc, const RECT& client) {
    const int height = client.bottom - client.top;
    RECT sidebar{ 0, 0, kSidebarWidth, height };
    HBRUSH sidebarBrush = CreateSolidBrush(kSidebarBackground);
    FillRect(dc, &sidebar, sidebarBrush);
    DeleteObject(sidebarBrush);

    RECT logoRect{ 22, 22, kSidebarWidth - 20, 78 };
    if (gBrandingLogo) {
        DrawAlphaBitmap(dc, gBrandingLogo, static_cast<int>(gBrandingLogoWidth),
            static_cast<int>(gBrandingLogoHeight), logoRect);
    } else {
        DrawTextLine(dc, L"LumenWall", RECT{ 26, 24, kSidebarWidth - 16, 56 }, gTitleFont, kTextPrimary);
    }
    DrawTextLine(dc, L"LIGHTWEIGHT WALLPAPER", RECT{ 26, 82, kSidebarWidth - 16, 102 }, gSmallFont, kTextSecondary);

    const wchar_t* labels[] = { L"Overview", L"Library", L"Settings" };
    for (int index = 0; index < 3; ++index) {
        RECT rect = GetSidebarNavRect(index);
        const bool active = static_cast<int>(gCurrentView) == index;
        if (active) {
            DrawRoundedPanel(dc, rect, RGB(36, 43, 55), RGB(36, 43, 55), 9);
            RECT marker{ rect.left, rect.top + 9, rect.left + 3, rect.bottom - 9 };
            HBRUSH markerBrush = CreateSolidBrush(kAccent);
            FillRect(dc, &marker, markerBrush);
            DeleteObject(markerBrush);
        }
        RECT textRect{ rect.left + 18, rect.top, rect.right - 10, rect.bottom };
        DrawTextLine(dc, labels[index], textRect, gButtonFont,
            active ? RGB(235, 242, 255) : kTextSecondary);
    }

    DrawTextLine(dc, L"IMAGES & VIDEO", RECT{ 26, height - 122, kSidebarWidth - 14, height - 102 },
        gSmallFont, kTextSecondary);
    DrawTextLine(dc, L"Direct3D 11", RECT{ 26, height - 96, kSidebarWidth - 14, height - 74 },
        gBodyFont, kTextPrimary);
    DrawTextLine(dc, L"Media Foundation", RECT{ 26, height - 74, kSidebarWidth - 14, height - 52 },
        gBodyFont, kTextSecondary);
    DrawTextLine(dc, L"v0.3.0  /  Phase 2", RECT{ 26, height - 40, kSidebarWidth - 14, height - 20 },
        gSmallFont, RGB(111, 120, 135));
}

void DrawOverview(HDC dc, const RECT& client) {
    RECT hero{};
    RECT renderCard{};
    RECT playbackCard{};
    GetOverviewMetrics(client, hero, renderCard, playbackCard);
    DrawRoundedPanel(dc, hero, kCardBackground, kCardBorder, 16);

    const int left = hero.left + 28;
    DrawTextLine(dc, L"CURRENT WALLPAPER", RECT{ left, hero.top + 22, left + 280, hero.top + 48 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Desktop surface", RECT{ left, hero.top + 52, left + 260, hero.top + 78 },
        gBodyFont, kTextSecondary);

    const std::wstring name = gCurrentWallpaper.empty()
        ? std::wstring(L"No wallpaper selected")
        : FileNameFromPath(gCurrentWallpaper);
    DrawTextLine(dc, name, RECT{ left, hero.top + 82, hero.right - 360, hero.top + 126 },
        gHeadingFont, kTextPrimary);
    const std::wstring path = gCurrentWallpaper.empty()
        ? std::wstring(L"Choose an image or video to get started.")
        : gCurrentWallpaper;
    DrawTextLine(dc, path, RECT{ left, hero.top + 126, hero.right - 360, hero.top + 154 },
        gBodyFont, kTextSecondary);

    std::wstring pillText;
    COLORREF pillFill = RGB(62, 55, 42);
    COLORREF pillBorder = RGB(90, 76, 52);
    COLORREF pillTextColor = RGB(238, 198, 122);
    if (gCurrentWallpaper.empty()) {
        pillText = L"WAITING FOR WALLPAPER";
    } else if (gPaused) {
        pillText = L"PAUSED - FULLSCREEN APP ACTIVE";
        pillFill = RGB(62, 55, 42);
        pillBorder = RGB(90, 76, 52);
        pillTextColor = RGB(238, 198, 122);
    } else if (IsVideoFilePath(gCurrentWallpaper)) {
        pillText = L"VIDEO WALLPAPER ACTIVE";
        pillFill = RGB(31, 65, 51);
        pillBorder = RGB(42, 91, 68);
        pillTextColor = RGB(145, 230, 177);
    } else {
        pillText = L"DESKTOP WALLPAPER ACTIVE";
        pillFill = RGB(31, 65, 51);
        pillBorder = RGB(42, 91, 68);
        pillTextColor = RGB(145, 230, 177);
    }

    RECT activePill{ left, hero.top + 168, left + 300, hero.top + 192 };
    DrawRoundedPanel(dc, activePill, pillFill, pillBorder, 12);
    DrawTextLine(dc, pillText, activePill, gSmallFont, pillTextColor,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT previewRect{ hero.right - 328, hero.top + 28, hero.right - 28, hero.top + 198 };
    DrawPreview(dc, previewRect);

    DrawRoundedPanel(dc, renderCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, playbackCard, kCardBackground, kCardBorder, 14);

    DrawTextLine(dc, L"RENDERER", RECT{ renderCard.left + 22, renderCard.top + 16, renderCard.right - 16, renderCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Direct3D 11", RECT{ renderCard.left + 22, renderCard.top + 44, renderCard.right - 16, renderCard.top + 74 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Images via WIC, videos via Media Foundation.", 
        RECT{ renderCard.left + 22, renderCard.top + 82, renderCard.right - 16, renderCard.top + 108 },
        gBodyFont, kTextSecondary);

    DrawTextLine(dc, L"PLAYBACK", RECT{ playbackCard.left + 22, playbackCard.top + 16, playbackCard.right - 16, playbackCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Auto-pause", RECT{ playbackCard.left + 22, playbackCard.top + 44, playbackCard.right - 16, playbackCard.top + 74 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Pauses video while a fullscreen app or game is open.",
        RECT{ playbackCard.left + 22, playbackCard.top + 82, playbackCard.right - 16, playbackCard.top + 108 },
        gBodyFont, kTextSecondary);

    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    DrawTextLine(dc, L"LUMENWALL 0.3.0  /  IMAGES & VIDEO",
        RECT{ kContentLeft, height - 32, width - kContentRightPadding, height - 12 },
        gSmallFont, RGB(111, 120, 135));
}

void DrawLibrary(HDC dc, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const LibraryLayout layout = GetLibraryLayout(client);

    DrawTextLine(dc, L"Your library", RECT{ kContentLeft, 22, width - 220, 58 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Saved wallpapers. Click a thumbnail to apply it to the desktop.",
        RECT{ kContentLeft, 60, width - 220, 86 }, gBodyFont, kTextSecondary);

    const int saved = SaveDC(dc);
    if (saved) {
        IntersectClipRect(dc, layout.left, layout.top, layout.right, layout.bottom);
        if (gLibrary.empty()) {
            RECT emptyRect{ layout.left, layout.top, layout.right, layout.top + 180 };
            DrawTextLine(dc, L"Your library is empty", emptyRect, gHeadingFont, kTextSecondary,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            RECT hintRect{ layout.left, layout.top + 58, layout.right, layout.top + 88 };
            DrawTextLine(dc, L"Choose a wallpaper from Overview and it will be saved here automatically.",
                hintRect, gBodyFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        for (size_t index = 0; index < gLibrary.size(); ++index) {
            const LibraryItem& item = gLibrary[index];
            const int row = static_cast<int>(index) / layout.columns;
            const int column = static_cast<int>(index) % layout.columns;
            RECT tile{
                layout.left + column * (layout.tileWidth + layout.gap),
                layout.top + row * (layout.tileHeight + layout.gap) - gLibraryScroll,
                layout.left + column * (layout.tileWidth + layout.gap) + layout.tileWidth,
                layout.top + row * (layout.tileHeight + layout.gap) - gLibraryScroll + layout.tileHeight
            };
            if (tile.bottom < layout.top || tile.top > layout.bottom) continue;

            const bool current = !gCurrentWallpaper.empty() && _wcsicmp(gCurrentWallpaper.c_str(), item.path.c_str()) == 0;
            DrawRoundedPanel(dc, tile, kCardBackground, current ? kAccent : kCardBorder, 12);

            RECT thumb{ tile.left + 8, tile.top + 8, tile.right - 8, tile.top + 8 + layout.thumbHeight };
            RECT thumbBack{ thumb.left, thumb.top, thumb.right, thumb.bottom };
            HBRUSH darkBrush = CreateSolidBrush(RGB(15, 17, 22));
            FillRect(dc, &thumbBack, darkBrush);
            DeleteObject(darkBrush);

            if (item.thumbnail) {
                const int thumbSaved = SaveDC(dc);
                if (thumbSaved) {
                    IntersectClipRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom);
                    DrawBitmapCover(dc, item.thumbnail, thumb);
                    RestoreDC(dc, thumbSaved);
                }
            } else {
                DrawTextLine(dc, item.isVideo ? L"VIDEO" : L"IMAGE", thumb, gCardTitleFont, kTextSecondary,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            if (item.isVideo) {
                RECT badge{ thumb.left + 8, thumb.top + 8, thumb.left + 58, thumb.top + 26 };
                DrawRoundedPanel(dc, badge, RGB(18, 20, 25), kCardBorder, 7);
                DrawTextLine(dc, L"VIDEO", badge, gSmallFont, kTextPrimary,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            RECT nameRect{ tile.left + 12, thumb.bottom + 4, tile.right - 12, tile.bottom - 4 };
            DrawTextLine(dc, item.name, nameRect, gBodyFont, current ? kTextPrimary : kTextSecondary);
        }
        RestoreDC(dc, saved);
    }

    const int trackHeight = layout.bottom - layout.top;
    if (gLibraryMaxScroll > 0 && trackHeight > 0 && trackHeight + gLibraryMaxScroll > 0) {
        const int rawThumbHeight = trackHeight * trackHeight / (trackHeight + gLibraryMaxScroll);
        const int thumbHeight = std::max(28, rawThumbHeight);
        const int thumbTop = layout.top +
            (trackHeight - thumbHeight) * std::min(gLibraryScroll, gLibraryMaxScroll) / gLibraryMaxScroll;
        RECT track{ layout.right + 10, layout.top, layout.right + 15, layout.bottom };
        RECT thumb{ track.left, thumbTop, track.right, thumbTop + thumbHeight };
        HBRUSH trackBrush = CreateSolidBrush(RGB(31, 35, 44));
        FillRect(dc, &track, trackBrush);
        DeleteObject(trackBrush);
        HBRUSH thumbBrush = CreateSolidBrush(RGB(78, 91, 114));
        FillRect(dc, &thumb, thumbBrush);
        DeleteObject(thumbBrush);
    }

    DrawTextLine(dc, L"LUMENWALL 0.3.0  /  LIBRARY",
        RECT{ kContentLeft, height - 32, width - kContentRightPadding, height - 12 },
        gSmallFont, RGB(111, 120, 135));
}

void DrawSettings(HDC dc, const RECT& client) {
    const int height = client.bottom - client.top;
    const int right = ContentRight(client);

    DrawTextLine(dc, L"Settings", RECT{ kContentLeft, 22, right, 58 }, gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Tune how wallpapers fill the screen and how LumenWall runs.",
        RECT{ kContentLeft, 60, right, 86 }, gBodyFont, kTextSecondary);

    RECT fitCard{ kContentLeft, 104, right, 282 };
    RECT startupCard{ kContentLeft, 298, right, 444 };
    RECT playbackCard{ kContentLeft, 460, right, 590 };
    DrawRoundedPanel(dc, fitCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, startupCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, playbackCard, kCardBackground, kCardBorder, 14);

    DrawTextLine(dc, L"WALLPAPER FIT",
        RECT{ fitCard.left + 24, fitCard.top + 16, fitCard.right - 24, fitCard.top + 42 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Fill crops the wallpaper to cover every pixel. Fit shows the whole image with black bars.",
        RECT{ fitCard.left + 24, fitCard.top + 46, fitCard.right - 24, fitCard.top + 74 },
        gBodyFont, kTextSecondary);
    DrawTextLine(dc, L"Current mode",
        RECT{ fitCard.left + 24, fitCard.top + 74, fitCard.right - 24, fitCard.top + 98 },
        gBodyFont, kTextSecondary);

    DrawTextLine(dc, L"STARTUP",
        RECT{ startupCard.left + 24, startupCard.top + 16, startupCard.right - 24, startupCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Launch with Windows",
        RECT{ startupCard.left + 24, startupCard.top + 40, startupCard.right - 24, startupCard.top + 70 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Start LumenWall automatically when you sign in.",
        RECT{ startupCard.left + 24, startupCard.top + 70, startupCard.right - 24, startupCard.top + 94 },
        gBodyFont, kTextSecondary);

    DrawTextLine(dc, L"AUTO-PAUSE",
        RECT{ playbackCard.left + 24, playbackCard.top + 16, playbackCard.right - 24, playbackCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Fullscreen aware",
        RECT{ playbackCard.left + 24, playbackCard.top + 40, playbackCard.right - 24, playbackCard.top + 70 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Video decoding pauses automatically when a fullscreen app or game covers the desktop.",
        RECT{ playbackCard.left + 24, playbackCard.top + 72, playbackCard.right - 24, playbackCard.top + 96 },
        gBodyFont, kTextSecondary);
    DrawTextLine(dc,
        gPaused ? L"Status: paused by a fullscreen app" : L"Status: monitoring the foreground window",
        RECT{ playbackCard.left + 24, playbackCard.top + 98, playbackCard.right - 24, playbackCard.top + 122 },
        gSmallFont, gPaused ? RGB(238, 198, 122) : RGB(145, 230, 177));

    DrawTextLine(dc, L"LUMENWALL 0.3.0  /  SETTINGS",
        RECT{ kContentLeft, height - 32, right, height - 12 },
        gSmallFont, RGB(111, 120, 135));
}

void DrawMainWindow(HDC dc, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;
    RECT background{ 0, 0, width, height };
    HBRUSH backgroundBrush = CreateSolidBrush(kWindowBackground);
    FillRect(dc, &background, backgroundBrush);
    DeleteObject(backgroundBrush);

    DrawSidebar(dc, client);
    if (gCurrentView == View::Overview) {
        DrawOverview(dc, client);
    } else if (gCurrentView == View::Library) {
        DrawLibrary(dc, client);
    } else {
        DrawSettings(dc, client);
    }
}

std::wstring ButtonLabel(UINT id) {
    switch (id) {
    case kButtonChooseImage:
        return gCurrentView == View::Library ? L"Add wallpaper" : L"Choose wallpaper";
    case kButtonOpenLibrary:
        return L"Open library";
    case kButtonOpenSettings:
        return L"Open settings folder";
    case kButtonOpenLibraryFolder:
        return L"Open library folder";
    case kButtonFill:
        return L"Fill (crop)";
    case kButtonFit:
        return L"Fit (black bars)";
    case kButtonStartup:
        return gStartupEnabled ? L"Launch with Windows: On" : L"Launch with Windows: Off";
    default:
        return L"";
    }
}

void DrawOwnerButton(const DRAWITEMSTRUCT* item) {
    if (!item || item->CtlType != ODT_BUTTON) return;

    const UINT id = item->CtlID;
    const bool primary = id == kButtonChooseImage;
    const bool toggle = id == kButtonFill || id == kButtonFit || id == kButtonStartup;
    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    const bool focused = (item->itemState & ODS_FOCUS) != 0;
    const bool selected =
        (id == kButtonFill && gFitMode == FitMode::Fill) ||
        (id == kButtonFit && gFitMode == FitMode::Fit) ||
        (id == kButtonStartup && gStartupEnabled);

    COLORREF fill = kButtonSecondary;
    if (primary) {
        fill = pressed ? kAccentPressed : kAccent;
    } else if (toggle && selected) {
        fill = pressed ? kAccentPressed : kAccent;
    } else if (pressed) {
        fill = RGB(39, 46, 57);
    }

    const bool onWindowBackground =
        (id == kButtonChooseImage && gCurrentView == View::Library) ||
        id == kButtonOpenSettings || id == kButtonOpenLibraryFolder;
    HBRUSH backdrop = CreateSolidBrush(onWindowBackground ? kWindowBackground : kCardBackground);
    FillRect(item->hDC, &item->rcItem, backdrop);
    DeleteObject(backdrop);

    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, fill);
    HGDIOBJ oldBrush = SelectObject(item->hDC, brush);
    HGDIOBJ oldPen = SelectObject(item->hDC, pen);
    RoundRect(item->hDC, item->rcItem.left, item->rcItem.top,
        item->rcItem.right, item->rcItem.bottom, 9, 9);
    SelectObject(item->hDC, oldBrush);
    SelectObject(item->hDC, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);

    SetBkMode(item->hDC, TRANSPARENT);
    SetTextColor(item->hDC, RGB(255, 255, 255));
    HGDIOBJ oldFont = gButtonFont ? SelectObject(item->hDC, gButtonFont) : nullptr;
    RECT textRect = item->rcItem;
    const std::wstring label = ButtonLabel(id);
    DrawTextW(item->hDC, label.c_str(), -1, &textRect,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (oldFont) SelectObject(item->hDC, oldFont);

    if (focused) {
        RECT focusRect = item->rcItem;
        InflateRect(&focusRect, -5, -5);
        DrawFocusRect(item->hDC, &focusRect);
    }
}

void LayoutControls(HWND window) {
    if (!window) return;
    RECT client{};
    GetClientRect(window, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;

    const bool overview = gCurrentView == View::Overview;
    const bool library = gCurrentView == View::Library;
    const bool settings = gCurrentView == View::Settings;

    auto place = [](HWND control, bool visible, int x, int y, int w, int h) {
        if (!control) return;
        ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        MoveWindow(control, x, y, w, h, TRUE);
        InvalidateRect(control, nullptr, TRUE);
    };

    if (overview) {
        RECT hero{};
        RECT renderCard{};
        RECT playbackCard{};
        GetOverviewMetrics(client, hero, renderCard, playbackCard);
        const int buttonY = hero.bottom - 58;
        place(gChooseButton, true, hero.left + 28, buttonY, 178, 42);
        place(gLibraryButton, true, hero.left + 28 + 178 + 12, buttonY, 150, 42);
    } else if (library) {
        place(gChooseButton, true, width - kContentRightPadding - 178, 20, 178, 42);
        place(gLibraryButton, false, 0, 0, 0, 0);
    } else {
        place(gChooseButton, false, 0, 0, 0, 0);
        place(gLibraryButton, false, 0, 0, 0, 0);
    }

    place(gFillButton, settings, kContentLeft + 24, 212, 190, 38);
    place(gFitButton, settings, kContentLeft + 24 + 190 + 12, 212, 220, 38);
    place(gStartupButton, settings, kContentLeft + 24, 398, 270, 38);
    place(gSettingsButton, settings, kContentLeft, 604, 190, 40);
    place(gLibraryFolderButton, settings, kContentLeft + 202, 604, 190, 40);
    (void)height;
}

void SetView(View view) {
    if (gCurrentView == view) return;
    gCurrentView = view;
    if (view == View::Library) {
        RefreshLibrary(gLibrary);
    }
    if (gMainWindow) {
        LayoutControls(gMainWindow);
        InvalidateRect(gMainWindow, nullptr, FALSE);
        if (gChooseButton) InvalidateRect(gChooseButton, nullptr, TRUE);
    }
}

void ShowMainWindow() {
    if (!gMainWindow || !IsWindow(gMainWindow)) return;
    ShowWindow(gMainWindow, SW_SHOWNORMAL);
    SetForegroundWindow(gMainWindow);
    UpdateWindow(gMainWindow);
}

void ShowTrayMenu(HWND window) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kCommandOpen, L"Open LumenWall");
    AppendMenuW(menu, MF_STRING, kCommandChooseImage, L"Choose wallpaper...");
    AppendMenuW(menu, MF_STRING, kCommandOpenLibrary, L"Open library");
    AppendMenuW(menu, MF_STRING, kCommandOpenSettings, L"Open settings folder");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCommandExit, L"Exit LumenWall");

    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(window);
    const UINT command = TrackPopupMenu(menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        cursor.x, cursor.y, 0, window, nullptr);
    DestroyMenu(menu);
    PostMessageW(window, WM_NULL, 0, 0);
    if (command != 0) PostMessageW(window, WM_COMMAND, command, 0);
}

void DestroyAppIcons() {
    if (gAppSmallIcon) DestroyIcon(gAppSmallIcon);
    if (gAppLargeIcon && gAppLargeIcon != gAppSmallIcon) DestroyIcon(gAppLargeIcon);
    gAppSmallIcon = nullptr;
    gAppLargeIcon = nullptr;
}

void AddTrayIcon(HWND window) {
    gTrayIcon = {};
    gTrayIcon.cbSize = sizeof(gTrayIcon);
    gTrayIcon.hWnd = window;
    gTrayIcon.uID = kTrayIconId;
    gTrayIcon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    gTrayIcon.uCallbackMessage = kTrayMessage;
    gTrayIcon.hIcon = gAppSmallIcon ? gAppSmallIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(gTrayIcon.szTip, L"LumenWall - lightweight desktop wallpaper");
    Shell_NotifyIconW(NIM_ADD, &gTrayIcon);
}

void RemoveTrayIcon() {
    if (gTrayIcon.hWnd) Shell_NotifyIconW(NIM_DELETE, &gTrayIcon);
    gTrayIcon = {};
}

void SetFitMode(FitMode mode) {
    gFitMode = mode;
    SaveFitModeSetting(mode);
    gWallpaper.SetFitMode(mode);
    if (gFillButton) InvalidateRect(gFillButton, nullptr, TRUE);
    if (gFitButton) InvalidateRect(gFitButton, nullptr, TRUE);
    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
}

LRESULT CALLBACK MainWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE: {
        gButtonFont = MakeFont(10, FW_SEMIBOLD);
        gTitleFont = MakeFont(18, FW_BOLD);
        gHeadingFont = MakeFont(17, FW_SEMIBOLD);
        gBodyFont = MakeFont(11, FW_NORMAL);
        gSmallFont = MakeFont(9, FW_SEMIBOLD);
        gCardTitleFont = MakeFont(10, FW_SEMIBOLD);
        if (gBrandingLogo) {
            DeleteObject(gBrandingLogo);
            gBrandingLogo = nullptr;
        }
        gBrandingLogo = LoadBitmapFromResourceWIC(
            gInstance, IDR_LOGO_DARK, gBrandingLogoWidth, gBrandingLogoHeight);

        auto makeButton = [&](const wchar_t* text, UINT id) -> HWND {
            HWND control = CreateWindowExW(0, L"BUTTON", text,
                WS_CHILD | WS_TABSTOP | BS_OWNERDRAW,
                0, 0, 10, 10, window,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                GetModuleHandleW(nullptr), nullptr);
            if (control && gButtonFont) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(gButtonFont), TRUE);
            }
            return control;
        };

        gChooseButton = makeButton(L"Choose wallpaper", kButtonChooseImage);
        gLibraryButton = makeButton(L"Open library", kButtonOpenLibrary);
        gSettingsButton = makeButton(L"Open settings folder", kButtonOpenSettings);
        gFillButton = makeButton(L"Fill (crop)", kButtonFill);
        gFitButton = makeButton(L"Fit (black bars)", kButtonFit);
        gStartupButton = makeButton(L"Launch with Windows: Off", kButtonStartup);
        gLibraryFolderButton = makeButton(L"Open library folder", kButtonOpenLibraryFolder);
        LayoutControls(window);
        return 0;
    }

    case WM_SIZE: {
        LayoutControls(window);
        RECT client{};
        GetClientRect(window, &client);
        if (gCurrentView == View::Library) UpdateLibraryScrollLimit(client);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
        limits->ptMinTrackSize.x = 980;
        limits->ptMinTrackSize.y = 700;
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kButtonChooseImage:
        case kCommandChooseImage:
            ChooseAndApplyMedia();
            return 0;
        case kButtonOpenLibrary:
            SetView(View::Library);
            return 0;
        case kButtonOpenSettings:
        case kCommandOpenSettings:
            OpenSettingsFolder();
            return 0;
        case kButtonOpenLibraryFolder:
            OpenLibraryFolder();
            return 0;
        case kButtonFill:
            SetFitMode(FitMode::Fill);
            return 0;
        case kButtonFit:
            SetFitMode(FitMode::Fit);
            return 0;
        case kButtonStartup: {
            const bool next = !gStartupEnabled;
            if (SetStartupEnabled(next)) {
                gStartupEnabled = next;
                if (gStartupButton) InvalidateRect(gStartupButton, nullptr, TRUE);
            } else {
                ShowError(L"LumenWall could not update the Windows startup setting.");
            }
            return 0;
        }
        default:
            break;
        }
        break;

    case WM_LBUTTONUP: {
        const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        const int nav = HitSidebarNav(point);
        if (nav >= 0) {
            SetView(static_cast<View>(nav));
            return 0;
        }
        if (gCurrentView == View::Library) {
            RECT client{};
            GetClientRect(window, &client);
            const int itemIndex = HitLibraryTile(client, point);
            if (itemIndex >= 0 && itemIndex < static_cast<int>(gLibrary.size())) {
                ApplyMedia(gLibrary[static_cast<size_t>(itemIndex)].path);
            }
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        if (gCurrentView != View::Library) return 0;
        RECT client{};
        GetClientRect(window, &client);
        UpdateLibraryScrollLimit(client);
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        const int steps = delta == 0 ? 0 : (delta > 0 ? 1 : -1);
        gLibraryScroll -= steps * 72;
        UpdateLibraryScrollLimit(client);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }

    case WM_DRAWITEM:
        DrawOwnerButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
        return TRUE;

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        if (gCurrentView == View::Library) UpdateLibraryScrollLimit(client);
        DrawMainWindow(dc, client);
        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_CLOSE:
        ShowWindow(window, SW_HIDE);
        return 0;

    case WM_DESTROY:
        gChooseButton = nullptr;
        gLibraryButton = nullptr;
        gSettingsButton = nullptr;
        gFillButton = nullptr;
        gFitButton = nullptr;
        gStartupButton = nullptr;
        gLibraryFolderButton = nullptr;
        if (gButtonFont) DeleteObject(gButtonFont);
        if (gTitleFont) DeleteObject(gTitleFont);
        if (gHeadingFont) DeleteObject(gHeadingFont);
        if (gBodyFont) DeleteObject(gBodyFont);
        if (gSmallFont) DeleteObject(gSmallFont);
        if (gCardTitleFont) DeleteObject(gCardTitleFont);
        gButtonFont = nullptr;
        gTitleFont = gHeadingFont = gBodyFont = gSmallFont = gCardTitleFont = nullptr;
        if (gPreviewBitmap) DeleteObject(gPreviewBitmap);
        gPreviewBitmap = nullptr;
        if (gBrandingLogo) DeleteObject(gBrandingLogo);
        gBrandingLogo = nullptr;
        gBrandingLogoWidth = gBrandingLogoHeight = 0;
        ClearLibraryThumbnails(gLibrary);
        gMainWindow = nullptr;
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND CreateMainWindow(HINSTANCE instance) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = MainWindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = gAppLargeIcon ? gAppLargeIcon : LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hIconSm = gAppSmallIcon ? gAppSmallIcon : windowClass.hIcon;
    windowClass.lpszClassName = kMainWindowClass;

    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }

    RECT bounds{ 0, 0, 1120, 780 };
    AdjustWindowRect(&bounds, WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX, FALSE);
    HWND window = CreateWindowExW(
        WS_EX_APPWINDOW,
        kMainWindowClass,
        L"LumenWall",
        WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT,
        bounds.right - bounds.left,
        bounds.bottom - bounds.top,
        nullptr, nullptr, instance, nullptr);
    if (window) {
        const BOOL darkTitleBar = TRUE;
        DwmSetWindowAttribute(window, 20, &darkTitleBar, sizeof(darkTitleBar));
        const DWORD roundedCorners = 2;
        DwmSetWindowAttribute(window, 33, &roundedCorners, sizeof(roundedCorners));
    }
    return window;
}

LRESULT CALLBACK ControlWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (gTaskbarCreatedMessage != 0 && message == gTaskbarCreatedMessage) {
        AddTrayIcon(window);
        return 0;
    }

    switch (message) {
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kCommandOpen:
            ShowMainWindow();
            return 0;
        case kCommandChooseImage:
            ShowMainWindow();
            ChooseAndApplyMedia();
            return 0;
        case kCommandOpenLibrary:
            ShowMainWindow();
            SetView(View::Library);
            return 0;
        case kCommandOpenSettings:
            OpenSettingsFolder();
            return 0;
        case kCommandExit:
            DestroyWindow(window);
            return 0;
        default:
            break;
        }
        break;

    case WM_TIMER:
        if (wParam == kWatchdogTimer) {
            if (!gWallpaper.IsAttached()) {
                const ULONGLONG now = GetTickCount64();
                if (now - gLastAttachAttempt >= 1500) {
                    gLastAttachAttempt = now;
                    std::wstring ignored;
                    if (TryAttachWallpaper(&ignored)) {
                        if (gPaused) {
                            gPaused = false;
                            gWallpaper.SetPaused(false);
                        }
                        if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
                    }
                }
                if (gPaused) {
                    gPaused = false;
                    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
                }
            } else {
                const bool shouldPause = gWallpaper.IsVideo() && IsForegroundFullscreenApp();
                if (shouldPause != gPaused) {
                    gPaused = shouldPause;
                    gWallpaper.SetPaused(shouldPause);
                    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
                }
            }
        }
        return 0;

    case WM_DISPLAYCHANGE:
        gWallpaper.SyncBounds();
        if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
        return 0;

    case kTrayMessage:
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
            ShowTrayMenu(window);
            return 0;
        }
        if (lParam == WM_LBUTTONDBLCLK) {
            ShowMainWindow();
            return 0;
        }
        break;

    case WM_DESTROY:
        KillTimer(window, kWatchdogTimer);
        RemoveTrayIcon();
        if (gMainWindow && IsWindow(gMainWindow)) DestroyWindow(gMainWindow);
        gWallpaper.Destroy();
        ClearLibraryThumbnails(gLibrary);
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND CreateControlWindow(HINSTANCE instance) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = ControlWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kControlWindowClass;
    windowClass.hIcon = gAppLargeIcon ? gAppLargeIcon : LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hIconSm = gAppSmallIcon ? gAppSmallIcon : windowClass.hIcon;

    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }

    return CreateWindowExW(WS_EX_TOOLWINDOW,
        kControlWindowClass, L"LumenWall control", WS_POPUP,
        0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
}

std::wstring GetCommandLineWallpaper() {
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (!arguments) return L"";

    std::wstring result;
    if (argumentCount > 1) result = arguments[1];
    LocalFree(arguments);
    return result;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    gInstance = instance;

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) {
        MessageBoxW(nullptr, L"Could not initialize COM.", L"LumenWall", MB_OK | MB_ICONERROR);
        return 1;
    }

    const bool mediaFoundationStarted = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_FULL));
    const bool highResolutionTimer = timeBeginPeriod(1) == TIMERR_NOERROR;

    gSettingsFile = GetSettingsFilePath();
    gFitMode = ReadFitModeSetting();
    gStartupEnabled = IsStartupEnabled();
    gTaskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");

    gAppLargeIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_LUMENWALL),
        IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    gAppSmallIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_LUMENWALL),
        IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR | LR_DEFAULTSIZE));

    gControlWindow = CreateControlWindow(instance);
    if (!gControlWindow) {
        MessageBoxW(nullptr, L"Could not create the LumenWall control window.", L"LumenWall", MB_OK | MB_ICONERROR);
        DestroyAppIcons();
        if (highResolutionTimer) timeEndPeriod(1);
        if (mediaFoundationStarted) MFShutdown();
        if (SUCCEEDED(comResult)) CoUninitialize();
        return 1;
    }

    gMainWindow = CreateMainWindow(instance);
    if (!gMainWindow) {
        ShowError(L"Could not create the LumenWall control panel window.");
        DestroyWindow(gControlWindow);
        DestroyAppIcons();
        if (highResolutionTimer) timeEndPeriod(1);
        if (mediaFoundationStarted) MFShutdown();
        if (SUCCEEDED(comResult)) CoUninitialize();
        return 1;
    }

    RefreshLibrary(gLibrary);

    gLastAttachAttempt = GetTickCount64();
    std::wstring attachError;
    if (!TryAttachWallpaper(&attachError) && !attachError.empty()) {
        if (attachError.rfind(L"Waiting", 0) != 0) {
            ShowError(attachError);
        }
    }

    AddTrayIcon(gControlWindow);
    SetTimer(gControlWindow, kWatchdogTimer, kWatchdogIntervalMs, nullptr);

    std::wstring requestedPath = GetCommandLineWallpaper();
    if (requestedPath.empty()) requestedPath = ReadSetting(L"Wallpaper", L"LastImage");
    if (!requestedPath.empty() && GetFileAttributesW(requestedPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ApplyMedia(requestedPath);
    }

    ShowMainWindow();

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (IsWindow(gControlWindow)) DestroyWindow(gControlWindow);
    DestroyAppIcons();
    if (highResolutionTimer) timeEndPeriod(1);
    if (mediaFoundationStarted) MFShutdown();
    if (SUCCEEDED(comResult)) CoUninitialize();
    return static_cast<int>(message.wParam);
}
