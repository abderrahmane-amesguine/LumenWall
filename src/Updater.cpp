#include "Updater.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cwctype>
#include <string>
#include <vector>

namespace {
constexpr wchar_t kRepoOwner[] = L"abderrahmane-amesguine";
constexpr wchar_t kRepoName[] = L"LumenWall";

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return L"";
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return L"";
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

std::wstring WindowsErrorText(DWORD code) {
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

std::wstring StripVersionPrefix(const std::wstring& version) {
    if (!version.empty() && (version[0] == L'v' || version[0] == L'V')) {
        return version.substr(1);
    }
    return version;
}

struct HttpResponse {
    DWORD statusCode = 0;
    std::string body;
    std::wstring errorMessage;
};

bool CrackHttpsUrl(const std::wstring& url, std::wstring& host, INTERNET_PORT& port, std::wstring& pathAndQuery) {
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts)) {
        return false;
    }
    if (parts.nScheme != INTERNET_SCHEME_HTTPS) return false;
    host.assign(parts.lpszHostName, parts.dwHostNameLength);
    port = parts.nPort;
    pathAndQuery.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.lpszExtraInfo && parts.dwExtraInfoLength > 0) {
        pathAndQuery.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    }
    if (pathAndQuery.empty()) pathAndQuery = L"/";
    return true;
}

HttpResponse WinHttpGetBytes(const std::wstring& url, const std::wstring& acceptHeader,
    const std::wstring& userAgent, HANDLE outputFile, DWORD maxMemoryBytes) {
    HttpResponse response;
    std::wstring host;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    std::wstring pathAndQuery;
    if (!CrackHttpsUrl(url, host, port, pathAndQuery)) {
        response.errorMessage = L"Invalid HTTPS URL.";
        return response;
    }

    HINTERNET session = WinHttpOpen(userAgent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        response.errorMessage = L"WinHttpOpen failed: " + WindowsErrorText(GetLastError());
        return response;
    }

    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    HINTERNET connection = WinHttpConnect(session, host.c_str(), port, 0);
    if (!connection) {
        response.errorMessage = L"Could not connect to server: " + WindowsErrorText(GetLastError());
        WinHttpCloseHandle(session);
        return response;
    }

    HINTERNET request = WinHttpOpenRequest(connection, L"GET", pathAndQuery.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) {
        response.errorMessage = L"WinHttpOpenRequest failed: " + WindowsErrorText(GetLastError());
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return response;
    }

    WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    if (!acceptHeader.empty()) {
        const std::wstring header = L"Accept: " + acceptHeader + L"\r\n";
        WinHttpAddRequestHeaders(request, header.c_str(), static_cast<DWORD>(header.size()),
            WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        response.errorMessage = L"Network request failed: " + WindowsErrorText(GetLastError());
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return response;
    }

    DWORD statusSize = sizeof(response.statusCode);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &response.statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

    std::array<char, 32768> buffer{};
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) {
            response.errorMessage = L"Failed while reading server response: " + WindowsErrorText(GetLastError());
            break;
        }
        if (available == 0) break;

        while (available > 0) {
            const DWORD chunk = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
            DWORD read = 0;
            if (!WinHttpReadData(request, buffer.data(), chunk, &read)) {
                response.errorMessage = L"Failed while downloading data: " + WindowsErrorText(GetLastError());
                available = 0;
                break;
            }
            if (read == 0) {
                available = 0;
                break;
            }
            if (outputFile != INVALID_HANDLE_VALUE && response.statusCode >= 200 && response.statusCode < 300) {
                DWORD written = 0;
                if (!WriteFile(outputFile, buffer.data(), read, &written, nullptr) || written != read) {
                    response.errorMessage = L"Could not write downloaded file: " + WindowsErrorText(GetLastError());
                    available = 0;
                    break;
                }
            } else {
                if (response.body.size() + read <= maxMemoryBytes) {
                    response.body.append(buffer.data(), read);
                }
            }
            available -= read;
        }
        if (!response.errorMessage.empty()) break;
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return response;
}

bool ParseJsonStringAt(const std::string& json, size_t& pos, std::string& out) {
    out.clear();
    if (pos >= json.size() || json[pos] != '"') return false;
    ++pos;
    while (pos < json.size()) {
        const char ch = json[pos++];
        if (ch == '"') return true;
        if (ch == '\\') {
            if (pos >= json.size()) return false;
            const char esc = json[pos++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u':
                if (pos + 4 <= json.size()) {
                    pos += 4;
                    out.push_back('?');
                }
                break;
            default:
                out.push_back(esc);
                break;
            }
        } else {
            out.push_back(ch);
        }
    }
    return false;
}

