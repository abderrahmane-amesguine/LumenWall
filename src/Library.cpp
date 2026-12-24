#include "Library.h"

#include "MediaFile.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>

using Microsoft::WRL::ComPtr;

namespace {
std::wstring NormalizePath(const std::wstring& path) {
    wchar_t buffer[32768]{};
    const DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(buffer)), buffer, nullptr);
    if (length == 0 || length >= std::size(buffer)) return path;
    return std::wstring(buffer, length);
}

std::wstring LowerString(std::wstring value) {
    for (wchar_t& ch : value) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return value;
}
} // namespace

std::wstring GetLibraryDirectory() {
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData))) {
        return L"";
    }

    std::wstring base(localAppData);
    CoTaskMemFree(localAppData);
    base += L"\\LumenWall";
    CreateDirectoryW(base.c_str(), nullptr);
    std::wstring library = base + L"\\Library";
    CreateDirectoryW(library.c_str(), nullptr);
    return library;
}

bool IsPathInsideLibrary(const std::wstring& path) {
    const std::wstring directory = GetLibraryDirectory();
    if (directory.empty()) return false;
    const std::wstring normalizedDirectory = LowerString(NormalizePath(directory)) + L"\\";
    const std::wstring normalizedPath = LowerString(NormalizePath(path));
    return normalizedPath.rfind(normalizedDirectory, 0) == 0;
}

std::wstring ImportIntoLibrary(const std::wstring& sourcePath) {
    if (sourcePath.empty()) return L"";
    if (IsPathInsideLibrary(sourcePath)) return NormalizePath(sourcePath);

    const std::wstring directory = GetLibraryDirectory();
    if (directory.empty()) return L"";
    if (GetFileAttributesW(sourcePath.c_str()) == INVALID_FILE_ATTRIBUTES) return L"";

    const size_t separator = sourcePath.find_last_of(L"\\/");
    std::wstring fileName = separator == std::wstring::npos ? sourcePath : sourcePath.substr(separator + 1);
    if (fileName.empty()) return L"";

    const size_t dot = fileName.find_last_of(L'.');
    const std::wstring stem = dot == std::wstring::npos ? fileName : fileName.substr(0, dot);
    const std::wstring extension = dot == std::wstring::npos ? L"" : fileName.substr(dot);

    std::wstring destination = directory + L"\\" + fileName;
    for (int suffix = 2; GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES; ++suffix) {
        destination = directory + L"\\" + stem + L" (" + std::to_wstring(suffix) + L")" + extension;
        if (suffix > 9999) return L"";
    }

    if (!CopyFileW(sourcePath.c_str(), destination.c_str(), TRUE)) {
        return L"";
    }
    return destination;
}

HBITMAP CreateShellThumbnail(const std::wstring& path, int width, int height) {
    if (path.empty() || width <= 0 || height <= 0) return nullptr;

    ComPtr<IShellItemImageFactory> factory;
    const HRESULT createResult = SHCreateItemFromParsingName(
        path.c_str(), nullptr, IID_PPV_ARGS(&factory));
    if (FAILED(createResult) || !factory) return nullptr;

    const SIZE size{ width, height };
    HBITMAP bitmap = nullptr;
    HRESULT result = factory->GetImage(size, SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT, &bitmap);
    if (FAILED(result) || !bitmap) {
        bitmap = nullptr;
        result = factory->GetImage(size, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &bitmap);
    }
    if (FAILED(result) || !bitmap) return nullptr;
    return bitmap;
}

void ClearLibraryThumbnails(std::vector<LibraryItem>& items) {
    for (LibraryItem& item : items) {
        if (item.thumbnail) {
            DeleteObject(item.thumbnail);
            item.thumbnail = nullptr;
        }
    }
    items.clear();
}

void RefreshLibrary(std::vector<LibraryItem>& items) {
    std::vector<LibraryItem> previous = std::move(items);
    items.clear();

    const std::wstring directory = GetLibraryDirectory();
    if (!directory.empty()) {
        const std::wstring pattern = directory + L"\\*";
        WIN32_FIND_DATAW findData{};
        HANDLE findHandle = FindFirstFileW(pattern.c_str(), &findData);
        if (findHandle != INVALID_HANDLE_VALUE) {
            do {
                if ((findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
                const std::wstring path = directory + L"\\" + findData.cFileName;
                if (!IsSupportedMediaPath(path)) continue;

                LibraryItem item;
                item.path = path;
                item.name = findData.cFileName;
                item.isVideo = IsVideoFilePath(path);

                for (LibraryItem& old : previous) {
                    if (!old.thumbnail) continue;
                    if (_wcsicmp(old.path.c_str(), path.c_str()) == 0) {
                        item.thumbnail = old.thumbnail;
                        old.thumbnail = nullptr;
                        break;
                    }
                }
                if (!item.thumbnail) {
                    item.thumbnail = CreateShellThumbnail(path, 360, 220);
                }
                items.push_back(std::move(item));
            } while (FindNextFileW(findHandle, &findData));
            FindClose(findHandle);
        }
    }

    ClearLibraryThumbnails(previous);

    std::sort(items.begin(), items.end(), [](const LibraryItem& a, const LibraryItem& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
}
