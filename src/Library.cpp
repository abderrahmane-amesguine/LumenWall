#include "Library.h"

#include "MediaFile.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwchar>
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

std::wstring TrimWhitespace(const std::wstring& value) {
    size_t start = 0;
    while (start < value.size() && (value[start] == L' ' || value[start] == L'\t' ||
        value[start] == L'\r' || value[start] == L'\n')) {
        ++start;
    }
    size_t end = value.size();
    while (end > start && (value[end - 1] == L' ' || value[end - 1] == L'\t' ||
        value[end - 1] == L'\r' || value[end - 1] == L'\n')) {
        --end;
    }
    return value.substr(start, end - start);
}

std::wstring WindowsErrorMessage(DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<wchar_t*>(&buffer),
        0,
        nullptr);
    std::wstring message;
    if (length > 0 && buffer) {
        message.assign(buffer, length);
        while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n' ||
            message.back() == L' ' || message.back() == L'.')) {
            message.pop_back();
        }
    }
    if (buffer) LocalFree(buffer);
    if (message.empty()) {
        message = L"Windows error " + std::to_wstring(code);
    }
    return message;
}

void SplitFileName(const std::wstring& fileName, std::wstring& stem, std::wstring& extension) {
    const size_t dot = fileName.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0) {
        stem = fileName;
        extension.clear();
    } else {
        stem = fileName.substr(0, dot);
        extension = fileName.substr(dot);
    }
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

bool IsValidLibraryNameInput(const std::wstring& input, std::wstring& errorMessage) {
    const std::wstring name = TrimWhitespace(input);
    if (name.empty()) {
        errorMessage = L"Enter a name for the wallpaper.";
        return false;
    }
    if (name == L"." || name == L"..") {
        errorMessage = L"That name is not valid for a wallpaper.";
        return false;
    }
    for (const wchar_t ch : name) {
        if (ch < 32 || wcschr(L"<>:\"/\\|?*", ch) != nullptr) {
            errorMessage = L"A name cannot contain any of these characters: < > : \" / \\ | ? *";
            return false;
        }
    }
    if (name.back() == L'.' || name.back() == L' ') {
        errorMessage = L"A name cannot end with a dot or a space.";
        return false;
    }
    return true;
}

bool DeleteLibraryItem(const std::wstring& path, std::wstring& errorMessage) {
    if (!IsPathInsideLibrary(path)) {
        errorMessage = L"That file is not inside the LumenWall library.";
        return false;
    }

    if (!DeleteFileW(path.c_str())) {
        DWORD error = GetLastError();
        if (error == ERROR_ACCESS_DENIED) {
            const DWORD attributes = GetFileAttributesW(path.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
                SetFileAttributesW(path.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
                if (DeleteFileW(path.c_str())) return true;
                error = GetLastError();
            }
        }
        errorMessage = L"Windows could not delete this wallpaper.\n\n" + WindowsErrorMessage(error);
        return false;
    }
    return true;
}

bool RenameLibraryItem(const std::wstring& path, const std::wstring& newName,
    std::wstring& newPath, std::wstring& errorMessage) {
    if (!IsPathInsideLibrary(path)) {
        errorMessage = L"That file is not inside the LumenWall library.";
        return false;
    }

    const size_t separator = path.find_last_of(L"\\/");
    const std::wstring directory = separator == std::wstring::npos ? L"" : path.substr(0, separator);
    const std::wstring fileName = separator == std::wstring::npos ? path : path.substr(separator + 1);
    std::wstring stem;
    std::wstring extension;
    SplitFileName(fileName, stem, extension);

    std::wstring input = TrimWhitespace(newName);
    // If the user typed the extension as well, keep a single copy of it.
    if (!extension.empty() && input.size() > extension.size()) {
        const std::wstring tail = input.substr(input.size() - extension.size());
        if (_wcsicmp(tail.c_str(), extension.c_str()) == 0) {
            input = TrimWhitespace(input.substr(0, input.size() - extension.size()));
        }
    }
    if (!IsValidLibraryNameInput(input, errorMessage)) return false;

    const std::wstring destination = directory + L"\\" + input + extension;
    if (destination == path) {
        newPath = path;
        return true;
    }
    if (_wcsicmp(destination.c_str(), path.c_str()) != 0 &&
        GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES) {
        errorMessage = L"A wallpaper named \"" + input + extension + L"\" already exists in the library.";
        return false;
    }

    if (!MoveFileExW(path.c_str(), destination.c_str(), 0)) {
        DWORD error = GetLastError();
        if (error == ERROR_ACCESS_DENIED) {
            const DWORD attributes = GetFileAttributesW(path.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
                SetFileAttributesW(path.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
                if (MoveFileExW(path.c_str(), destination.c_str(), 0)) {
                    newPath = destination;
                    return true;
                }
                error = GetLastError();
            }
        }
        errorMessage = L"Windows could not rename this wallpaper.\n\n" + WindowsErrorMessage(error);
        return false;
    }

    newPath = destination;
    return true;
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