size_t SkipWhitespace(const std::string& json, size_t pos) {
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' ||
        json[pos] == '\r' || json[pos] == '\n')) {
        ++pos;
    }
    return pos;
}

// Extracts top-level or object-local string property values by scanning JSON string tokens.
bool FindJsonStringProperty(const std::string& json, size_t startPos, size_t endPos,
    const char* key, std::string& value, size_t* nextPos = nullptr) {
    const std::string targetKey(key);
    size_t pos = startPos;
    while (pos < endPos) {
        if (json[pos] == '"') {
            std::string parsedKey;
            if (!ParseJsonStringAt(json, pos, parsedKey)) return false;
            size_t afterKey = SkipWhitespace(json, pos);
            if (afterKey < endPos && json[afterKey] == ':') {
                size_t valPos = SkipWhitespace(json, afterKey + 1);
                if (parsedKey == targetKey && valPos < endPos && json[valPos] == '"') {
                    const bool ok = ParseJsonStringAt(json, valPos, value);
                    if (nextPos) *nextPos = valPos;
                    return ok;
                }
            }
        } else {
            ++pos;
        }
    }
    return false;
}

void ParseReleaseAssets(const std::string& json, UpdateInfo& info) {
    const size_t assetsKey = json.find("\"assets\"");
    if (assetsKey == std::string::npos) return;
    size_t arrayStart = json.find('[', assetsKey);
    if (arrayStart == std::string::npos) return;

    int depth = 0;
    bool inString = false;
    bool escaped = false;
    size_t arrayEnd = std::string::npos;
    for (size_t i = arrayStart; i < json.size(); ++i) {
        const char ch = json[i];
        if (inString) {
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                inString = false;
            }
            continue;
        }
        if (ch == '"') {
            inString = true;
        } else if (ch == '[') {
            ++depth;
        } else if (ch == ']') {
            --depth;
            if (depth == 0) {
                arrayEnd = i;
                break;
            }
        }
    }
    if (arrayEnd == std::string::npos) return;

    size_t pos = arrayStart + 1;
    while (pos < arrayEnd) {
        const size_t urlKeyPos = json.find("\"browser_download_url\"", pos);
        if (urlKeyPos == std::string::npos || urlKeyPos >= arrayEnd) break;

        // Find enclosing asset object start '{' and end '}' around this asset.
        size_t objStart = urlKeyPos;
        int braceBalance = 0;
        bool foundStart = false;
        while (objStart > arrayStart) {
            --objStart;
            if (json[objStart] == '}') ++braceBalance;
            else if (json[objStart] == '{') {
                if (braceBalance == 0) {
                    foundStart = true;
                    break;
                }
                --braceBalance;
            }
        }
        if (!foundStart) break;

        size_t objEnd = objStart + 1;
        braceBalance = 1;
        inString = false;
        escaped = false;
        while (objEnd < arrayEnd && braceBalance > 0) {
            const char ch = json[objEnd++];
            if (inString) {
                if (escaped) escaped = false;
                else if (ch == '\\') escaped = true;
                else if (ch == '"') inString = false;
                continue;
            }
            if (ch == '"') inString = true;
            else if (ch == '{') ++braceBalance;
            else if (ch == '}') --braceBalance;
        }

        std::string assetName;
        std::string downloadUrl;
        if (FindJsonStringProperty(json, objStart, objEnd, "name", assetName) &&
            FindJsonStringProperty(json, objStart, objEnd, "browser_download_url", downloadUrl)) {
            const std::wstring wName = Utf8ToWide(assetName);
            const std::wstring wUrl = Utf8ToWide(downloadUrl);
            if (_wcsicmp(wName.c_str(), L"LumenWall.exe") == 0) {
                info.exeUrl = wUrl;
            } else if (_wcsicmp(wName.c_str(), L"LumenWall.exe.sha256") == 0) {
                info.sha256Url = wUrl;
            } else if (wName.size() > 16 &&
                _wcsnicmp(wName.c_str(), L"LumenWall-Setup-", 16) == 0 &&
                _wcsicmp(wName.c_str() + wName.size() - 4, L".exe") == 0) {
                info.setupUrl = wUrl;
            }
        }
        pos = objEnd;
    }
}

