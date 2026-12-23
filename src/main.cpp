#include "WallpaperHost.h"
#include "WorkerW.h"

#include <Windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <array>
#include <string>

namespace {
constexpr wchar_t kControlWindowClass[] = L"LumenWallControlWindow";
constexpr wchar_t kMainWindowClass[] = L"LumenWallMainWindow";
constexpr UINT kTrayMessage = WM_APP + 10;
constexpr UINT kCommandOpen = 1000;
constexpr UINT kCommandChooseImage = 1001;
constexpr UINT kCommandOpenSettings = 1002;
constexpr UINT kCommandExit = 1003;
constexpr UINT kButtonChooseImage = 2001;
constexpr UINT kButtonOpenSettings = 2002;
constexpr UINT kTrayIconId = 1;

constexpr COLORREF kWindowBackground = RGB(18, 20, 25);
constexpr COLORREF kSidebarBackground = RGB(22, 25, 31);
constexpr COLORREF kCardBackground = RGB(29, 33, 41);
constexpr COLORREF kCardBorder = RGB(48, 54, 65);
constexpr COLORREF kTextPrimary = RGB(238, 241, 247);
constexpr COLORREF kTextSecondary = RGB(151, 160, 175);
constexpr COLORREF kAccent = RGB(91, 151, 255);
constexpr COLORREF kButtonSecondary = RGB(48, 55, 67);

HWND gControlWindow = nullptr;
HWND gMainWindow = nullptr;
HWND gChooseButton = nullptr;
HWND gSettingsButton = nullptr;
WallpaperHost gWallpaper;
NOTIFYICONDATAW gTrayIcon{};
std::wstring gSettingsFile;
std::wstring gCurrentWallpaper;
HBITMAP gPreviewBitmap = nullptr;
HFONT gButtonFont = nullptr;
HFONT gTitleFont = nullptr;
HFONT gHeadingFont = nullptr;
HFONT gBodyFont = nullptr;
HFONT gSmallFont = nullptr;
HFONT gCardTitleFont = nullptr;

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

std::wstring ReadLastImagePath() {
    if (gSettingsFile.empty()) return L"";
    std::array<wchar_t, 32768> path{};
    GetPrivateProfileStringW(L"Wallpaper", L"LastImage", L"", path.data(),
        static_cast<DWORD>(path.size()), gSettingsFile.c_str());
    return path.data();
}

void SaveLastImagePath(const std::wstring& path) {
    if (!gSettingsFile.empty()) {
        WritePrivateProfileStringW(L"Wallpaper", L"LastImage", path.c_str(), gSettingsFile.c_str());
    }
}

std::wstring ChooseImageFile(HWND owner) {
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter =
        L"Supported images\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff\0"
        L"All files\0*.*\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Choose a wallpaper image";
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

    IShellItemImageFactory* imageFactory = nullptr;
    const HRESULT createResult = SHCreateItemFromParsingName(
        path.c_str(), nullptr, IID_PPV_ARGS(&imageFactory));
    if (SUCCEEDED(createResult) && imageFactory) {
        const SIZE thumbnailSize{ 360, 220 };
        HRESULT imageResult = imageFactory->GetImage(thumbnailSize,
            SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT, &gPreviewBitmap);
        if (FAILED(imageResult)) {
            imageFactory->GetImage(thumbnailSize,
                SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &gPreviewBitmap);
        }
        imageFactory->Release();
    }
}

bool ApplyImage(const std::wstring& path) {
    if (path.empty()) return false;

    std::wstring error;
    if (!gWallpaper.LoadImage(path, error)) {
        ShowError(error);
        return false;
    }

    gCurrentWallpaper = path;
    SaveLastImagePath(path);
    UpdatePreviewBitmap(path);
    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
    return true;
}

void ChooseAndApplyImage() {
    const std::wstring selected = ChooseImageFile(gMainWindow ? gMainWindow : gControlWindow);
    if (!selected.empty()) ApplyImage(selected);
}

void OpenSettingsFolder() {
    const std::wstring directory = GetSettingsDirectory();
    if (!directory.empty()) {
        ShellExecuteW(gMainWindow, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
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
    DrawTextW(dc, text, -1, &rect, format);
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

void DrawPreview(HDC dc, const RECT& rect) {
    DrawRoundedPanel(dc, rect, RGB(15, 17, 22), kCardBorder, 10);
    const int inset = 8;
    RECT inner{ rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset };

    if (!gPreviewBitmap) {
        DrawTextLine(dc, L"NO PREVIEW", inner, gCardTitleFont, kTextSecondary,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    BITMAP bitmap{};
    if (GetObjectW(gPreviewBitmap, sizeof(bitmap), &bitmap) != sizeof(bitmap)) return;

    HDC memoryDc = CreateCompatibleDC(dc);
    if (!memoryDc) return;
    HGDIOBJ oldBitmap = SelectObject(memoryDc, gPreviewBitmap);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(dc, inner.left, inner.top, inner.right - inner.left,
        inner.bottom - inner.top, memoryDc, 0, 0, bitmap.bmWidth, bitmap.bmHeight, SRCCOPY);
    SelectObject(memoryDc, oldBitmap);
    DeleteDC(memoryDc);
}

void LayoutControls(HWND window) {
    if (!gChooseButton || !gSettingsButton) return;
    RECT client{};
    GetClientRect(window, &client);
    const int width = client.right - client.left;
    const int contentLeft = 252;
    const int chooseY = 328;
    MoveWindow(gChooseButton, contentLeft + 30, chooseY, 178, 42, TRUE);
    MoveWindow(gSettingsButton, contentLeft + 220, chooseY, 174, 42, TRUE);
    (void)width;
}

void DrawMainWindow(HDC dc, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    RECT background{ 0, 0, width, height };
    HBRUSH backgroundBrush = CreateSolidBrush(kWindowBackground);
    FillRect(dc, &background, backgroundBrush);
    DeleteObject(backgroundBrush);

    RECT sidebar{ 0, 0, 220, height };
    HBRUSH sidebarBrush = CreateSolidBrush(kSidebarBackground);
    FillRect(dc, &sidebar, sidebarBrush);
    DeleteObject(sidebarBrush);

    RECT logoRect{ 27, 27, 55, 55 };
    DrawRoundedPanel(dc, logoRect, kAccent, kAccent, 9);
    DrawTextLine(dc, L"L", logoRect, gTitleFont, RGB(255, 255, 255),
        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    DrawTextLine(dc, L"LumenWall", RECT{ 66, 23, 195, 56 }, gTitleFont, kTextPrimary);
    DrawTextLine(dc, L"LIGHTWEIGHT WALLPAPER", RECT{ 28, 62, 198, 84 }, gSmallFont, kTextSecondary);

    RECT navRect{ 16, 128, 204, 170 };
    DrawRoundedPanel(dc, navRect, RGB(36, 43, 55), RGB(36, 43, 55), 9);
    DrawTextLine(dc, L"OVERVIEW", RECT{ 32, 128, 188, 170 }, gSmallFont, RGB(220, 231, 250));

    DrawTextLine(dc, L"BUILT FOR WINDOWS", RECT{ 28, height - 118, 195, height - 98 },
        gSmallFont, kTextSecondary);
    DrawTextLine(dc, L"Phase 1  /  Still images", RECT{ 28, height - 91, 195, height - 69 },
        gBodyFont, kTextPrimary);
    DrawTextLine(dc, L"Direct3D 11 renderer", RECT{ 28, height - 63, 195, height - 43 },
        gBodyFont, kTextSecondary);

    DrawTextLine(dc, L"Your desktop, your scene.", RECT{ 252, 30, width - 30, 68 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"A quiet, native wallpaper engine designed to stay out of your way.",
        RECT{ 252, 69, width - 30, 96 }, gBodyFont, kTextSecondary);

    RECT hero{ 252, 122, width - 28, 376 };
    DrawRoundedPanel(dc, hero, kCardBackground, kCardBorder, 16);

    DrawTextLine(dc, L"CURRENT WALLPAPER", RECT{ 282, 148, 560, 174 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Desktop surface", RECT{ 282, 184, 610, 218 },
        gBodyFont, kTextSecondary);

    const std::wstring name = gCurrentWallpaper.empty()
        ? std::wstring(L"No wallpaper selected")
        : FileNameFromPath(gCurrentWallpaper);
    DrawTextLine(dc, name, RECT{ 282, 216, 620, 258 }, gHeadingFont, kTextPrimary);
    const std::wstring path = gCurrentWallpaper.empty()
        ? std::wstring(L"Choose an image to get started.")
        : gCurrentWallpaper;
    DrawTextLine(dc, path, RECT{ 282, 260, 620, 287 }, gBodyFont, kTextSecondary);

    RECT activePill{ 282, 292, 512, 316 };
    DrawRoundedPanel(dc, activePill,
        gCurrentWallpaper.empty() ? RGB(62, 55, 42) : RGB(31, 65, 51),
        gCurrentWallpaper.empty() ? RGB(90, 76, 52) : RGB(42, 91, 68), 12);
    DrawTextLine(dc, gCurrentWallpaper.empty() ? L"WAITING FOR WALLPAPER" : L"DESKTOP WALLPAPER ACTIVE",
        activePill, gSmallFont,
        gCurrentWallpaper.empty() ? RGB(238, 198, 122) : RGB(145, 230, 177),
        DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT previewRect{ width - 270, 150, width - 50, 290 };
    DrawPreview(dc, previewRect);

    const int cardTop = 408;
    const int gap = 16;
    const int cardWidth = (width - 252 - 28 - gap) / 2;
    RECT renderCard{ 252, cardTop, 252 + cardWidth, cardTop + 140 };
    RECT efficiencyCard{ 252 + cardWidth + gap, cardTop, width - 28, cardTop + 140 };
    DrawRoundedPanel(dc, renderCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, efficiencyCard, kCardBackground, kCardBorder, 14);

    DrawTextLine(dc, L"RENDERER", RECT{ renderCard.left + 22, cardTop + 18, renderCard.right - 16, cardTop + 43 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Direct3D 11", RECT{ renderCard.left + 22, cardTop + 48, renderCard.right - 16, cardTop + 78 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Native Windows graphics pipeline", RECT{ renderCard.left + 22, cardTop + 84, renderCard.right - 16, cardTop + 112 },
        gBodyFont, kTextSecondary);

    DrawTextLine(dc, L"POWER BEHAVIOR", RECT{ efficiencyCard.left + 22, cardTop + 18, efficiencyCard.right - 16, cardTop + 43 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Event-driven rendering", RECT{ efficiencyCard.left + 22, cardTop + 48, efficiencyCard.right - 16, cardTop + 78 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Static images do not run a continuous frame loop.",
        RECT{ efficiencyCard.left + 22, cardTop + 84, efficiencyCard.right - 16, cardTop + 112 },
        gBodyFont, kTextSecondary);

    DrawTextLine(dc, L"LUMENWALL 0.2.0  •  PHASE 1", RECT{ 252, height - 32, width - 28, height - 12 },
        gSmallFont, RGB(111, 120, 135));

}

void DrawOwnerButton(const DRAWITEMSTRUCT* item) {
    if (!item || item->CtlType != ODT_BUTTON) return;
    const bool primary = item->CtlID == kButtonChooseImage;
    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    const bool focused = (item->itemState & ODS_FOCUS) != 0;
    const COLORREF fill = primary
        ? (pressed ? RGB(64, 119, 213) : kAccent)
        : (pressed ? RGB(39, 46, 57) : kButtonSecondary);

    HBRUSH backdrop = CreateSolidBrush(kCardBackground);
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
    DrawTextW(item->hDC, primary ? L"Choose wallpaper" : L"Open settings folder",
        -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (oldFont) SelectObject(item->hDC, oldFont);
    if (focused) {
        RECT focusRect = item->rcItem;
        InflateRect(&focusRect, -5, -5);
        DrawFocusRect(item->hDC, &focusRect);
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

void AddTrayIcon(HWND window) {
    gTrayIcon = {};
    gTrayIcon.cbSize = sizeof(gTrayIcon);
    gTrayIcon.hWnd = window;
    gTrayIcon.uID = kTrayIconId;
    gTrayIcon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    gTrayIcon.uCallbackMessage = kTrayMessage;
    gTrayIcon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(gTrayIcon.szTip, L"LumenWall - lightweight desktop wallpaper");
    Shell_NotifyIconW(NIM_ADD, &gTrayIcon);
}

void RemoveTrayIcon() {
    if (gTrayIcon.hWnd) Shell_NotifyIconW(NIM_DELETE, &gTrayIcon);
    gTrayIcon = {};
}

LRESULT CALLBACK MainWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        gButtonFont = MakeFont(10, FW_SEMIBOLD);
        gTitleFont = MakeFont(18, FW_BOLD);
        gHeadingFont = MakeFont(17, FW_SEMIBOLD);
        gBodyFont = MakeFont(11, FW_NORMAL);
        gSmallFont = MakeFont(9, FW_SEMIBOLD);
        gCardTitleFont = MakeFont(10, FW_SEMIBOLD);
        gChooseButton = CreateWindowExW(0, L"BUTTON", L"Choose wallpaper",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            282, 315, 178, 42, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kButtonChooseImage)),
            GetModuleHandleW(nullptr), nullptr);
        gSettingsButton = CreateWindowExW(0, L"BUTTON", L"Open settings folder",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            472, 315, 174, 42, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kButtonOpenSettings)),
            GetModuleHandleW(nullptr), nullptr);
        if (gChooseButton && gButtonFont) SendMessageW(gChooseButton, WM_SETFONT, reinterpret_cast<WPARAM>(gButtonFont), TRUE);
        if (gSettingsButton && gButtonFont) SendMessageW(gSettingsButton, WM_SETFONT, reinterpret_cast<WPARAM>(gButtonFont), TRUE);
        return 0;

    case WM_SIZE:
        LayoutControls(window);
        InvalidateRect(window, nullptr, FALSE);
        return 0;

    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
        limits->ptMinTrackSize.x = 900;
        limits->ptMinTrackSize.y = 620;
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kButtonChooseImage:
        case kCommandChooseImage:
            ChooseAndApplyImage();
            return 0;
        case kButtonOpenSettings:
        case kCommandOpenSettings:
            OpenSettingsFolder();
            return 0;
        }
        break;

    case WM_DRAWITEM:
        DrawOwnerButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
        return TRUE;

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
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
        gSettingsButton = nullptr;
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
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hIconSm = windowClass.hIcon;
    windowClass.lpszClassName = kMainWindowClass;

    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }

    RECT bounds{ 0, 0, 1000, 700 };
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
    return window;
}

LRESULT CALLBACK ControlWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kCommandOpen:
            ShowMainWindow();
            return 0;
        case kCommandChooseImage:
            ShowMainWindow();
            ChooseAndApplyImage();
            return 0;
        case kCommandOpenSettings:
            OpenSettingsFolder();
            return 0;
        case kCommandExit:
            DestroyWindow(window);
            return 0;
        }
        break;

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
        RemoveTrayIcon();
        if (gMainWindow && IsWindow(gMainWindow)) DestroyWindow(gMainWindow);
        gWallpaper.Destroy();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND CreateControlWindow(HINSTANCE instance) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = ControlWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kControlWindowClass;
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);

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
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) {
        MessageBoxW(nullptr, L"Could not initialize COM.", L"LumenWall", MB_OK | MB_ICONERROR);
        return 1;
    }

    gSettingsFile = GetSettingsFilePath();
    gControlWindow = CreateControlWindow(instance);
    if (!gControlWindow) {
        MessageBoxW(nullptr, L"Could not create the LumenWall control window.", L"LumenWall", MB_OK | MB_ICONERROR);
        if (SUCCEEDED(comResult)) CoUninitialize();
        return 1;
    }

    gMainWindow = CreateMainWindow(instance);
    if (!gMainWindow) {
        ShowError(L"Could not create the LumenWall settings window.");
        DestroyWindow(gControlWindow);
        if (SUCCEEDED(comResult)) CoUninitialize();
        return 1;
    }

    HWND workerW = FindDesktopWorkerW();
    if (!workerW) {
        ShowError(
            L"LumenWall could not find the Windows desktop wallpaper surface (WorkerW).\n\n"
            L"This build uses an Explorer shell integration technique that can vary between Windows builds.\n"
            L"Try restarting Windows Explorer, then launch LumenWall again.");
        DestroyWindow(gControlWindow);
        if (SUCCEEDED(comResult)) CoUninitialize();
        return 1;
    }

    std::wstring error;
    if (!gWallpaper.Create(instance, workerW, error)) {
        ShowError(error);
        DestroyWindow(gControlWindow);
        if (SUCCEEDED(comResult)) CoUninitialize();
        return 1;
    }

    AddTrayIcon(gControlWindow);

    std::wstring requestedPath = GetCommandLineWallpaper();
    if (requestedPath.empty()) requestedPath = ReadLastImagePath();
    if (!requestedPath.empty() && GetFileAttributesW(requestedPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ApplyImage(requestedPath);
    }

    ShowMainWindow();

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (IsWindow(gControlWindow)) DestroyWindow(gControlWindow);
    if (SUCCEEDED(comResult)) CoUninitialize();
    return static_cast<int>(message.wParam);
}