bool ComputeFileSha256Hex(const std::wstring& filePath, std::wstring& hexOut) {
    hexOut.clear();
    HANDLE file = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::vector<BYTE> hashObject;
    std::array<BYTE, 32> digest{};
    bool ok = false;

    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        DWORD objLen = 0;
        DWORD dataLen = 0;
        if (BCRYPT_SUCCESS(BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH,
                reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &dataLen, 0))) {
            hashObject.resize(objLen);
            if (BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, hashObject.data(), objLen, nullptr, 0, 0))) {
                std::array<BYTE, 32768> buffer{};
                DWORD read = 0;
                ok = true;
                while (ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read > 0) {
                    if (!BCRYPT_SUCCESS(BCryptHashData(hash, buffer.data(), read, 0))) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    ok = BCRYPT_SUCCESS(BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0));
                }
            }
        }
    }

    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);

    if (!ok) return false;
    static constexpr wchar_t kHex[] = L"0123456789abcdef";
    hexOut.reserve(64);
    for (BYTE b : digest) {
        hexOut.push_back(kHex[(b >> 4) & 0xF]);
        hexOut.push_back(kHex[b & 0xF]);
    }
    return true;
}

bool ParseSha256Token(const std::string& text, std::wstring& hexOut) {
    hexOut.clear();
    std::string hex;
    for (char ch : text) {
        if (std::isxdigit(static_cast<unsigned char>(ch))) {
            hex.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            if (hex.size() == 64) {
                hexOut = Utf8ToWide(hex);
                return true;
            }
        } else if (!hex.empty()) {
            break;
        }
    }
    return false;
}

bool IsPortableExeHeader(const std::wstring& filePath) {
    HANDLE file = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    const bool sizeOk = GetFileSizeEx(file, &size) && size.QuadPart > 65536;
    char magic[2]{};
    DWORD read = 0;
    const bool headerOk = sizeOk && ReadFile(file, magic, 2, &read, nullptr) && read == 2 &&
        magic[0] == 'M' && magic[1] == 'Z';
    CloseHandle(file);
    return headerOk;
}

bool CanWriteToDirectory(const std::wstring& exePath) {
    const size_t sep = exePath.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return false;
    const std::wstring dir = exePath.substr(0, sep);
    const std::wstring probe = dir + L"\\.lumenwall-write-test-" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

std::wstring GetTempDirPath() {
    std::array<wchar_t, 32768> buffer{};
    const DWORD len = GetTempPathW(static_cast<DWORD>(buffer.size()), buffer.data());
    if (len == 0 || len >= buffer.size()) return L"";
    return std::wstring(buffer.data(), len);
}

bool DownloadUrlToFile(const std::wstring& url, const std::wstring& destPath,
    const std::wstring& userAgent, std::wstring& errorMessage) {
    HANDLE file = CreateFileW(destPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        errorMessage = L"Could not create temporary file: " + WindowsErrorText(GetLastError());
        return false;
    }
    const HttpResponse response = WinHttpGetBytes(url, L"application/octet-stream", userAgent, file, 0);
    CloseHandle(file);
    if (!response.errorMessage.empty()) {
        DeleteFileW(destPath.c_str());
        errorMessage = response.errorMessage;
        return false;
    }
    if (response.statusCode < 200 || response.statusCode >= 300) {
        DeleteFileW(destPath.c_str());
        errorMessage = L"Download failed with HTTP " + std::to_wstring(response.statusCode) + L".";
        return false;
    }
    return true;
}
} // namespace

bool ParseSemanticVersion(const std::wstring& text, SemanticVersion& out) {
    std::wstring clean = StripVersionPrefix(text);
    const size_t suffix = clean.find_first_of(L"-+ ");
    if (suffix != std::wstring::npos) {
        clean = clean.substr(0, suffix);
    }

    int parts[3]{};
    int partIndex = 0;
    size_t pos = 0;
    while (pos < clean.size() && partIndex < 3) {
        if (!std::iswdigit(clean[pos])) return false;
        long long value = 0;
        while (pos < clean.size() && std::iswdigit(clean[pos])) {
            value = value * 10 + (clean[pos] - L'0');
            if (value > 999999) return false;
            ++pos;
        }
        parts[partIndex++] = static_cast<int>(value);
        if (pos < clean.size()) {
            if (clean[pos] != L'.') return false;
            ++pos;
            if (pos >= clean.size()) return false;
        }
    }
    if (partIndex == 0 || pos != clean.size()) return false;
    out = SemanticVersion{ parts[0], parts[1], parts[2] };
    return true;
}

int CompareSemanticVersion(const SemanticVersion& a, const SemanticVersion& b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return 0;
}

UpdateInfo CheckForUpdates(const std::wstring& currentVersion) {
    UpdateInfo info;
    info.currentVersion = StripVersionPrefix(currentVersion);

    const std::wstring userAgent = L"LumenWall/" + info.currentVersion;
    const std::wstring url = std::wstring(L"https://api.github.com/repos/") +
        kRepoOwner + L"/" + kRepoName + L"/releases/latest";

    const HttpResponse response = WinHttpGetBytes(
        url, L"application/vnd.github+json", userAgent, INVALID_HANDLE_VALUE, 1024 * 1024);

    if (!response.errorMessage.empty()) {
        info.statusMessage = response.errorMessage;
        return info;
    }

    if (response.statusCode == 404) {
        info.statusMessage = L"No public GitHub release found yet.";
        return info;
    }
    if (response.statusCode == 403 || response.statusCode == 429) {
        info.statusMessage = L"GitHub API rate limit reached. Try again later.";
        return info;
    }
    if (response.statusCode < 200 || response.statusCode >= 300) {
        info.statusMessage = L"GitHub returned HTTP " + std::to_wstring(response.statusCode) + L".";
        return info;
    }

    std::string tagUtf8;
    std::string htmlUrlUtf8;
    if (!FindJsonStringProperty(response.body, 0, response.body.size(), "tag_name", tagUtf8)) {
        info.statusMessage = L"Could not read release version from GitHub response.";
        return info;
    }
    FindJsonStringProperty(response.body, 0, response.body.size(), "html_url", htmlUrlUtf8);

    info.latestVersion = StripVersionPrefix(Utf8ToWide(tagUtf8));
    info.releaseUrl = Utf8ToWide(htmlUrlUtf8);
    ParseReleaseAssets(response.body, info);

    SemanticVersion currentSem{};
    SemanticVersion latestSem{};
    if (!ParseSemanticVersion(info.currentVersion, currentSem) ||
        !ParseSemanticVersion(info.latestVersion, latestSem)) {
        info.statusMessage = L"Could not compare versions (" + info.currentVersion +
            L" vs " + info.latestVersion + L").";
        return info;
    }

    info.checkSucceeded = true;
    info.updateAvailable = CompareSemanticVersion(currentSem, latestSem) < 0;
    if (info.updateAvailable) {
        info.statusMessage = L"Update v" + info.latestVersion + L" is available.";
    } else {
        info.statusMessage = L"Up to date (v" + info.currentVersion + L").";
    }
    return info;
}

UpdateInstallResult DownloadAndApplyUpdate(
    const UpdateInfo& info,
    DWORD currentPid,
    const std::wstring& currentExePath) {
    UpdateInstallResult result;
    if (!info.updateAvailable) {
        result.message = L"No newer update is available.";
        return result;
    }

    const std::wstring tempDir = GetTempDirPath();
    if (tempDir.empty()) {
        result.message = L"Could not locate Windows temporary directory.";
        return result;
    }

    const std::wstring userAgent = L"LumenWall/" + StripVersionPrefix(info.currentVersion);
    const bool writableTarget = !currentExePath.empty() && CanWriteToDirectory(currentExePath);

    // Prefer in-place executable replacement when the install directory is user-writable.
    if (!info.exeUrl.empty() && writableTarget) {
        const std::wstring stagedExe = tempDir + L"LumenWall-update-" + std::to_wstring(currentPid) + L".exe";
        std::wstring downloadError;
        if (!DownloadUrlToFile(info.exeUrl, stagedExe, userAgent, downloadError)) {
            result.message = downloadError;
            return result;
        }
        if (!IsPortableExeHeader(stagedExe)) {
            DeleteFileW(stagedExe.c_str());
            result.message = L"Downloaded update did not look like a valid Windows executable.";
            return result;
        }

        if (!info.sha256Url.empty()) {
            const HttpResponse shaResp = WinHttpGetBytes(
                info.sha256Url, L"text/plain", userAgent, INVALID_HANDLE_VALUE, 16 * 1024);
            if (!shaResp.errorMessage.empty() || shaResp.statusCode < 200 || shaResp.statusCode >= 300) {
                DeleteFileW(stagedExe.c_str());
                result.message = L"Could not download SHA-256 verification file.";
                return result;
            }
            std::wstring expectedHash;
            std::wstring actualHash;
            if (!ParseSha256Token(shaResp.body, expectedHash) ||
                !ComputeFileSha256Hex(stagedExe, actualHash) ||
                _wcsicmp(expectedHash.c_str(), actualHash.c_str()) != 0) {
                DeleteFileW(stagedExe.c_str());
                result.message = L"Update integrity check (SHA-256) failed.";
                return result;
            }
        }

        const std::wstring scriptPath = tempDir + L"LumenWall-apply-" + std::to_wstring(currentPid) + L".cmd";
        const std::string scriptUtf8 = [&]() {
            auto toUtf8 = [](const std::wstring& w) {
                if (w.empty()) return std::string();
                const int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                    nullptr, 0, nullptr, nullptr);
                std::string s(static_cast<size_t>(len), '\0');
                WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                    s.data(), len, nullptr, nullptr);
                return s;
            };
            std::string s = "@echo off\r\n"
                "setlocal\r\n"
                "chcp 65001 >nul\r\n"
                "set \"SRC=" + toUtf8(stagedExe) + "\"\r\n"
                "set \"DST=" + toUtf8(currentExePath) + "\"\r\n"
                "for /L %%I in (1,1,30) do (\r\n"
                "  move /y \"%SRC%\" \"%DST%\" >nul 2>&1\r\n"
                "  if not errorlevel 1 goto launched\r\n"
                "  ping -n 2 127.0.0.1 >nul\r\n"
                ")\r\n"
                "exit /b 1\r\n"
                ":launched\r\n"
                "start \"\" \"%DST%\"\r\n"
                "del \"%~f0\" >nul 2>&1\r\n";
            return s;
        }();

        HANDLE scriptFile = CreateFileW(scriptPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (scriptFile == INVALID_HANDLE_VALUE) {
            DeleteFileW(stagedExe.c_str());
            result.message = L"Could not prepare update helper script.";
            return result;
        }
        DWORD written = 0;
        const bool wrote = WriteFile(scriptFile, scriptUtf8.data(),
            static_cast<DWORD>(scriptUtf8.size()), &written, nullptr) &&
            written == scriptUtf8.size();
        CloseHandle(scriptFile);
        if (!wrote) {
            DeleteFileW(scriptPath.c_str());
            DeleteFileW(stagedExe.c_str());
            result.message = L"Could not write update helper script.";
            return result;
        }

        std::wstring cmdLine = L"cmd.exe /c \"" + scriptPath + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, tempDir.c_str(), &si, &pi)) {
            DeleteFileW(scriptPath.c_str());
            DeleteFileW(stagedExe.c_str());
            result.message = L"Could not launch update helper: " + WindowsErrorText(GetLastError());
            return result;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        result.success = true;
        result.restartPending = true;
        result.message = L"Update v" + info.latestVersion + L" verified. Restarting LumenWall...";
        return result;
    }

    // Fallback: download and run the Inno Setup installer if available.
    if (!info.setupUrl.empty()) {
        const std::wstring setupPath = tempDir + L"LumenWall-Setup-v" + info.latestVersion + L"-win64.exe";
        std::wstring downloadError;
        if (!DownloadUrlToFile(info.setupUrl, setupPath, userAgent, downloadError)) {
            result.message = downloadError;
            return result;
        }
        if (!IsPortableExeHeader(setupPath)) {
            DeleteFileW(setupPath.c_str());
            result.message = L"Downloaded installer is not a valid Windows executable.";
            return result;
        }

        const HINSTANCE execResult = ShellExecuteW(nullptr, L"open", setupPath.c_str(),
            L"/SILENT /CLOSEAPPLICATIONS /RESTARTAPPLICATIONS", nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(execResult) <= 32) {
            DeleteFileW(setupPath.c_str());
            result.message = L"Could not launch the LumenWall installer.";
            return result;
        }

        result.success = true;
        result.restartPending = true;
        result.message = L"Installer launched for v" + info.latestVersion + L".";
        return result;
    }

    if (!info.releaseUrl.empty()) {
        ShellExecuteW(nullptr, L"open", info.releaseUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        result.success = true;
        result.restartPending = false;
        result.message = L"Opened the GitHub release page in your browser.";
        return result;
    }

    result.message = L"No downloadable update asset was found for this release.";
    return result;
}
