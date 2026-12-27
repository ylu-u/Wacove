#include "ui/Pages.h"
#include "ui/SettingsWindow.h"
#include "Log.h"
#include "Resource.h"
#include "Version.h"

#include <imm.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <winhttp.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <mutex>
#include <thread>

namespace yland {

namespace {

constexpr wchar_t kSettingsWndClass[] = L"WacoveSettingsWindow";
constexpr UINT_PTR kTimerCaretBlink = 201;
constexpr UINT WM_APP_FONT_DL_PROGRESS = WM_APP + 55;
constexpr UINT WM_APP_BETTERNCM_DL_PROGRESS = WM_APP + 56;

enum class FontDlState : int {
    Idle = 0,
    Downloading = 1,
    ReadyToInstall = 2,
    Failed = 3
};

enum class BetterNcmDlState : int {
    Idle = 0,
    Downloading = 1,
    ReadyToLaunch = 2,
    Launched = 3,
    Failed = 4,
    LaunchFailed = 5
};

struct ScopedWinHttp {
    HINTERNET h = nullptr;
    ScopedWinHttp() = default;
    explicit ScopedWinHttp(HINTERNET handle) : h(handle) {}
    ~ScopedWinHttp() { if (h) WinHttpCloseHandle(h); }
    ScopedWinHttp(const ScopedWinHttp&) = delete;
    ScopedWinHttp& operator=(const ScopedWinHttp&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

std::wstring Utf8ToWideStr(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

bool CrackHttpsUrl(const std::wstring& url, std::wstring& outHost, std::wstring& outPath, INTERNET_PORT& outPort) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
        return false;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTPS) {
        return false;
    }
    outHost.assign(uc.lpszHostName, uc.dwHostNameLength);
    outPath.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    outPort = uc.nPort ? uc.nPort : INTERNET_DEFAULT_HTTPS_PORT;
    return !outHost.empty() && !outPath.empty();
}

bool IsValidFontHeader(const uint8_t* buf, size_t len) {
    if (!buf || len < 4) return false;
    // 'ttcf' (.ttc), 'OTTO' (.otf), 0x00010000 (.ttf), 'true' (.ttf)
    if (buf[0] == 't' && buf[1] == 't' && buf[2] == 'c' && buf[3] == 'f') return true;
    if (buf[0] == 'O' && buf[1] == 'T' && buf[2] == 'T' && buf[3] == 'O') return true;
    if (buf[0] == 0x00 && buf[1] == 0x01 && buf[2] == 0x00 && buf[3] == 0x00) return true;
    if (buf[0] == 't' && buf[1] == 'r' && buf[2] == 'u' && buf[3] == 'e') return true;
    return false;
}

void QueryLatestPingFangReleaseAsset(std::wstring& outUrl, std::wstring& outFileName, uint64_t& outExpectedSize, const std::atomic<bool>& cancelFlag) {
    outUrl = L"https://github.com/ACT-02/PingFangUI-VF/releases/download/21.4d1e1/PingFangUI.tahoe.26.4.1.wght.wdth.ttc";
    outFileName = L"PingFangUI.tahoe.26.4.1.wght.wdth.ttc";
    outExpectedSize = 70100384ULL;
    if (cancelFlag.load()) return;

    ScopedWinHttp sess(WinHttpOpen(L"Wacove/" WACOVE_VERSION_WSTR, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!sess) return;
    WinHttpSetTimeouts(sess.h, 3500, 3500, 4000, 4500);

    ScopedWinHttp conn(WinHttpConnect(sess.h, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!conn) return;
    ScopedWinHttp req(WinHttpOpenRequest(conn.h, L"GET", L"/repos/ACT-02/PingFangUI-VF/releases/latest",
                                         nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!req) return;
    if (!WinHttpSendRequest(req.h, L"Accept: application/vnd.github+json\r\n", static_cast<DWORD>(-1),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.h, nullptr)) {
        return;
    }
    DWORD status = 0, statusLen = sizeof(status);
    if (!WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusLen, WINHTTP_NO_HEADER_INDEX) || status != 200) {
        return;
    }

    std::string json;
    json.reserve(8192);
    while (!cancelFlag.load() && json.size() < 131072) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req.h, &avail) || avail == 0) break;
        const size_t chunk = std::min<size_t>(avail, 8192);
        const size_t oldSz = json.size();
        json.resize(oldSz + chunk);
        DWORD got = 0;
        if (!WinHttpReadData(req.h, json.data() + oldSz, static_cast<DWORD>(chunk), &got) || got == 0) {
            json.resize(oldSz);
            break;
        }
        json.resize(oldSz + got);
    }

    // Locate first .ttc or .ttf browser_download_url in release JSON
    const std::string key = "\"browser_download_url\"";
    size_t pos = 0;
    while ((pos = json.find(key, pos)) != std::string::npos) {
        const size_t q1 = json.find('"', pos + key.size());
        const size_t q2 = (q1 != std::string::npos) ? json.find('"', q1 + 1) : std::string::npos;
        if (q1 == std::string::npos || q2 == std::string::npos) break;
        const std::string cand = json.substr(q1 + 1, q2 - q1 - 1);
        pos = q2 + 1;
        if (cand.size() > 12 && (cand.rfind(".ttc") == cand.size() - 4 || cand.rfind(".ttf") == cand.size() - 4)) {
            const std::wstring wUrl = Utf8ToWideStr(cand);
            if (!wUrl.empty()) {
                outUrl = wUrl;
                const size_t sl = wUrl.find_last_of(L'/');
                if (sl != std::wstring::npos && sl + 1 < wUrl.size()) {
                    outFileName = wUrl.substr(sl + 1);
                }
                break;
            }
        }
    }
}

struct PingFangDownloadCoordinator {
    std::atomic<int> state{ static_cast<int>(FontDlState::Idle) };
    std::atomic<uint64_t> downloadedBytes{ 0 };
    std::atomic<uint64_t> totalBytes{ 70100384ULL };
    std::atomic<bool> cancelFlag{ false };
    std::atomic<HWND> notifyHwnd{ nullptr };

    std::mutex mtx;
    std::wstring savedFilePath;
    std::thread worker;

    ~PingFangDownloadCoordinator() {
        cancelFlag.store(true);
        notifyHwnd.store(nullptr);
        if (worker.joinable()) {
            worker.join();
        }
    }

    void NotifyUi() const {
        HWND h = notifyHwnd.load();
        if (h && IsWindow(h)) {
            PostMessageW(h, WM_APP_FONT_DL_PROGRESS, 0, 0);
        }
    }

    std::wstring GetSavedPath() {
        std::lock_guard<std::mutex> lock(mtx);
        return savedFilePath;
    }

    void Cancel() {
        cancelFlag.store(true);
        if (worker.joinable()) {
            worker.join();
        }
        downloadedBytes.store(0);
        state.store(static_cast<int>(FontDlState::Idle));
        NotifyUi();
    }

    void Start(const std::wstring& destFolder, HWND hwnd) {
        notifyHwnd.store(hwnd);
        if (state.load() == static_cast<int>(FontDlState::Downloading)) {
            return;
        }
        cancelFlag.store(true);
        if (worker.joinable()) {
            worker.join();
        }
        cancelFlag.store(false);
        downloadedBytes.store(0);
        totalBytes.store(70100384ULL);
        state.store(static_cast<int>(FontDlState::Downloading));
        NotifyUi();

        worker = std::thread([this, destFolder]() {
            std::wstring directUrl;
            std::wstring fileName;
            uint64_t expectedSize = 70100384ULL;
            QueryLatestPingFangReleaseAsset(directUrl, fileName, expectedSize, cancelFlag);
            if (cancelFlag.load()) {
                state.store(static_cast<int>(FontDlState::Idle));
                return;
            }
            totalBytes.store(expectedSize);

            std::wstring folder = destFolder;
            while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) {
                folder.pop_back();
            }
            const std::wstring finalPath = folder + L"\\" + fileName;
            const std::wstring partPath  = finalPath + L".part";

            const std::wstring candidates[3] = {
                directUrl,
                L"https://gh-proxy.com/" + directUrl,
                L"https://ghfast.top/" + directUrl
            };

            bool success = false;
            for (const auto& url : candidates) {
                if (cancelFlag.load()) break;

                std::wstring host, path;
                INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
                if (!CrackHttpsUrl(url, host, path, port)) continue;

                ScopedWinHttp sess(WinHttpOpen(L"Wacove/" WACOVE_VERSION_WSTR, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
                if (!sess) continue;
                WinHttpSetTimeouts(sess.h, 6000, 7000, 12000, 15000);

                ScopedWinHttp conn(WinHttpConnect(sess.h, host.c_str(), port, 0));
                if (!conn) continue;
                ScopedWinHttp req(WinHttpOpenRequest(conn.h, L"GET", path.c_str(), nullptr,
                                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
                if (!req) continue;

                if (!WinHttpSendRequest(req.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                    !WinHttpReceiveResponse(req.h, nullptr)) {
                    continue;
                }

                DWORD status = 0, statusLen = sizeof(status);
                if (!WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                         WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusLen, WINHTTP_NO_HEADER_INDEX) ||
                    status != 200) {
                    continue;
                }

                wchar_t clBuf[64]{};
                DWORD clBytes = sizeof(clBuf);
                uint64_t contentLen = 0;
                if (WinHttpQueryHeaders(req.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                        clBuf, &clBytes, WINHTTP_NO_HEADER_INDEX)) {
                    contentLen = _wcstoui64(clBuf, nullptr, 10);
                    if (contentLen > 1024 * 1024) {
                        totalBytes.store(contentLen);
                    }
                }

                HANDLE hFile = CreateFileW(partPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hFile == INVALID_HANDLE_VALUE) {
                    break;
                }

                std::vector<uint8_t> buf(65536);
                uint64_t writtenTotal = 0;
                bool headerChecked = false;
                bool streamOk = true;
                uint64_t lastNotifyMs = 0;

                while (!cancelFlag.load()) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(req.h, &avail)) {
                        streamOk = false;
                        break;
                    }
                    if (avail == 0) {
                        break; // EOF
                    }
                    const DWORD toRead = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
                    DWORD got = 0;
                    if (!WinHttpReadData(req.h, buf.data(), toRead, &got) || got == 0) {
                        break;
                    }

                    if (!headerChecked) {
                        if (!IsValidFontHeader(buf.data(), got)) {
                            streamOk = false;
                            break;
                        }
                        headerChecked = true;
                    }

                    DWORD diskWritten = 0;
                    if (!WriteFile(hFile, buf.data(), got, &diskWritten, nullptr) || diskWritten != got) {
                        streamOk = false;
                        break;
                    }
                    writtenTotal += got;
                    downloadedBytes.store(writtenTotal);

                    const uint64_t nowMs = GetTickCount64();
                    if (nowMs - lastNotifyMs >= 35) {
                        lastNotifyMs = nowMs;
                        NotifyUi();
                    }
                }

                CloseHandle(hFile);

                if (cancelFlag.load()) {
                    DeleteFileW(partPath.c_str());
                    state.store(static_cast<int>(FontDlState::Idle));
                    NotifyUi();
                    return;
                }

                const bool sizeMatches = (contentLen == 0) ? (writtenTotal > 4 * 1024 * 1024) : (writtenTotal == contentLen);
                if (streamOk && headerChecked && sizeMatches) {
                    if (MoveFileExW(partPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                        {
                            std::lock_guard<std::mutex> lock(mtx);
                            savedFilePath = finalPath;
                        }
                        totalBytes.store(writtenTotal);
                        downloadedBytes.store(writtenTotal);
                        success = true;
                        break;
                    }
                }

                DeleteFileW(partPath.c_str());
                downloadedBytes.store(0);
            }

            if (cancelFlag.load()) {
                state.store(static_cast<int>(FontDlState::Idle));
            } else if (success) {
                state.store(static_cast<int>(FontDlState::ReadyToInstall));
            } else {
                state.store(static_cast<int>(FontDlState::Failed));
            }
            NotifyUi();
        });
    }
};

PingFangDownloadCoordinator g_pingFangDl;

bool IsValidPeHeader(const uint8_t* buf, size_t len) {
    return buf && len >= 2 && buf[0] == 'M' && buf[1] == 'Z';
}

std::wstring GetWacoveTempDownloadDir() {
    wchar_t tempBuf[MAX_PATH]{};
    const DWORD n = GetTempPathW(MAX_PATH, tempBuf);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(tempBuf, n) : L".\\";
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') {
        dir.push_back(L'\\');
    }
    dir += L"Wacove";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return dir;
}

bool EndsWithCaseInsensitive(const std::string& s, const char* suffix) {
    if (!suffix) return false;
    const size_t slen = strlen(suffix);
    if (s.size() < slen) return false;
    const size_t off = s.size() - slen;
    for (size_t i = 0; i < slen; ++i) {
        if (std::tolower(static_cast<unsigned char>(s[off + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

void QueryLatestBetterNcmInstallerAsset(
    std::wstring& outUrl,
    std::wstring& outFileName,
    uint64_t& outExpectedSize,
    const std::atomic<bool>& cancelFlag
) {
    outUrl = L"https://github.com/std-microblock/BetterNCM-Installer/releases/download/1.2.0/betterncm_installer.exe";
    outFileName = L"betterncm_installer.exe";
    outExpectedSize = 673280ULL;
    if (cancelFlag.load()) return;

    ScopedWinHttp sess(WinHttpOpen(L"Wacove/" WACOVE_VERSION_WSTR, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!sess) return;
    WinHttpSetTimeouts(sess.h, 3500, 3500, 4000, 4500);

    ScopedWinHttp conn(WinHttpConnect(sess.h, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!conn) return;
    ScopedWinHttp req(WinHttpOpenRequest(conn.h, L"GET",
                                         L"/repos/std-microblock/BetterNCM-Installer/releases/latest",
                                         nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!req) return;
    if (!WinHttpSendRequest(req.h, L"Accept: application/vnd.github+json\r\n", static_cast<DWORD>(-1),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.h, nullptr)) {
        return;
    }
    DWORD status = 0, statusLen = sizeof(status);
    if (!WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusLen, WINHTTP_NO_HEADER_INDEX) ||
        status != 200) {
        return;
    }

    std::string json;
    json.reserve(8192);
    while (!cancelFlag.load() && json.size() < 131072) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req.h, &avail) || avail == 0) break;
        const size_t chunk = std::min<size_t>(avail, 8192);
        const size_t oldSz = json.size();
        json.resize(oldSz + chunk);
        DWORD got = 0;
        if (!WinHttpReadData(req.h, json.data() + oldSz, static_cast<DWORD>(chunk), &got) || got == 0) {
            json.resize(oldSz);
            break;
        }
        json.resize(oldSz + got);
    }

    const std::string key = "\"browser_download_url\"";
    size_t pos = 0;
    while ((pos = json.find(key, pos)) != std::string::npos) {
        const size_t q1 = json.find('"', pos + key.size());
        const size_t q2 = (q1 != std::string::npos) ? json.find('"', q1 + 1) : std::string::npos;
        if (q1 == std::string::npos || q2 == std::string::npos) break;
        const std::string cand = json.substr(q1 + 1, q2 - q1 - 1);
        pos = q2 + 1;
        if (cand.size() > 12 && cand.rfind("https://", 0) == 0 && EndsWithCaseInsensitive(cand, ".exe")) {
            const std::wstring wUrl = Utf8ToWideStr(cand);
            if (!wUrl.empty()) {
                outUrl = wUrl;
                const size_t sl = wUrl.find_last_of(L'/');
                if (sl != std::wstring::npos && sl + 1 < wUrl.size()) {
                    outFileName = wUrl.substr(sl + 1);
                }
                break;
            }
        }
    }
}

void DetectBetterNcmEnvironment(bool& outHasDir, bool& outHasInfLink) {
    outHasDir = false;
    outHasInfLink = false;

    std::wstring dataDir;
    wchar_t envBuf[MAX_PATH]{};
    const DWORD envLen = GetEnvironmentVariableW(L"BETTERNCM_PROFILE", envBuf, MAX_PATH);
    if (envLen > 0 && envLen < MAX_PATH) {
        const DWORD attr = GetFileAttributesW(envBuf);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            dataDir.assign(envBuf, envLen);
        }
    }
    if (dataDir.empty()) {
        const DWORD attr = GetFileAttributesW(L"C:\\betterncm");
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            dataDir = L"C:\\betterncm";
        }
    }
    if (dataDir.empty()) return;

    while (!dataDir.empty() && (dataDir.back() == L'\\' || dataDir.back() == L'/')) {
        dataDir.pop_back();
    }
    outHasDir = true;

    const std::wstring pattern = dataDir + L"\\plugins\\*inflink*.plugin";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                outHasInfLink = true;
                break;
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
}

struct BetterNcmDownloadCoordinator {
    std::atomic<int> state{ static_cast<int>(BetterNcmDlState::Idle) };
    std::atomic<uint64_t> downloadedBytes{ 0 };
    std::atomic<uint64_t> totalBytes{ 673280ULL };
    std::atomic<bool> cancelFlag{ false };
    std::atomic<HWND> notifyHwnd{ nullptr };

    std::mutex mtx;
    std::wstring savedFilePath;
    std::thread worker;

    ~BetterNcmDownloadCoordinator() {
        cancelFlag.store(true);
        notifyHwnd.store(nullptr);
        if (worker.joinable()) {
            worker.join();
        }
    }

    void NotifyUi(WPARAM autoLaunchFlag = 0) const {
        HWND h = notifyHwnd.load();
        if (h && IsWindow(h)) {
            PostMessageW(h, WM_APP_BETTERNCM_DL_PROGRESS, autoLaunchFlag, 0);
        }
    }

    std::wstring GetSavedPath() {
        std::lock_guard<std::mutex> lock(mtx);
        return savedFilePath;
    }

    void Cancel() {
        cancelFlag.store(true);
        if (worker.joinable()) {
            worker.join();
        }
        downloadedBytes.store(0);
        state.store(static_cast<int>(BetterNcmDlState::Idle));
        NotifyUi();
    }

    void Start(HWND hwnd) {
        notifyHwnd.store(hwnd);
        if (state.load() == static_cast<int>(BetterNcmDlState::Downloading)) {
            return;
        }
        cancelFlag.store(true);
        if (worker.joinable()) {
            worker.join();
        }
        cancelFlag.store(false);
        downloadedBytes.store(0);
        totalBytes.store(673280ULL);
        state.store(static_cast<int>(BetterNcmDlState::Downloading));
        NotifyUi();

        worker = std::thread([this]() {
            std::wstring directUrl;
            std::wstring fileName;
            uint64_t expectedSize = 673280ULL;
            QueryLatestBetterNcmInstallerAsset(directUrl, fileName, expectedSize, cancelFlag);
            if (cancelFlag.load()) {
                state.store(static_cast<int>(BetterNcmDlState::Idle));
                NotifyUi();
                return;
            }
            totalBytes.store(expectedSize);

            const std::wstring folder = GetWacoveTempDownloadDir();
            const std::wstring finalPath = folder + L"\\" + fileName;
            const std::wstring partPath  = finalPath + L".part";

            const std::wstring candidates[3] = {
                directUrl,
                L"https://gh-proxy.com/" + directUrl,
                L"https://ghfast.top/" + directUrl
            };

            bool success = false;
            for (const auto& url : candidates) {
                if (cancelFlag.load()) break;

                std::wstring host, path;
                INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
                if (!CrackHttpsUrl(url, host, path, port)) continue;

                ScopedWinHttp sess(WinHttpOpen(L"Wacove/" WACOVE_VERSION_WSTR, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
                if (!sess) continue;
                WinHttpSetTimeouts(sess.h, 6000, 7000, 12000, 15000);

                ScopedWinHttp conn(WinHttpConnect(sess.h, host.c_str(), port, 0));
                if (!conn) continue;
                ScopedWinHttp req(WinHttpOpenRequest(conn.h, L"GET", path.c_str(), nullptr,
                                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
                if (!req) continue;

                if (!WinHttpSendRequest(req.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                    !WinHttpReceiveResponse(req.h, nullptr)) {
                    continue;
                }

                DWORD status = 0, statusLen = sizeof(status);
                if (!WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                         WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusLen, WINHTTP_NO_HEADER_INDEX) ||
                    status != 200) {
                    continue;
                }

                wchar_t clBuf[64]{};
                DWORD clBytes = sizeof(clBuf);
                uint64_t contentLen = 0;
                if (WinHttpQueryHeaders(req.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                        clBuf, &clBytes, WINHTTP_NO_HEADER_INDEX)) {
                    contentLen = _wcstoui64(clBuf, nullptr, 10);
                    if (contentLen > 64 * 1024) {
                        totalBytes.store(contentLen);
                    }
                }

                HANDLE hFile = CreateFileW(partPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hFile == INVALID_HANDLE_VALUE) {
                    break;
                }

                std::vector<uint8_t> buf(32768);
                uint64_t writtenTotal = 0;
                bool headerChecked = false;
                bool streamOk = true;
                uint64_t lastNotifyMs = 0;

                while (!cancelFlag.load()) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(req.h, &avail)) {
                        streamOk = false;
                        break;
                    }
                    if (avail == 0) {
                        break; // EOF
                    }
                    const DWORD toRead = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
                    DWORD got = 0;
                    if (!WinHttpReadData(req.h, buf.data(), toRead, &got) || got == 0) {
                        break;
                    }

                    if (!headerChecked) {
                        if (!IsValidPeHeader(buf.data(), got)) {
                            streamOk = false;
                            break;
                        }
                        headerChecked = true;
                    }

                    DWORD diskWritten = 0;
                    if (!WriteFile(hFile, buf.data(), got, &diskWritten, nullptr) || diskWritten != got) {
                        streamOk = false;
                        break;
                    }
                    writtenTotal += got;
                    downloadedBytes.store(writtenTotal);

                    const uint64_t nowMs = GetTickCount64();
                    if (nowMs - lastNotifyMs >= 35) {
                        lastNotifyMs = nowMs;
                        NotifyUi(0);
                    }
                }

                CloseHandle(hFile);

                if (cancelFlag.load()) {
                    DeleteFileW(partPath.c_str());
                    state.store(static_cast<int>(BetterNcmDlState::Idle));
                    NotifyUi(0);
                    return;
                }

                const bool sizeMatches = (contentLen == 0) ? (writtenTotal > 64 * 1024) : (writtenTotal == contentLen);
                if (streamOk && headerChecked && sizeMatches) {
                    if (MoveFileExW(partPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                        {
                            std::lock_guard<std::mutex> lock(mtx);
                            savedFilePath = finalPath;
                        }
                        totalBytes.store(writtenTotal);
                        downloadedBytes.store(writtenTotal);
                        success = true;
                        break;
                    }
                }

                DeleteFileW(partPath.c_str());
                downloadedBytes.store(0);
            }

            if (cancelFlag.load()) {
                state.store(static_cast<int>(BetterNcmDlState::Idle));
                NotifyUi(0);
            } else if (success) {
                state.store(static_cast<int>(BetterNcmDlState::ReadyToLaunch));
                NotifyUi(1);
            } else {
                Log::Warn(L"BetterNCM-Installer download failed from GitHub and mirrors");
                state.store(static_cast<int>(BetterNcmDlState::Failed));
                NotifyUi(0);
            }
        });
    }
};

BetterNcmDownloadCoordinator g_betterNcmDl;

bool PickFolderDialog(HWND owner, std::wstring& outFolder) {
    outFolder.clear();
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return false;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"选择苹方 UI 字体下载目录");
    dlg->SetOkButtonLabel(L"下载到此目录");

    PWSTR dlPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dlPath)) && dlPath) {
        Microsoft::WRL::ComPtr<IShellItem> defFolder;
        if (SUCCEEDED(SHCreateItemFromParsingName(dlPath, nullptr, IID_PPV_ARGS(&defFolder))) && defFolder) {
            dlg->SetFolder(defFolder.Get());
        }
        CoTaskMemFree(dlPath);
    }

    if (FAILED(dlg->Show(owner))) {
        return false;
    }
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) {
        return false;
    }
    PWSTR picked = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &picked)) || !picked) {
        return false;
    }
    outFolder.assign(picked);
    CoTaskMemFree(picked);
    return !outFolder.empty();
}

constexpr float kSidebarInset = 10.0f;
constexpr float kSidebarCardW = 204.0f;
constexpr float kHeaderHeight = 52.0f;
constexpr float kCardRadius = 11.0f;

// Exact Apple UIKit CALayerCornerCurve.continuous G2 corner math
constexpr float kAppleThetaMax = 0.31874896f;
constexpr float kAppleRatioLD = 0.949625f;
constexpr float kAppleMaxShoulder = 1.52866483f;

struct AppleCornerSpec {
    bool isContinuous = false;
    float shoulder = 0.0f;
    float c1 = 0.0f;
    float c2 = 0.0f;
    float x3 = 0.0f;
    float y3 = 0.0f;
    float rArc = 0.0f;
};

void EvalUnitAppleCorner(float u, float& outShoulder, float& outC1, float& outC2,
                         float& outX3, float& outY3, float& outRArc) {
    const float th = u * kAppleThetaMax;
    const float sinTh = std::sin(th);
    const float cosTh = std::cos(th);
    const float rArc = 1.0f - 0.05f * u;
    const float segLen = (2.0f / 3.0f) * rArc * sinTh / kAppleRatioLD;
    const float y3 = segLen * sinTh;
    const float center = rArc * cosTh + y3;
    const float x3 = center - rArc * sinTh;
    const float c2 = x3 + segLen * cosTh;
    const float d12 = segLen / kAppleRatioLD;
    const float c1 = c2 + d12;
    outShoulder = c1 + 2.0f * d12;
    outC1 = c1;
    outC2 = c2;
    outX3 = x3;
    outY3 = y3;
    outRArc = rArc;
}

AppleCornerSpec SolveAppleCorner(float radius, float maxShoulder) {
    AppleCornerSpec spec{};
    const float effMax = std::max(maxShoulder, 0.0f);
    const float r = std::clamp(radius, 0.0f, effMax);
    if (r <= 0.01f) return spec;

    const float maxP = effMax / r;
    if (maxP <= 1.003f) {
        spec.shoulder = r;
        spec.rArc = r;
        return spec;
    }

    float u = 1.0f;
    if (maxP < kAppleMaxShoulder) {
        float lo = 0.0f, hi = 1.0f;
        for (int i = 0; i < 12; ++i) {
            const float mid = 0.5f * (lo + hi);
            float pMid = 1.0f, tc1 = 0, tc2 = 0, tx3 = 0, ty3 = 0, tr = 1.0f;
            EvalUnitAppleCorner(mid, pMid, tc1, tc2, tx3, ty3, tr);
            if (pMid <= maxP) lo = mid; else hi = mid;
        }
        u = lo;
    }

    if (u <= 0.008f) {
        spec.shoulder = r;
        spec.rArc = r;
        return spec;
    }

    float p = 1.0f, c1 = 1.0f, c2 = 1.0f, x3 = 1.0f, y3 = 0.0f, rArc = 1.0f;
    EvalUnitAppleCorner(u, p, c1, c2, x3, y3, rArc);
    spec.isContinuous = true;
    spec.shoulder = std::min(p * r, effMax);
    spec.c1 = c1 * r;
    spec.c2 = c2 * r;
    spec.x3 = x3 * r;
    spec.y3 = y3 * r;
    spec.rArc = rArc * r;
    return spec;
}

void AppendAppleCorner(ID2D1GeometrySink* sink, D2D1_POINT_2F vertex,
                       D2D1_POINT_2F uIn, D2D1_POINT_2F uOut, const AppleCornerSpec& spec) {
    auto pt = [&](float a, float b) -> D2D1_POINT_2F {
        return D2D1::Point2F(vertex.x + a * uIn.x + b * uOut.x,
                             vertex.y + a * uIn.y + b * uOut.y);
    };
    if (spec.shoulder <= 0.01f) {
        sink->AddLine(vertex);
        return;
    }
    if (!spec.isContinuous) {
        sink->AddArc(D2D1::ArcSegment(
            pt(0.0f, spec.shoulder), D2D1::SizeF(spec.rArc, spec.rArc),
            0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        return;
    }
    sink->AddBezier(D2D1::BezierSegment(pt(spec.c1, 0.0f), pt(spec.c2, 0.0f), pt(spec.x3, spec.y3)));
    sink->AddArc(D2D1::ArcSegment(
        pt(spec.y3, spec.x3), D2D1::SizeF(spec.rArc, spec.rArc),
        0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    sink->AddBezier(D2D1::BezierSegment(pt(0.0f, spec.c2), pt(0.0f, spec.c1), pt(0.0f, spec.shoulder)));
}

D2D1_COLOR_F LerpColor(D2D1_COLOR_F light, D2D1_COLOR_F dark, float darkMix) {
    const float t = std::clamp(darkMix, 0.0f, 1.0f);
    return D2D1::ColorF(
        light.r + (dark.r - light.r) * t,
        light.g + (dark.g - light.g) * t,
        light.b + (dark.b - light.b) * t,
        light.a + (dark.a - light.a) * t
    );
}

D2D1_COLOR_F HexRgba(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        a
    );
}

float ApproachLinear(float cur, float target, float speedPerSec, float dt) {
    const float step = speedPerSec * dt;
    if (std::fabs(target - cur) <= step) return target;
    return cur + (target > cur ? step : -step);
}

std::wstring TrimWhitespace(const std::wstring& s) {
    size_t b = 0;
    while (b < s.size() && std::iswspace(s[b])) ++b;
    size_t e = s.size();
    while (e > b && std::iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

int SwitchSlotFromKind(int kindInt, int firstSwitchInt) {
    const int offset = kindInt - firstSwitchInt;
    return (offset >= 0 && offset <= 9) ? offset : -1;
}

const wchar_t* CategoryTitle(int idx) {
    static constexpr const wchar_t* kNames[7] = {
        L"通用", L"媒体", L"外观", L"天气", L"日程", L"抽屉", L"关于"
    };
    return kNames[std::clamp(idx, 0, 6)];
}

} // namespace

SettingsWindow::~SettingsWindow() {
    Close();
}

bool SettingsWindow::IsSystemDarkMode() {
    HKEY hKey = nullptr;
    DWORD val = 0;
    DWORD cb = sizeof(val);
    if (RegOpenKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS && hKey) {
        DWORD type = 0;
        if (RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, &type, reinterpret_cast<LPBYTE>(&val), &cb) == ERROR_SUCCESS &&
            type == REG_DWORD) {
            RegCloseKey(hKey);
            return (val == 0);
        }
        RegCloseKey(hKey);
    }
    return true;
}

bool SettingsWindow::ResolveIsDarkTheme() const {
    const int mode = m_ctx.config ? m_ctx.config->settingsTheme : 0;
    if (mode == 1) return false;
    if (mode == 2) return true;
    return IsSystemDarkMode();
}

bool SettingsWindow::GetSwitchConfigValue(int slot) const {
    if (!m_ctx.config) return false;
    switch (slot) {
    case 0: return m_autoStartCached;
    case 1: return m_ctx.config->hoverExpand;
    case 2: return m_ctx.config->hideInFullscreen;
    case 3: return m_ctx.config->enableNotifications;
    case 4: return m_ctx.config->showTranslation;
    case 5: return m_ctx.config->coverGlow;
    case 6: return m_ctx.config->showCalendarSchedule;
    case 7: return m_ctx.config->drawerAutoOpenPage;
    case 8: return m_ctx.config->enableClipboardSync;
    case 9: return m_ctx.config->showIdleClock;
    default: return false;
    }
}

void SettingsWindow::CommitSwitchValue(int slot, bool newVal) {
    if (!m_ctx.config) return;
    const bool oldVal = GetSwitchConfigValue(slot);
    if (slot == 0) {
        if (newVal != oldVal) {
            const bool ok = m_ctx.setAutoStartEnabled ? m_ctx.setAutoStartEnabled(newVal) : Config::SetAutoStartEnabled(newVal);
            if (ok) m_autoStartCached = newVal;
        }
        m_switchPos[0].SetTarget(m_autoStartCached ? 1.0f : 0.0f, 0.24f, 0.80f);
        m_dirty = true;
        return;
    }

    switch (slot) {
    case 1: m_ctx.config->hoverExpand = newVal; break;
    case 2: m_ctx.config->hideInFullscreen = newVal; break;
    case 3: m_ctx.config->enableNotifications = newVal; break;
    case 4: m_ctx.config->showTranslation = newVal; break;
    case 5: m_ctx.config->coverGlow = newVal; break;
    case 6: m_ctx.config->showCalendarSchedule = newVal; break;
    case 7: m_ctx.config->drawerAutoOpenPage = newVal; break;
    case 8: m_ctx.config->enableClipboardSync = newVal; break;
    case 9: m_ctx.config->showIdleClock = newVal; break;
    default: break;
    }

    m_switchPos[static_cast<size_t>(slot)].SetTarget(newVal ? 1.0f : 0.0f, 0.24f, 0.80f);
    if (newVal != oldVal && m_ctx.onConfigChanged) {
        m_ctx.onConfigChanged();
    }
    m_dirty = true;
}

void SettingsWindow::SyncSwitchesFromConfig(bool snap) {
    for (int i = 0; i < static_cast<int>(m_switchPos.size()); ++i) {
        const float t = GetSwitchConfigValue(i) ? 1.0f : 0.0f;
        m_switchPos[static_cast<size_t>(i)].epsilon = 0.002f;
        m_switchPress[static_cast<size_t>(i)].epsilon = 0.003f;
        if (snap) {
            m_switchPos[static_cast<size_t>(i)].Snap(t);
            m_switchPress[static_cast<size_t>(i)].Snap(0.0f);
        } else if (m_dragSwitchSlot != i) {
            m_switchPos[static_cast<size_t>(i)].SetTarget(t, 0.24f, 0.80f);
        }
    }
}

void SettingsWindow::Open(HINSTANCE hInst, SettingsContext ctx) {
    m_hInst = hInst;
    m_ctx = std::move(ctx);
    m_autoStartCached = m_ctx.isAutoStartEnabled ? m_ctx.isAutoStartEnabled() : Config::IsAutoStartEnabled();

    if (m_hwnd && IsWindow(m_hwnd)) {
        g_pingFangDl.notifyHwnd.store(m_hwnd);
        g_betterNcmDl.notifyHwnd.store(m_hwnd);
        RefreshBetterNcmStatus();
        if (m_ctx.onRequestRefreshMediaSources) m_ctx.onRequestRefreshMediaSources();
        if (IsIconic(m_hwnd)) {
            ShowWindow(m_hwnd, SW_RESTORE);
        }
        SetForegroundWindow(m_hwnd);
        SyncSwitchesFromConfig(false);
        CreateFonts(true);
        Render();
        return;
    }

    static bool s_registered = false;
    if (!s_registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = StaticWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
        wc.hIconSm = static_cast<HICON>(LoadImageW(
            hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
        wc.lpszClassName = kSettingsWndClass;
        RegisterClassExW(&wc);
        s_registered = true;
    }

    POINT ptCursor{};
    GetCursorPos(&ptCursor);
    HMONITOR mon = MonitorFromPoint(ptCursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        mi.rcWork = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }

    UINT dpiX = 96, dpiY = 96;
    HMODULE shcore = GetModuleHandleW(L"shcore.dll");
    if (shcore) {
        using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"));
        if (fn && SUCCEEDED(fn(mon, 0, &dpiX, &dpiY)) && dpiX > 0) {
            m_dpi = static_cast<float>(dpiX);
        }
    }

    const float scale = m_dpi / 96.0f;
    const float totalDipW = m_bodyW + 2.0f * m_shadowPad;
    const float totalDipH = m_bodyH + 2.0f * m_shadowPad;
    const int winW = static_cast<int>(std::lround(totalDipW * scale));
    const int winH = static_cast<int>(std::lround(totalDipH * scale));
    const int winX = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - winW) / 2;
    const int winY = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - winH) / 2;

    if (static_cast<int>(m_category) >= static_cast<int>(Category::Count)) {
        m_category = Category::General;
    }

    m_scrollY = 0.0f;
    m_scrollTarget = 0.0f;
    m_maxScrollY = 0.0f;
    m_scrollbarAlpha = 0.0f;
    m_hoveredKind = HitKind::None;
    m_pressedKind = HitKind::None;
    m_dragSwitchSlot = -1;
    m_switchWasDragged = false;
    m_editTarget = EditTarget::None;
    m_editBuf.clear();
    m_imeComp.clear();
    m_isPinned = false;
    m_inTrafficGroup = false;
    m_confirmModal = ConfirmModalKind::None;
    m_confirmDeleteSpring.epsilon = 0.002f;
    m_confirmDeleteSpring.Snap(0.0f);
    m_trafficGroupSpring.epsilon = 0.002f;
    m_trafficGroupSpring.Snap(0.0f);
    for (auto& ds : m_trafficDotSpring) {
        ds.epsilon = 0.002f;
        ds.Snap(1.0f);
    }
    m_pinStateSpring.epsilon = 0.002f;
    m_pinStateSpring.Snap(0.0f);

    const bool dark = ResolveIsDarkTheme();
    m_darkTarget = dark ? 1.0f : 0.0f;
    m_darkMix = m_darkTarget;
    SyncSwitchesFromConfig(true);

    m_hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_APPWINDOW,
        kSettingsWndClass,
        L"Wacove 偏好设置",
        WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU,
        winX, winY, winW, winH,
        nullptr, nullptr, hInst, this
    );
    if (!m_hwnd) {
        Log::Error(L"Failed to create layered SettingsWindow");
        return;
    }

    CreateLayeredSurface(static_cast<uint32_t>(winW), static_cast<uint32_t>(winH));
    EnsureDeviceResources();
    g_pingFangDl.notifyHwnd.store(m_hwnd);
    g_betterNcmDl.notifyHwnd.store(m_hwnd);
    RefreshBetterNcmStatus();
    if (m_ctx.onRequestRefreshMediaSources) {
        m_ctx.onRequestRefreshMediaSources();
    }
    Render();

    ShowWindow(m_hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(m_hwnd);
}

void SettingsWindow::Close() {
    if (m_hwnd) {
        HWND h = m_hwnd;
        if (g_pingFangDl.notifyHwnd.load() == h) {
            g_pingFangDl.notifyHwnd.store(nullptr);
        }
        if (g_betterNcmDl.notifyHwnd.load() == h) {
            g_betterNcmDl.notifyHwnd.store(nullptr);
        }
        m_hwnd = nullptr;
        if (IsWindow(h)) {
            DestroyWindow(h);
        }
    }
    m_confirmModal = ConfirmModalKind::None;
    ReleaseAllResources();
}

void SettingsWindow::NotifyDynamicDataChanged(bool isHigherBand, int activeReminders, int scheduledReminders, int completedHistory) {
    m_ctx.isHigherBand = isHigherBand;
    m_ctx.activeReminderCount = activeReminders;
    m_ctx.scheduledReminderCount = scheduledReminders;
    m_ctx.completedHistoryCount = completedHistory;
    if (completedHistory <= 0 && m_confirmModal == ConfirmModalKind::ClearReminderHistory) {
        m_confirmModal = ConfirmModalKind::None;
        m_confirmDeleteSpring.SetTarget(0.0f, 0.18f, 0.86f);
    }
    if (m_hwnd) {
        m_autoStartCached = m_ctx.isAutoStartEnabled ? m_ctx.isAutoStartEnabled() : Config::IsAutoStartEnabled();
        if (m_dragSwitchSlot != 0) {
            m_switchPos[0].SetTarget(m_autoStartCached ? 1.0f : 0.0f, 0.24f, 0.80f);
        }
        m_dirty = true;
    }
}

void SettingsWindow::NotifyDrawerCountsChanged(int drawerFiles, int pinnedClips) {
    m_ctx.drawerFileCount = drawerFiles;
    m_ctx.pinnedClipCount = pinnedClips;
    if ((drawerFiles <= 0 && m_confirmModal == ConfirmModalKind::ClearDrawerFiles) ||
        (pinnedClips <= 0 && m_confirmModal == ConfirmModalKind::ClearPinnedClips)) {
        m_confirmModal = ConfirmModalKind::None;
        m_confirmDeleteSpring.SetTarget(0.0f, 0.18f, 0.86f);
    }
    if (m_hwnd) {
        m_dirty = true;
    }
}

void SettingsWindow::NotifyMediaSourcesChanged(std::vector<MediaSourceItem> sources) {
    m_ctx.mediaSources = std::move(sources);
    if (m_hwnd) {
        m_dirty = true;
    }
}

bool SettingsWindow::NeedsFrame() const {
    if (!m_hwnd || IsIconic(m_hwnd)) return false;
    if (m_dirty) return true;
    if (std::fabs(m_darkMix - m_darkTarget) > 0.002f) return true;
    if (!m_confirmDeleteSpring.IsSettled()) return true;
    if (!m_trafficGroupSpring.IsSettled() || !m_pinStateSpring.IsSettled()) return true;
    for (const auto& ds : m_trafficDotSpring) {
        if (!ds.IsSettled()) return true;
    }
    if (std::fabs(m_scrollY - m_scrollTarget) > 0.15f) return true;
    if (m_scrollbarAlpha > 0.005f) return true;
    for (size_t i = 0; i < m_switchPos.size(); ++i) {
        if (!m_switchPos[i].IsSettled() || !m_switchPress[i].IsSettled()) return true;
    }
    return false;
}

void SettingsWindow::Frame(float dt) {
    if (!m_hwnd || IsIconic(m_hwnd)) {
        m_dirty = false;
        return;
    }

    m_darkMix = ApproachLinear(m_darkMix, m_darkTarget, 6.8f, dt);
    m_confirmDeleteSpring.Step(dt);
    m_trafficGroupSpring.Step(dt);
    for (auto& ds : m_trafficDotSpring) {
        ds.Step(dt);
    }
    m_pinStateSpring.Step(dt);

    const float scrollDiff = m_scrollTarget - m_scrollY;
    if (std::fabs(scrollDiff) > 0.1f) {
        m_scrollY += scrollDiff * std::min(1.0f, dt * 18.0f);
    } else {
        m_scrollY = m_scrollTarget;
    }

    if (m_scrollbarAlpha > 0.0f && (GetTickCount64() - m_lastScrollTickMs) > 750) {
        m_scrollbarAlpha = std::max(0.0f, m_scrollbarAlpha - dt * 3.4f);
    }

    for (size_t i = 0; i < m_switchPos.size(); ++i) {
        m_switchPos[i].Step(dt);
        m_switchPress[i].Step(dt);
    }

    m_dirty = false;
    Render();
}

bool SettingsWindow::CreateLayeredSurface(uint32_t pxW, uint32_t pxH) {
    ReleaseLayeredSurface();
    m_pixelW = std::max(pxW, 1u);
    m_pixelH = std::max(pxH, 1u);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(m_pixelW);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(m_pixelH);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    m_dib = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &m_dibBits, nullptr, 0);
    if (!m_dib || !m_dibBits) {
        ReleaseLayeredSurface();
        return false;
    }
    m_memDC = CreateCompatibleDC(nullptr);
    if (!m_memDC) {
        ReleaseLayeredSurface();
        return false;
    }
    m_oldBmp = SelectObject(m_memDC, m_dib);
    return true;
}

void SettingsWindow::ReleaseLayeredSurface() {
    m_brush.Reset();
    m_dc.Reset();
    m_dcRT.Reset();
    for (auto& ic : m_catIcons) ic.Reset();
    m_aboutHeroBmp.Reset();
    m_mediaAppBitmaps.clear();

    if (m_memDC) {
        if (m_oldBmp) {
            SelectObject(m_memDC, m_oldBmp);
            m_oldBmp = nullptr;
        }
        DeleteDC(m_memDC);
        m_memDC = nullptr;
    }
    if (m_dib) {
        DeleteObject(m_dib);
        m_dib = nullptr;
    }
    m_dibBits = nullptr;
}

bool SettingsWindow::EnsureDeviceResources() {
    if (!m_hwnd || !m_memDC) return false;

    if (!m_d2dFactory) {
        D2D1_FACTORY_OPTIONS opts{};
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts, &m_d2dFactory))) {
            return false;
        }
    }
    if (!m_dwrite) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf())))) {
            return false;
        }
    }
    if (!m_roundStroke) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        m_d2dFactory->CreateStrokeStyle(props, nullptr, 0, &m_roundStroke);
    }
    if (!m_fmtHeader) {
        CreateFonts();
    }
    if (!m_dcRT) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            m_dpi, m_dpi
        );
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, &m_dcRT))) {
            return false;
        }
        RECT bindRc{ 0, 0, static_cast<LONG>(m_pixelW), static_cast<LONG>(m_pixelH) };
        if (FAILED(m_dcRT->BindDC(m_memDC, &bindRc))) {
            m_dcRT.Reset();
            return false;
        }
        m_dcRT.As(&m_dc);
        m_dcRT->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        m_dcRT->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        m_dcRT->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &m_brush);
        LoadIconBitmaps();
    }
    return (m_dcRT != nullptr && m_brush != nullptr);
}

bool SettingsWindow::HasFontFamily(const wchar_t* familyName, bool checkForUpdates) const {
    if (!m_dwrite) return false;
    Microsoft::WRL::ComPtr<IDWriteFontCollection> coll;
    if (FAILED(m_dwrite->GetSystemFontCollection(&coll, checkForUpdates ? TRUE : FALSE)) || !coll) return false;
    UINT32 idx = 0;
    BOOL exists = FALSE;
    return SUCCEEDED(coll->FindFamilyName(familyName, &idx, &exists)) && (exists == TRUE);
}

bool SettingsWindow::DetectPingFangInstalled(bool checkForUpdates) const {
    static constexpr const wchar_t* kPingFangCandidates[] = {
        L"PingFang UI SC",
        L"PingFang SC",
        L"苹方-简",
        L"PingFang UI TC",
        L"PingFang TC"
    };
    bool first = checkForUpdates;
    for (const wchar_t* cand : kPingFangCandidates) {
        if (HasFontFamily(cand, first)) {
            return true;
        }
        first = false;
    }
    return false;
}

std::wstring SettingsWindow::ResolveProjectFontFamily(bool checkForUpdates) const {
    static constexpr const wchar_t* kPingFangCandidates[] = {
        L"PingFang UI SC",
        L"PingFang SC",
        L"苹方-简",
        L"PingFang UI TC",
        L"PingFang TC"
    };
    const bool preferPingFang = !m_ctx.config || m_ctx.config->usePingFang;
    if (preferPingFang) {
        bool first = checkForUpdates;
        for (const wchar_t* cand : kPingFangCandidates) {
            if (HasFontFamily(cand, first)) {
                return cand;
            }
            first = false;
        }
    }
    if (HasFontFamily(L"Segoe UI Variable Text", false)) {
        return L"Segoe UI Variable Text";
    }
    return L"Segoe UI";
}

float SettingsWindow::MeasureTextWidth(const std::wstring& text, IDWriteTextFormat* fmt) const {
    if (!m_dwrite || !fmt || text.empty()) return 0.0f;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(m_dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, 2000.0f, 64.0f, &layout)) || !layout) {
        return 0.0f;
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TEXT_METRICS tm{};
    if (FAILED(layout->GetMetrics(&tm))) return 0.0f;
    return tm.widthIncludingTrailingWhitespace;
}

bool SettingsWindow::CreateFonts(bool checkForUpdates) {
    if (!m_dwrite) return false;
    m_hasPingFangInstalled = DetectPingFangInstalled(checkForUpdates);
    m_ctx.hasPingFangFont = m_hasPingFangInstalled;
    m_fontFamily = ResolveProjectFontFamily(false);

    // Follow Notch fontWeightTier (0=细体, 1=常规, 2=适中, 3=中粗[默认], 4=粗体)
    const int tier = std::clamp(m_ctx.config ? m_ctx.config->fontWeightTier : 3, 0, 4);
    static constexpr DWRITE_FONT_WEIGHT kSecWeights[5] = {
        DWRITE_FONT_WEIGHT_LIGHT,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_WEIGHT_SEMI_BOLD
    };
    static constexpr DWRITE_FONT_WEIGHT kPriWeights[5] = {
        DWRITE_FONT_WEIGHT_LIGHT,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_WEIGHT_BOLD
    };
    static constexpr DWRITE_FONT_WEIGHT kEmphWeights[5] = {
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_WEIGHT_BOLD,
        DWRITE_FONT_WEIGHT_EXTRA_BOLD
    };
    static constexpr DWRITE_FONT_WEIGHT kHeroWeights[5] = {
        DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_WEIGHT_BOLD,
        DWRITE_FONT_WEIGHT_BOLD,
        DWRITE_FONT_WEIGHT_HEAVY
    };

    const DWRITE_FONT_WEIGHT wSec  = kSecWeights[tier];
    const DWRITE_FONT_WEIGHT wPri  = kPriWeights[tier];
    const DWRITE_FONT_WEIGHT wEmph = kEmphWeights[tier];
    const DWRITE_FONT_WEIGHT wHero = kHeroWeights[tier];

    auto makeFmt = [&](float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT hAlign,
                       DWRITE_PARAGRAPH_ALIGNMENT vAlign, bool wrap,
                       Microsoft::WRL::ComPtr<IDWriteTextFormat>& out) {
        out.Reset();
        if (SUCCEEDED(m_dwrite->CreateTextFormat(
                m_fontFamily.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &out)) && out) {
            out->SetTextAlignment(hAlign);
            out->SetParagraphAlignment(vAlign);
            out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    };

    makeFmt(16.0f, wHero, DWRITE_TEXT_ALIGNMENT_LEADING,  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fmtHeader);
    makeFmt(13.0f, wEmph, DWRITE_TEXT_ALIGNMENT_LEADING,  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fmtSection);
    makeFmt(13.0f, wPri,  DWRITE_TEXT_ALIGNMENT_LEADING,  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fmtNav);
    makeFmt(13.0f, wEmph, DWRITE_TEXT_ALIGNMENT_LEADING,  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fmtNavSelected);
    makeFmt(13.0f, wPri,  DWRITE_TEXT_ALIGNMENT_LEADING,  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fmtRowTitle);
    makeFmt(12.5f, wSec,  DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fmtRowValue);
    makeFmt(12.0f, wPri,  DWRITE_TEXT_ALIGNMENT_CENTER,   DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fmtControl);
    makeFmt(12.0f, wEmph, DWRITE_TEXT_ALIGNMENT_CENTER,   DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fmtControlBold);
    makeFmt(11.5f, wSec,  DWRITE_TEXT_ALIGNMENT_LEADING,  DWRITE_PARAGRAPH_ALIGNMENT_NEAR,   true,  m_fmtFootnote);
    makeFmt(17.5f, wHero, DWRITE_TEXT_ALIGNMENT_LEADING,  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fmtHeroTitle);
    return true;
}

D2D1_RECT_F SettingsWindow::SnapSquareIconRect(float cxDip, float cyDip, UINT targetPx) const {
    const float scale = m_dpi / 96.0f;
    const float leftPx = std::round(cxDip * scale - static_cast<float>(targetPx) * 0.5f);
    const float topPx  = std::round(cyDip * scale - static_cast<float>(targetPx) * 0.5f);
    return D2D1::RectF(
        leftPx / scale,
        topPx / scale,
        (leftPx + static_cast<float>(targetPx)) / scale,
        (topPx + static_cast<float>(targetPx)) / scale
    );
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> SettingsWindow::LoadPngResourceScaled(
    IWICImagingFactory* wic,
    UINT resId,
    UINT targetPx,
    float sharpenAmount,
    bool addSubtleRim
) {
    if (!wic || !m_dcRT || targetPx == 0) return nullptr;

    HMODULE hMod = GetModuleHandleW(nullptr);
    HRSRC hRes = FindResourceW(hMod, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hRes) return nullptr;
    const DWORD sz = SizeofResource(hMod, hRes);
    HGLOBAL hGlob = LoadResource(hMod, hRes);
    const void* data = hGlob ? LockResource(hGlob) : nullptr;
    if (!data || sz == 0) return nullptr;

    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return nullptr;
    if (FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<void*>(data)), sz))) return nullptr;

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &dec)) || !dec) return nullptr;

    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return nullptr;

    // Pre-convert to premultiplied 32bpp PBGRA BEFORE progressive Fant downsampling to avoid dark edge halos
    Microsoft::WRL::ComPtr<IWICFormatConverter> convPre;
    if (FAILED(wic->CreateFormatConverter(&convPre)) || !convPre) return nullptr;
    if (FAILED(convPre->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    UINT curW = 0, curH = 0;
    if (FAILED(convPre->GetSize(&curW, &curH)) || curW == 0 || curH == 0) return nullptr;

    // 2-stage progressive Fant (area-integrating) downsample for razor-clean crisp icons
    Microsoft::WRL::ComPtr<IWICBitmapSource> curSrc = convPre;
    while (curW > targetPx * 2u && curH > targetPx * 2u) {
        const UINT midW = std::max<UINT>(targetPx * 2u, curW / 2u);
        const UINT midH = std::max<UINT>(targetPx * 2u, curH / 2u);
        Microsoft::WRL::ComPtr<IWICBitmapScaler> stepScaler;
        if (FAILED(wic->CreateBitmapScaler(&stepScaler)) || !stepScaler ||
            FAILED(stepScaler->Initialize(curSrc.Get(), midW, midH, WICBitmapInterpolationModeFant))) {
            break;
        }
        curSrc = stepScaler;
        curW = midW;
        curH = midH;
    }

    Microsoft::WRL::ComPtr<IWICBitmapScaler> finalScaler;
    if (FAILED(wic->CreateBitmapScaler(&finalScaler)) || !finalScaler) return nullptr;
    if (FAILED(finalScaler->Initialize(curSrc.Get(), targetPx, targetPx, WICBitmapInterpolationModeFant))) {
        return nullptr;
    }

    const UINT stride = targetPx * 4u;
    std::vector<uint8_t> px(static_cast<size_t>(stride) * targetPx);
    if (FAILED(finalScaler->CopyPixels(nullptr, stride, static_cast<UINT>(px.size()), px.data()))) {
        return nullptr;
    }

    // Premultiplied-safe 3x3 micro-contrast unsharp mask (skips alpha edges to prevent halos)
    if (sharpenAmount > 0.01f && targetPx >= 3u) {
        const std::vector<uint8_t> orig = px;
        auto sampleAt = [&](int sx, int sy) -> const uint8_t* {
            sx = std::clamp(sx, 0, static_cast<int>(targetPx) - 1);
            sy = std::clamp(sy, 0, static_cast<int>(targetPx) - 1);
            return orig.data() + (static_cast<size_t>(sy) * targetPx + static_cast<size_t>(sx)) * 4u;
        };
        for (int y = 0; y < static_cast<int>(targetPx); ++y) {
            for (int x = 0; x < static_cast<int>(targetPx); ++x) {
                const uint8_t* c = sampleAt(x, y);
                const uint8_t a = c[3];
                if (a <= 24) continue;

                float sumB = 0.0f, sumG = 0.0f, sumR = 0.0f;
                int weightSum = 0;
                static constexpr int kW[3][3] = { { 1, 2, 1 }, { 2, 4, 2 }, { 1, 2, 1 } };
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const uint8_t* nb = sampleAt(x + dx, y + dy);
                        if (nb[3] <= 24) continue;
                        const int w = kW[dy + 1][dx + 1];
                        sumB += static_cast<float>(nb[0] * w);
                        sumG += static_cast<float>(nb[1] * w);
                        sumR += static_cast<float>(nb[2] * w);
                        weightSum += w;
                    }
                }
                if (weightSum <= 4) continue;
                const float invW = 1.0f / static_cast<float>(weightSum);
                const float blurB = sumB * invW;
                const float blurG = sumG * invW;
                const float blurR = sumR * invW;
                const float maxC = static_cast<float>(a);

                uint8_t* dstP = px.data() + (static_cast<size_t>(y) * targetPx + static_cast<size_t>(x)) * 4u;
                dstP[0] = static_cast<uint8_t>(std::lround(std::clamp(static_cast<float>(c[0]) + sharpenAmount * (static_cast<float>(c[0]) - blurB), 0.0f, maxC)));
                dstP[1] = static_cast<uint8_t>(std::lround(std::clamp(static_cast<float>(c[1]) + sharpenAmount * (static_cast<float>(c[1]) - blurG), 0.0f, maxC)));
                dstP[2] = static_cast<uint8_t>(std::lround(std::clamp(static_cast<float>(c[2]) + sharpenAmount * (static_cast<float>(c[2]) - blurR), 0.0f, maxC)));
            }
        }
    }

    // Analytical 4x4-supersampled rounded-squircle alpha mask + optional subtle hairline rim for white icons
    const float half = static_cast<float>(targetPx) * 0.5f;
    const float rad = static_cast<float>(targetPx) * 0.228f;
    auto sdRoundBox = [half, rad](float qxIn, float qyIn) -> float {
        const float qx = std::fabs(qxIn) - (half - rad);
        const float qy = std::fabs(qyIn) - (half - rad);
        const float ox = std::max(qx, 0.0f);
        const float oy = std::max(qy, 0.0f);
        return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rad;
    };

    for (UINT y = 0; y < targetPx; ++y) {
        for (UINT x = 0; x < targetPx; ++x) {
            const float cx = static_cast<float>(x) + 0.5f - half;
            const float cy = static_cast<float>(y) + 0.5f - half;
            const float dCenter = sdRoundBox(cx, cy);
            uint8_t* p = px.data() + (static_cast<size_t>(y) * targetPx + static_cast<size_t>(x)) * 4u;

            if (dCenter >= 1.2f) {
                p[0] = p[1] = p[2] = p[3] = 0;
                continue;
            }

            float cov = 1.0f;
            if (dCenter > -1.2f) {
                int inside = 0;
                for (int syi = 0; syi < 4; ++syi) {
                    const float qy = static_cast<float>(y) + (static_cast<float>(syi) + 0.5f) * 0.25f - half;
                    for (int sxi = 0; sxi < 4; ++sxi) {
                        const float qx = static_cast<float>(x) + (static_cast<float>(sxi) + 0.5f) * 0.25f - half;
                        if (sdRoundBox(qx, qy) <= 0.0f) ++inside;
                    }
                }
                cov = static_cast<float>(inside) / 16.0f;
                if (cov < 1.0f) {
                    p[0] = static_cast<uint8_t>(std::lround(p[0] * cov));
                    p[1] = static_cast<uint8_t>(std::lround(p[1] * cov));
                    p[2] = static_cast<uint8_t>(std::lround(p[2] * cov));
                    p[3] = static_cast<uint8_t>(std::lround(p[3] * cov));
                }
            }

            if (addSubtleRim && p[3] > 16) {
                const float distIn = -dCenter;
                if (distIn > 0.25f && distIn < 1.35f) {
                    const float rimBand = 1.0f - std::fabs(distIn - 0.80f) / 0.55f;
                    const float rimA = std::clamp(rimBand, 0.0f, 1.0f) * 0.085f;
                    const float keep = 1.0f - rimA;
                    p[0] = static_cast<uint8_t>(std::lround(p[0] * keep));
                    p[1] = static_cast<uint8_t>(std::lround(p[1] * keep));
                    p[2] = static_cast<uint8_t>(std::lround(p[2] * keep));
                }
            }
        }
    }

    D2D1_BITMAP_PROPERTIES bmpProps = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        m_dpi, m_dpi
    );
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    m_dcRT->CreateBitmap(D2D1::SizeU(targetPx, targetPx), px.data(), stride, &bmpProps, &bmp);
    return bmp;
}

void SettingsWindow::LoadIconBitmaps() {
    for (auto& ic : m_catIcons) ic.Reset();
    m_aboutHeroBmp.Reset();
    if (!m_dcRT) return;

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return;
    }

    const float scale = m_dpi / 96.0f;
    m_badgePx = static_cast<UINT>(std::max(16, static_cast<int>(std::lround(22.5f * scale))));
    m_heroPx  = static_cast<UINT>(std::max(32, static_cast<int>(std::lround(56.0f * scale))));

    m_catIcons[static_cast<size_t>(Category::General)]  = LoadPngResourceScaled(wic.Get(), IDR_SET_GENERAL,  m_badgePx, 0.32f, false);
    m_catIcons[static_cast<size_t>(Category::Media)]    = LoadPngResourceScaled(wic.Get(), IDR_SET_LYRICS,   m_badgePx, 0.32f, false);
    m_catIcons[static_cast<size_t>(Category::Weather)]  = LoadPngResourceScaled(wic.Get(), IDR_SET_WEATHER,  m_badgePx, 0.32f, false);
    m_catIcons[static_cast<size_t>(Category::Schedule)] = LoadPngResourceScaled(wic.Get(), IDR_SET_SCHEDULE, m_badgePx, 0.32f, true);
    m_catIcons[static_cast<size_t>(Category::About)]    = LoadPngResourceScaled(wic.Get(), IDR_SET_ABOUT,    m_badgePx, 0.32f, true);
    m_aboutHeroBmp = LoadPngResourceScaled(wic.Get(), IDR_SET_ABOUT, m_heroPx, 0.18f, true);
}

ID2D1Bitmap* SettingsWindow::EnsureMediaAppBitmap(const MediaSourceItem& item) {
    if (!m_dcRT || !item.iconPixels || item.iconWidth == 0 || item.iconHeight == 0) {
        return nullptr;
    }
    auto it = m_mediaAppBitmaps.find(item.appKey);
    if (it != m_mediaAppBitmaps.end() && it->second) {
        return it->second.Get();
    }
    if (item.iconPixels->size() < static_cast<size_t>(item.iconWidth) * item.iconHeight * 4u) {
        return nullptr;
    }
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f
    );
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    if (SUCCEEDED(m_dcRT->CreateBitmap(
            D2D1::SizeU(item.iconWidth, item.iconHeight),
            item.iconPixels->data(),
            item.iconWidth * 4u,
            &props,
            &bmp)) && bmp) {
        m_mediaAppBitmaps[item.appKey] = bmp;
        return bmp.Get();
    }
    return nullptr;
}

void SettingsWindow::StartPingFangDownloadFlow() {
    if (g_pingFangDl.state.load() == static_cast<int>(FontDlState::Downloading)) {
        return;
    }
    std::wstring chosenFolder;
    if (!PickFolderDialog(m_hwnd, chosenFolder)) {
        return;
    }
    g_pingFangDl.Start(chosenFolder, m_hwnd);
    m_dirty = true;
}

void SettingsWindow::CancelPingFangDownload() {
    g_pingFangDl.Cancel();
    m_dirty = true;
}

bool SettingsWindow::InstallDownloadedPingFang() {
    const std::wstring srcPath = g_pingFangDl.GetSavedPath();
    if (srcPath.empty() || GetFileAttributesW(srcPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        g_pingFangDl.state.store(static_cast<int>(FontDlState::Idle));
        m_dirty = true;
        return false;
    }

    // Standard Windows 10/11 Per-User Font Installation (zero UAC elevation required)
    std::wstring installPath = srcPath;
    PWSTR localAppData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        const std::wstring fontsDir = std::wstring(localAppData) + L"\\Microsoft\\Windows\\Fonts";
        CoTaskMemFree(localAppData);
        SHCreateDirectoryExW(nullptr, fontsDir.c_str(), nullptr);

        std::wstring fileName = L"PingFangUI.ttc";
        const size_t sl = srcPath.find_last_of(L"\\/");
        if (sl != std::wstring::npos && sl + 1 < srcPath.size()) {
            fileName = srcPath.substr(sl + 1);
        }
        const std::wstring candidateDest = fontsDir + L"\\" + fileName;
        if (_wcsicmp(srcPath.c_str(), candidateDest.c_str()) != 0) {
            if (CopyFileW(srcPath.c_str(), candidateDest.c_str(), FALSE) ||
                GetFileAttributesW(candidateDest.c_str()) != INVALID_FILE_ATTRIBUTES) {
                installPath = candidateDest;
            }
        } else {
            installPath = candidateDest;
        }
    }

    HKEY hKey = nullptr;
    if (RegCreateKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts",
            0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) == ERROR_SUCCESS && hKey) {
        const DWORD cb = static_cast<DWORD>((installPath.size() + 1) * sizeof(wchar_t));
        RegSetValueExW(hKey, L"PingFang UI (TrueType)", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(installPath.c_str()), cb);
        RegCloseKey(hKey);
    }

    AddFontResourceW(installPath.c_str());
    SendNotifyMessageW(HWND_BROADCAST, WM_FONTCHANGE, 0, 0);

    if (m_ctx.config) {
        m_ctx.config->usePingFang = true;
    }
    CreateFonts(true);
    if (m_hasPingFangInstalled) {
        g_pingFangDl.state.store(static_cast<int>(FontDlState::Idle));
    }
    if (m_ctx.onFontInstalled) {
        m_ctx.onFontInstalled();
    } else if (m_ctx.onConfigChanged) {
        m_ctx.onConfigChanged();
    }
    m_dirty = true;
    return m_hasPingFangInstalled;
}

void SettingsWindow::RefreshBetterNcmStatus() {
    DetectBetterNcmEnvironment(m_hasBetterNcmDir, m_hasInfLinkPlugin);
}

void SettingsWindow::StartBetterNcmDownloadFlow() {
    if (g_betterNcmDl.state.load() == static_cast<int>(BetterNcmDlState::Downloading)) {
        return;
    }
    g_betterNcmDl.Start(m_hwnd);
    m_dirty = true;
}

void SettingsWindow::CancelBetterNcmDownload() {
    g_betterNcmDl.Cancel();
    m_dirty = true;
}

bool SettingsWindow::LaunchBetterNcmInstaller() {
    const std::wstring exePath = g_betterNcmDl.GetSavedPath();
    if (exePath.empty() || GetFileAttributesW(exePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        StartBetterNcmDownloadFlow();
        return false;
    }
    std::wstring workDir;
    const size_t sl = exePath.find_last_of(L"\\/");
    if (sl != std::wstring::npos) {
        workDir = exePath.substr(0, sl);
    }
    const HINSTANCE res = ShellExecuteW(
        m_hwnd,
        L"open",
        exePath.c_str(),
        nullptr,
        workDir.empty() ? nullptr : workDir.c_str(),
        SW_SHOWNORMAL
    );
    const bool ok = (reinterpret_cast<INT_PTR>(res) > 32);
    g_betterNcmDl.state.store(static_cast<int>(ok ? BetterNcmDlState::Launched : BetterNcmDlState::LaunchFailed));
    if (!ok) {
        Log::Warn(L"BetterNCM-Installer launch failed (code=%lld)", static_cast<long long>(reinterpret_cast<INT_PTR>(res)));
    }
    m_dirty = true;
    return ok;
}

void SettingsWindow::ReleaseAllResources() {
    ReleaseLayeredSurface();
    m_roundStroke.Reset();
    m_fmtHeader.Reset();
    m_fmtSection.Reset();
    m_fmtNav.Reset();
    m_fmtNavSelected.Reset();
    m_fmtRowTitle.Reset();
    m_fmtRowValue.Reset();
    m_fmtControl.Reset();
    m_fmtControlBold.Reset();
    m_fmtFootnote.Reset();
    m_fmtHeroTitle.Reset();
    m_dwrite.Reset();
    m_d2dFactory.Reset();

    m_hits.clear();
    m_hits.shrink_to_fit();
    m_editBuf.clear();
    m_editBuf.shrink_to_fit();
    m_imeComp.clear();
    m_imeComp.shrink_to_fit();
    m_editTarget = EditTarget::None;
    m_dragSwitchSlot = -1;

    SetProcessWorkingSetSizeEx(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> SettingsWindow::CreateSquircleGeometry(const D2D1_RECT_F& rect, float radius) const {
    if (!m_d2dFactory) return nullptr;
    const float w = rect.right - rect.left;
    const float h = rect.bottom - rect.top;
    if (w <= 0.5f || h <= 0.5f) return nullptr;

    const AppleCornerSpec spec = SolveAppleCorner(radius, 0.5f * std::min(w, h));
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(m_d2dFactory->CreatePathGeometry(&geo)) || !geo || FAILED(geo->Open(&sink)) || !sink) {
        return nullptr;
    }

    const float s = spec.shoulder;
    sink->BeginFigure(D2D1::Point2F(rect.left + s, rect.top), D2D1_FIGURE_BEGIN_FILLED);

    // Top-right corner
    sink->AddLine(D2D1::Point2F(rect.right - s, rect.top));
    AppendAppleCorner(sink.Get(), D2D1::Point2F(rect.right, rect.top),
                      D2D1::Point2F(-1.0f, 0.0f), D2D1::Point2F(0.0f, 1.0f), spec);

    // Bottom-right corner
    sink->AddLine(D2D1::Point2F(rect.right, rect.bottom - s));
    AppendAppleCorner(sink.Get(), D2D1::Point2F(rect.right, rect.bottom),
                      D2D1::Point2F(0.0f, -1.0f), D2D1::Point2F(-1.0f, 0.0f), spec);

    // Bottom-left corner
    sink->AddLine(D2D1::Point2F(rect.left + s, rect.bottom));
    AppendAppleCorner(sink.Get(), D2D1::Point2F(rect.left, rect.bottom),
                      D2D1::Point2F(1.0f, 0.0f), D2D1::Point2F(0.0f, -1.0f), spec);

    // Top-left corner
    sink->AddLine(D2D1::Point2F(rect.left, rect.top + s));
    AppendAppleCorner(sink.Get(), D2D1::Point2F(rect.left, rect.top),
                      D2D1::Point2F(0.0f, 1.0f), D2D1::Point2F(1.0f, 0.0f), spec);

    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return nullptr;
    return geo;
}

void SettingsWindow::FillSquircle(const D2D1_RECT_F& rect, float radius, D2D1_COLOR_F color) {
    if (auto geo = CreateSquircleGeometry(rect, radius)) {
        m_dcRT->FillGeometry(geo.Get(), Brush(color));
    } else {
        m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), Brush(color));
    }
}

void SettingsWindow::DrawSquircle(const D2D1_RECT_F& rect, float radius, D2D1_COLOR_F color, float strokeWidth) {
    if (auto geo = CreateSquircleGeometry(rect, radius)) {
        m_dcRT->DrawGeometry(geo.Get(), Brush(color), strokeWidth);
    } else {
        m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), Brush(color), strokeWidth);
    }
}

ID2D1SolidColorBrush* SettingsWindow::Brush(D2D1_COLOR_F color) {
    if (m_brush) m_brush->SetColor(color);
    return m_brush.Get();
}

void SettingsWindow::DrawOuterShadow(const D2D1_RECT_F& body, float dark) {
    // Wide, silky, borderless macOS window drop shadow (no harsh dark wire outline)
    constexpr int kPasses = 14;
    const float perPassBase = 0.017f + 0.013f * dark;
    for (int i = kPasses; i >= 1; --i) {
        const float t = static_cast<float>(i) / static_cast<float>(kPasses);
        const float spread = 1.0f + 20.5f * (t * t);
        const float yOff = 1.0f + 6.5f * t;
        const float falloff = (1.0f - 0.65f * t);
        const D2D1_RECT_F sh = D2D1::RectF(
            body.left - spread * 0.86f,
            body.top - spread * 0.52f + yOff,
            body.right + spread * 0.86f,
            body.bottom + spread * 0.96f + yOff
        );
        FillSquircle(sh, 24.0f + spread * 0.72f, D2D1::ColorF(0.0f, 0.0f, 0.0f, perPassBase * falloff));
    }
}

void SettingsWindow::Render() {
    if (!EnsureDeviceResources() || !m_hwnd) return;

    const float dark = std::clamp(m_darkMix, 0.0f, 1.0f);
    m_hits.clear();

    const D2D1_RECT_F body = D2D1::RectF(
        m_shadowPad, m_shadowPad,
        m_shadowPad + m_bodyW, m_shadowPad + m_bodyH
    );

    m_dcRT->BeginDraw();
    m_dcRT->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    DrawOuterShadow(body, dark);

    // Clip entire window interior to exact 1:1 Apple R=24.0 DIP G2-continuous squircle
    auto outerGeo = CreateSquircleGeometry(body, 24.0f);
    if (outerGeo && m_dc) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            body, outerGeo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(), 1.0f, nullptr, D2D1_LAYER_OPTIONS1_NONE);
        m_dc->PushLayer(lp, nullptr);
    }

    // 1:1 macOS Tahoe main window canvas: PURE #FFFFFF in Light mode, #1E1E22 in Dark mode
    m_dcRT->FillRectangle(body, Brush(LerpColor(HexRgba(0xFFFFFF), HexRgba(0x1E1E22), dark)));

    const float rightLeft = body.left + kSidebarInset + kSidebarCardW;
    DrawContentPane(body, rightLeft, dark);
    DrawSidebar(body, dark);

    if (m_confirmModal != ConfirmModalKind::None || m_confirmDeleteSpring.value > 0.005f) {
        DrawDeleteConfirmSheet(body, dark);
    }

    if (outerGeo && m_dc) {
        m_dc->PopLayer();
    }

    // Imperceptible 0.03 hairline in Light mode (no gray wire outline!), crisp subtle glass rim in Dark mode
    const D2D1_COLOR_F outerRim = LerpColor(D2D1::ColorF(0, 0, 0, 0.032f), D2D1::ColorF(1, 1, 1, 0.12f), dark);
    DrawSquircle(body, 24.0f, outerRim, 0.85f);

    const HRESULT hr = m_dcRT->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        m_brush.Reset();
        m_dc.Reset();
        m_dcRT.Reset();
        m_dirty = true;
        return;
    }

    // Present per-pixel alpha layered frame to DWM
    POINT ptSrc{ 0, 0 };
    SIZE szWin{ static_cast<LONG>(m_pixelW), static_cast<LONG>(m_pixelH) };
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(m_hwnd, nullptr, nullptr, &szWin, m_memDC, &ptSrc, 0, &bf, ULW_ALPHA);
}

void SettingsWindow::DrawSidebar(const D2D1_RECT_F& body, float dark) {
    // Exact 1:1 macOS Tahoe floating parent sidebar card:
    //   - Fill: #FAFAFA (RGB 250,250,250 neutral snow-frost, zero purple tint) in Light / #25252A in Dark
    //   - Edge: pure #FFFFFF specular rim (NO dark pencil border line!)
    //   - Shadow: wide 22 DIP silky cushion peaking at RGB 240 (6% cumulative alpha) fading smoothly into #FFFFFF
    const D2D1_RECT_F sideCard = D2D1::RectF(
        body.left + kSidebarInset,
        body.top + kSidebarInset,
        body.left + kSidebarInset + kSidebarCardW,
        body.bottom - kSidebarInset
    );

    constexpr int kSidePasses = 14;
    // Calibrated so cumulative alpha right outside sideCard.right equals ~0.060 (RGB 255 -> 240..255 over 22 DIP)
    const float passAlpha = (0.0052f + 0.014f * dark);
    for (int i = kSidePasses; i >= 1; --i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSidePasses);
        const float sp = 1.0f + 21.0f * (t * t);
        const float wgt = (1.15f - 0.55f * t);
        const D2D1_RECT_F sh = D2D1::RectF(
            sideCard.left - sp * 0.35f,
            sideCard.top - sp * 0.30f + 1.0f,
            sideCard.right + sp,
            sideCard.bottom + sp * 0.55f + 1.2f
        );
        FillSquircle(sh, 18.5f + sp * 0.55f, D2D1::ColorF(0.0f, 0.0f, 0.0f, passAlpha * wgt));
    }

    // Pure neutral #FAFAFA snow-frost parent card (Light) / #25252A (Dark)
    FillSquircle(sideCard, 18.5f, LerpColor(HexRgba(0xFAFAFA), HexRgba(0x25252A), dark));

    // Crisp pure white specular glass rim (Light: #FFFFFF; Dark: thin translucent diagonal glass sheen) — NO dark gray border!
    const D2D1_RECT_F specRc = D2D1::RectF(
        sideCard.left + 0.5f, sideCard.top + 0.5f,
        sideCard.right - 0.5f, sideCard.bottom - 0.5f
    );
    if (auto specGeo = CreateSquircleGeometry(specRc, 18.0f)) {
        D2D1_GRADIENT_STOP stops[3] = {
            { 0.0f,  LerpColor(D2D1::ColorF(1, 1, 1, 1.00f), D2D1::ColorF(1, 1, 1, 0.17f), dark) },
            { 0.55f, LerpColor(D2D1::ColorF(1, 1, 1, 0.96f), D2D1::ColorF(1, 1, 1, 0.08f), dark) },
            { 1.0f,  LerpColor(D2D1::ColorF(1, 1, 1, 0.90f), D2D1::ColorF(1, 1, 1, 0.04f), dark) }
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> specBrush;
        if (SUCCEEDED(m_dcRT->CreateGradientStopCollection(stops, 3, &coll)) &&
            SUCCEEDED(m_dcRT->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(specRc.left, specRc.top),
                    D2D1::Point2F(specRc.right, specRc.bottom)),
                coll.Get(), &specBrush))) {
            m_dcRT->DrawGeometry(specGeo.Get(), specBrush.Get(), 1.15f);
        }
    }

    DrawTrafficLights(sideCard, dark);

    // Grouped Sidebar Categories (Core / Components / About) — pure instant macOS selection
    constexpr float kRowH = 32.0f;
    constexpr float kRowStep = 35.0f;
    constexpr float kGroupGap = 16.0f;
    float curY = sideCard.top + 52.0f;

    struct SidebarEntry {
        Category cat;
        bool newGroup;
    };
    static constexpr SidebarEntry kSidebarOrder[] = {
        { Category::General,    false },
        { Category::Appearance, false },
        { Category::Media,      true  },
        { Category::Weather,    false },
        { Category::Schedule,   false },
        { Category::Drawer,     false },
        { Category::About,      true  }
    };

    for (const auto& entry : kSidebarOrder) {
        if (entry.newGroup) {
            curY += kGroupGap;
        }
        const Category cat = entry.cat;
        const int catIdx = static_cast<int>(cat);
        const bool selected = (m_category == cat);

        const D2D1_RECT_F rowRect = D2D1::RectF(sideCard.left + 8.0f, curY, sideCard.right - 8.0f, curY + kRowH);
        m_hits.push_back(HitBox{ HitKind::NavCategory, catIdx, rowRect, {}, false });

        if (selected) {
            // Exact Apple Blue selection capsule from Image 1
            FillSquircle(rowRect, 8.5f, LerpColor(HexRgba(0x0067E6), HexRgba(0x0A84FF), dark));
        }

        const float cy = (rowRect.top + rowRect.bottom) * 0.5f;
        const D2D1_RECT_F iconRect = SnapSquareIconRect(rowRect.left + 19.0f, cy, m_badgePx);
        DrawCategoryIcon(cat, iconRect);

        const D2D1_RECT_F textRect = D2D1::RectF(iconRect.right + 9.0f, rowRect.top, rowRect.right - 8.0f, rowRect.bottom);
        const D2D1_COLOR_F textCol = selected
            ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)
            : LerpColor(HexRgba(0x2B2B2E, 0.92f), HexRgba(0xEBEBF0, 0.92f), dark);
        IDWriteTextFormat* fmt = selected ? m_fmtNavSelected.Get() : m_fmtNav.Get();
        const wchar_t* label = CategoryTitle(catIdx);
        m_dcRT->DrawTextW(label, static_cast<UINT32>(wcslen(label)), fmt, textRect, Brush(textCol), D2D1_DRAW_TEXT_OPTIONS_CLIP);

        curY += kRowStep;
    }
}

void SettingsWindow::DrawTrafficLights(const D2D1_RECT_F& sideCard, float dark) {
    // Pure, borderless-candy macOS traffic lights (no muddy dark outline; clean solid dots at rest; crisp pin glyph on hover)
    const float groupMix = std::clamp(m_trafficGroupSpring.value, -0.08f, 1.28f);
    const float groupVis = std::clamp(m_trafficGroupSpring.value, 0.0f, 1.0f);

    constexpr float kBaseRadius = 6.55f;
    const float cy = sideCard.top + 19.5f;
    const float step = 21.5f + 2.3f * std::max(0.0f, groupMix);
    const float cx[3] = { sideCard.left + 19.5f, sideCard.left + 19.5f + step, sideCard.left + 19.5f + 2.0f * step };
    constexpr HitKind kKinds[3] = { HitKind::TrafficClose, HitKind::TrafficMinimize, HitKind::TrafficPin };
    constexpr uint32_t kActiveFill[3] = { 0xFF5F57, 0xFEBC2E, 0x28C840 };

    const D2D1_COLOR_F inactiveFill = LerpColor(HexRgba(0xDCDCE0), HexRgba(0x3E3E44), dark);

    for (int i = 0; i < 3; ++i) {
        const float dotScale = m_trafficDotSpring[static_cast<size_t>(i)].value;
        const float r = std::max(4.0f, kBaseRadius * (1.0f + 0.19f * groupMix) * dotScale);
        const D2D1_RECT_F hitRc = D2D1::RectF(cx[i] - 11.2f, cy - 11.2f, cx[i] + 11.2f, cy + 11.2f);
        m_hits.push_back(HitBox{ kKinds[i], i, hitRc, {}, true });

        const float colorActive = (m_isActiveWindow || (i == 2 && m_isPinned)) ? 1.0f : groupVis;
        D2D1_COLOR_F fillCol = LerpColor(inactiveFill, HexRgba(kActiveFill[i]), colorActive);
        if (m_pressedKind == kKinds[i]) {
            fillCol.r *= 0.86f;
            fillCol.g *= 0.86f;
            fillCol.b *= 0.86f;
        }

        const D2D1_ELLIPSE el = D2D1::Ellipse(D2D1::Point2F(cx[i], cy), r, r);
        m_dcRT->FillEllipse(el, Brush(fillCol));
        // Whisper-faint 4% hairline (never a dark muddy ring!)
        m_dcRT->DrawEllipse(el, Brush(D2D1::ColorF(0, 0, 0, 0.045f)), 0.5f);

        const float s = r / 6.2f;
        if (i == 0 && groupVis > 0.02f) {
            const float d = 2.25f * s;
            auto* b = Brush(HexRgba(0x5A0804, 0.85f * groupVis));
            m_dcRT->DrawLine(D2D1::Point2F(cx[0] - d, cy - d), D2D1::Point2F(cx[0] + d, cy + d), b, 1.30f * s, m_roundStroke.Get());
            m_dcRT->DrawLine(D2D1::Point2F(cx[0] + d, cy - d), D2D1::Point2F(cx[0] - d, cy + d), b, 1.30f * s, m_roundStroke.Get());
        } else if (i == 1 && groupVis > 0.02f) {
            const float d = 2.75f * s;
            auto* b = Brush(HexRgba(0x8C4D00, 0.88f * groupVis));
            m_dcRT->DrawLine(D2D1::Point2F(cx[1] - d, cy), D2D1::Point2F(cx[1] + d, cy), b, 1.35f * s, m_roundStroke.Get());
        } else if (i == 2) {
            const float pinMix = std::clamp(m_pinStateSpring.value, 0.0f, 1.0f);
            const float pinAlpha = std::clamp(std::max(groupVis, pinMix * 0.94f), 0.0f, 1.0f);
            if (pinAlpha > 0.02f) {
                const float deg = 38.0f * (1.0f - m_pinStateSpring.value);
                D2D1_MATRIX_3X2_F prevTf{};
                m_dcRT->GetTransform(&prevTf);
                m_dcRT->SetTransform(D2D1::Matrix3x2F::Rotation(deg, D2D1::Point2F(cx[2], cy)) * prevTf);

                auto* pb = Brush(HexRgba(0x004A0D, 0.92f * pinAlpha));
                m_dcRT->DrawLine(D2D1::Point2F(cx[2] - 1.8f * s, cy - 2.6f * s),
                                 D2D1::Point2F(cx[2] + 1.8f * s, cy - 2.6f * s), pb, 1.25f * s, m_roundStroke.Get());
                m_dcRT->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(cx[2] - 1.25f * s, cy - 2.4f * s, cx[2] + 1.25f * s, cy + 0.4f * s), 0.6f * s, 0.6f * s), pb);
                m_dcRT->DrawLine(D2D1::Point2F(cx[2] - 2.3f * s, cy + 0.4f * s),
                                 D2D1::Point2F(cx[2] + 2.3f * s, cy + 0.4f * s), pb, 1.25f * s, m_roundStroke.Get());
                m_dcRT->DrawLine(D2D1::Point2F(cx[2], cy + 0.5f * s),
                                 D2D1::Point2F(cx[2], cy + 3.2f * s), pb, 1.15f * s, m_roundStroke.Get());

                m_dcRT->SetTransform(prevTf);
            }
        }
    }
}

void SettingsWindow::DrawCategoryIcon(Category cat, const D2D1_RECT_F& iconRect) {
    if (cat == Category::Drawer) {
        // 1:1 macOS dark squircle + crisp white iOS Tray glyph (matching user's uploaded image)
        const float w = iconRect.right - iconRect.left;
        FillSquircle(iconRect, w * 0.235f, HexRgba(0x1C1C20));
        DrawSquircle(iconRect, w * 0.235f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f), 0.7f);
        const float padX = w * 0.18f;
        const float padY = w * 0.23f;
        DrawIosTrayIcon(m_dc.Get(), m_d2dFactory.Get(),
                        D2D1::RectF(iconRect.left + padX, iconRect.top + padY,
                                    iconRect.right - padX, iconRect.bottom - padY),
                        D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f));
        return;
    }
    const size_t idx = static_cast<size_t>(cat);
    if (cat != Category::Appearance && idx < m_catIcons.size() && m_catIcons[idx]) {
        m_dcRT->DrawBitmap(m_catIcons[idx].Get(), iconRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        return;
    }

    // 1:1 replica of reference macOS Appearance icon (black G2 squircle + inverted split concentric rings)
    const float w = iconRect.right - iconRect.left;
    const D2D1_COLOR_F badgeBlack = HexRgba(0x111114);
    FillSquircle(iconRect, w * 0.235f, badgeBlack);
    DrawSquircle(iconRect, w * 0.235f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f), 0.7f);

    const float scale = m_dpi / 96.0f;
    const float cx = std::round(((iconRect.left + iconRect.right) * 0.5f) * scale) / scale;
    const float cy = (iconRect.top + iconRect.bottom) * 0.5f;
    const float rOuter = w * 0.344f;
    const float rMid   = rOuter * 0.795f;
    const float rInner = rOuter * 0.390f;

    auto fillSemi = [&](float radius, bool rightHalf, D2D1_COLOR_F col) {
        if (!m_d2dFactory) return;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(m_d2dFactory->CreatePathGeometry(&geo)) || !geo || FAILED(geo->Open(&sink)) || !sink) {
            return;
        }
        const float yStart = rightHalf ? (cy - radius) : (cy + radius);
        const float yEnd   = rightHalf ? (cy + radius) : (cy - radius);
        sink->BeginFigure(D2D1::Point2F(cx, yStart), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(cx, yEnd),
            D2D1::SizeF(radius, radius),
            0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE,
            D2D1_ARC_SIZE_SMALL
        ));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(sink->Close())) {
            m_dcRT->FillGeometry(geo.Get(), Brush(col));
        }
    };

    m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rOuter, rOuter), Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)));
    fillSemi(rMid, true, badgeBlack);
    fillSemi(rInner, false, badgeBlack);
    fillSemi(rInner, true, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
}

void SettingsWindow::DrawContentPane(const D2D1_RECT_F& body, float rightLeft, float dark) {
    // 1:1 macOS Tahoe header: aligned vertically on exact traffic-light centerline (body.top + 29.5), refined Apple charcoal
    const float cardLeft = rightLeft + 24.0f;
    const float cardRight = body.right - 24.0f;
    const wchar_t* title = CategoryTitle(static_cast<int>(m_category));
    const D2D1_COLOR_F titleCol = LerpColor(HexRgba(0x404044, 0.96f), HexRgba(0xECECF0, 0.95f), dark);
    m_dcRT->DrawTextW(title, static_cast<UINT32>(wcslen(title)), m_fmtHeader.Get(),
                      D2D1::RectF(cardLeft + 2.0f, body.top + 11.5f, cardRight, body.top + 47.5f),
                      Brush(titleCol));

    const float contentTop = body.top + kHeaderHeight;
    const D2D1_RECT_F bodyClip = D2D1::RectF(rightLeft + 2.0f, contentTop, body.right, body.bottom);
    m_dcRT->PushAxisAlignedClip(bodyClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float curY = contentTop + 2.0f - m_scrollY;
    const size_t hitStartIdx = m_hits.size();

    switch (m_category) {
    case Category::General:    DrawGeneralCategory(cardLeft, cardRight, curY, dark); break;
    case Category::Media:      DrawMediaCategory(cardLeft, cardRight, curY, dark); break;
    case Category::Appearance: DrawAppearanceCategory(cardLeft, cardRight, curY, dark); break;
    case Category::Weather:    DrawWeatherCategory(cardLeft, cardRight, curY, dark); break;
    case Category::Schedule:   DrawScheduleCategory(cardLeft, cardRight, curY, dark); break;
    case Category::Drawer:     DrawDrawerCategory(cardLeft, cardRight, curY, dark); break;
    case Category::About:
    default:                   DrawAboutCategory(cardLeft, cardRight, curY, dark); break;
    }

    for (size_t i = hitStartIdx; i < m_hits.size(); ++i) {
        m_hits[i].rect.top = std::max(m_hits[i].rect.top, bodyClip.top);
        m_hits[i].rect.bottom = std::min(m_hits[i].rect.bottom, bodyClip.bottom);
    }

    const float contentTotalH = (curY + m_scrollY) - contentTop + 20.0f;
    const float viewportH = std::max(1.0f, body.bottom - contentTop);
    m_maxScrollY = std::max(0.0f, contentTotalH - viewportH);
    if (m_scrollTarget > m_maxScrollY) m_scrollTarget = m_maxScrollY;

    m_dcRT->PopAxisAlignedClip();

    // Subtle macOS capsule scrollbar
    if (m_maxScrollY > 1.0f && m_scrollbarAlpha > 0.01f) {
        const float trackTop = contentTop + 6.0f;
        const float trackBot = body.bottom - 12.0f;
        const float span = std::max(20.0f, trackBot - trackTop);
        const float thumbH = std::clamp(span * (viewportH / contentTotalH), 26.0f, span);
        const float ratio = std::clamp(m_scrollY / m_maxScrollY, 0.0f, 1.0f);
        const float y0 = trackTop + (span - thumbH) * ratio;
        const D2D1_RECT_F sb = D2D1::RectF(body.right - 8.5f, y0, body.right - 5.0f, y0 + thumbH);
        m_dcRT->FillRoundedRectangle(
            D2D1::RoundedRect(sb, 1.75f, 1.75f),
            Brush(LerpColor(D2D1::ColorF(0, 0, 0, 0.25f * m_scrollbarAlpha),
                            D2D1::ColorF(1, 1, 1, 0.32f * m_scrollbarAlpha), dark)));
    }
}

void SettingsWindow::DrawSectionHeader(float left, float right, float& curY, const wchar_t* title, float dark) {
    // 1:1 macOS Tahoe section title above card: crisp Apple charcoal #2C2C30
    const D2D1_COLOR_F col = LerpColor(HexRgba(0x2C2C30, 0.94f), HexRgba(0xEBEBF0, 0.92f), dark);
    m_dcRT->DrawTextW(title, static_cast<UINT32>(wcslen(title)), m_fmtSection.Get(),
                      D2D1::RectF(left + 3.0f, curY, right, curY + 20.0f), Brush(col));
    curY += 24.0f;
}

void SettingsWindow::DrawCardContainer(const D2D1_RECT_F& rect, float dark) {
    // Exact 1:1 macOS Tahoe sub-card sampled from reference:
    //   Light: #FBFBFB (RGB 251,251,251) on pure #FFFFFF canvas, ZERO drop shadow, whisper-faint 3.2% hairline (RGB 247)
    //   Dark : #26262B on #1E1E22 canvas, ZERO muddy shadow, subtle 6% hairline
    const D2D1_COLOR_F cardBg  = LerpColor(HexRgba(0xFBFBFB), HexRgba(0x26262B), dark);
    const D2D1_COLOR_F cardRim = LerpColor(D2D1::ColorF(0, 0, 0, 0.034f), D2D1::ColorF(1, 1, 1, 0.062f), dark);
    FillSquircle(rect, kCardRadius, cardBg);
    DrawSquircle(rect, kCardRadius, cardRim, 0.85f);
}

void SettingsWindow::DrawCardDivider(float left, float right, float y, float dark) {
    // 1:1 macOS Tahoe subtle inset card divider (left + 14 .. right - 14)
    const D2D1_COLOR_F divCol = LerpColor(D2D1::ColorF(0, 0, 0, 0.045f), D2D1::ColorF(1, 1, 1, 0.058f), dark);
    m_dcRT->DrawLine(D2D1::Point2F(left + 14.0f, y), D2D1::Point2F(right - 14.0f, y), Brush(divCol), 0.85f);
}

void SettingsWindow::DrawSingleRowLabel(float left, float rightLimit, float rowTop, float rowH,
                                        const wchar_t* title, float dark) {
    const D2D1_COLOR_F primary = LerpColor(HexRgba(0x262629, 0.94f), HexRgba(0xF2F2F7, 0.94f), dark);
    m_dcRT->DrawTextW(title, static_cast<UINT32>(wcslen(title)), m_fmtRowTitle.Get(),
                      D2D1::RectF(left + 15.0f, rowTop, rightLimit, rowTop + rowH),
                      Brush(primary), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void SettingsWindow::DrawPillSwitch(const D2D1_RECT_F& trackRect, float pos, float press, bool hovered, float dark) {
    // 1:1 macOS Tahoe / iOS 26 Horizontal Capsule (Pill) Switch with liquid drag-stretch physics
    const float trackH = trackRect.bottom - trackRect.top; // 21.0 DIP
    const float trackR = trackH * 0.5f;
    const float t = std::clamp(pos, 0.0f, 1.0f);
    const float p = std::clamp(press, 0.0f, 1.0f);

    const D2D1_COLOR_F offCol = LerpColor(
        D2D1::ColorF(0.46f, 0.46f, 0.50f, hovered ? 0.24f : 0.19f),
        D2D1::ColorF(0.46f, 0.46f, 0.50f, hovered ? 0.42f : 0.34f),
        dark);
    const D2D1_COLOR_F onCol = LerpColor(HexRgba(0x007AFF), HexRgba(0x0A84FF), dark);
    const D2D1_COLOR_F trackCol = LerpColor(offCol, onCol, t);

    m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(trackRect, trackR, trackR), Brush(trackCol));

    // Resting thumb is already a sleek horizontal capsule (23.5 x 17.0 DIP inside 43 x 21 track);
    // pressing/dragging elastically stretches width to 29.0 DIP while slightly compressing height!
    const float baseThumbH = trackH - 4.0f;       // 17.0 DIP
    const float thumbH = baseThumbH - 0.6f * p;   // 17.0 -> 16.4 DIP subtle constant-volume squeeze
    const float baseThumbW = baseThumbH * 1.38f;  // 23.5 DIP resting horizontal pill!
    const float thumbW = baseThumbW + 5.4f * p;   // 23.5 -> 28.9 DIP liquid stretch!
    const float thumbR = thumbH * 0.5f;

    const float insetX = 2.0f;
    const float xOff = trackRect.left + insetX;
    const float xOn  = trackRect.right - insetX - thumbW;
    const float rawX = xOff + (xOn - xOff) * std::clamp(pos, -0.04f, 1.04f);
    const float x = std::clamp(rawX, trackRect.left + 1.4f, trackRect.right - 1.4f - thumbW);
    const float y = (trackRect.top + trackRect.bottom - thumbH) * 0.5f;

    // Soft thumb elevation shadow + crisp white pill
    m_dcRT->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(x, y + 0.9f, x + thumbW, y + thumbH + 0.9f), thumbR, thumbR),
        Brush(D2D1::ColorF(0, 0, 0, 0.18f)));
    m_dcRT->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(x, y, x + thumbW, y + thumbH), thumbR, thumbR),
        Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)));
}

void SettingsWindow::DrawSwitchRow(float left, float right, float rowTop, float rowH,
                                   const wchar_t* title, HitKind kind, int slot, float dark) {
    const float cy = rowTop + rowH * 0.5f;
    const D2D1_RECT_F swRc = D2D1::RectF(right - 15.0f - 43.0f, cy - 10.5f, right - 15.0f, cy + 10.5f);
    const D2D1_RECT_F rowHit = D2D1::RectF(left, rowTop, right, rowTop + rowH);
    m_hits.push_back(HitBox{ kind, slot, rowHit, swRc, false });

    DrawSingleRowLabel(left, swRc.left - 12.0f, rowTop, rowH, title, dark);
    DrawPillSwitch(swRc,
                   m_switchPos[static_cast<size_t>(slot)].value,
                   m_switchPress[static_cast<size_t>(slot)].value,
                   m_hoveredKind == kind || m_dragSwitchSlot == slot,
                   dark);
}

void SettingsWindow::DrawSegmentedControl(const D2D1_RECT_F& rect, const wchar_t* const* labels, int count,
                                          int selectedIndex, HitKind kind, float dark) {
    if (count <= 0) return;
    const D2D1_COLOR_F trackBg = LerpColor(D2D1::ColorF(0.46f, 0.46f, 0.50f, 0.11f),
                                           D2D1::ColorF(0.46f, 0.46f, 0.50f, 0.25f), dark);
    m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(rect, 7.0f, 7.0f), Brush(trackBg));

    const float segW = (rect.right - rect.left - 4.0f) / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
        const D2D1_RECT_F segRc = D2D1::RectF(
            rect.left + 2.0f + i * segW, rect.top + 2.0f,
            rect.left + 2.0f + (i + 1) * segW, rect.bottom - 2.0f);
        m_hits.push_back(HitBox{ kind, i, segRc, {}, false });

        if (i == selectedIndex) {
            m_dcRT->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(segRc.left, segRc.top + 0.7f, segRc.right, segRc.bottom + 0.7f), 5.5f, 5.5f),
                Brush(D2D1::ColorF(0, 0, 0, 0.10f)));
            m_dcRT->FillRoundedRectangle(
                D2D1::RoundedRect(segRc, 5.5f, 5.5f),
                Brush(LerpColor(HexRgba(0xFFFFFF), HexRgba(0x5E5E64), dark)));
        }

        const D2D1_COLOR_F txtCol = (i == selectedIndex)
            ? LerpColor(HexRgba(0x1D1D1F, 0.96f), HexRgba(0xFFFFFF, 0.98f), dark)
            : LerpColor(HexRgba(0x3C3C43, 0.72f), HexRgba(0xEBEBF5, 0.70f), dark);
        IDWriteTextFormat* fmt = (i == selectedIndex) ? m_fmtControlBold.Get() : m_fmtControl.Get();
        m_dcRT->DrawTextW(labels[i], static_cast<UINT32>(wcslen(labels[i])), fmt, segRc, Brush(txtCol), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void SettingsWindow::DrawActionPillButton(const D2D1_RECT_F& rect, const wchar_t* label, HitKind kind, float dark) {
    m_hits.push_back(HitBox{ kind, 0, rect, {}, false });
    const bool hov = (m_hoveredKind == kind);
    const bool prs = (m_pressedKind == kind);

    const D2D1_COLOR_F bg = prs
        ? LerpColor(D2D1::ColorF(0, 0, 0, 0.12f), D2D1::ColorF(1, 1, 1, 0.18f), dark)
        : (hov
            ? LerpColor(D2D1::ColorF(0, 0, 0, 0.065f), D2D1::ColorF(1, 1, 1, 0.13f), dark)
            : LerpColor(HexRgba(0xFFFFFF), D2D1::ColorF(1, 1, 1, 0.08f), dark));
    const D2D1_COLOR_F rim = LerpColor(D2D1::ColorF(0, 0, 0, 0.09f), D2D1::ColorF(1, 1, 1, 0.11f), dark);

    m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(rect, 6.5f, 6.5f), Brush(bg));
    m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(rect, 6.5f, 6.5f), Brush(rim), 0.85f);
    m_dcRT->DrawTextW(label, static_cast<UINT32>(wcslen(label)), m_fmtControlBold.Get(), rect,
                      Brush(LerpColor(HexRgba(0x1D1D1F, 0.92f), HexRgba(0xF5F5F7, 0.94f), dark)),
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void SettingsWindow::DrawDeleteConfirmSheet(const D2D1_RECT_F& body, float dark) {
    const float mix = std::clamp(m_confirmDeleteSpring.value, 0.0f, 1.15f);
    const float alpha = std::clamp(mix, 0.0f, 1.0f);
    if (alpha <= 0.005f) return;

    if (m_confirmModal != ConfirmModalKind::None) {
        // Intercept all clicks behind the confirmation sheet
        m_hits.clear();
        m_hits.push_back(HitBox{ HitKind::ModalBackdropCancel, 0, body, {}, false });
    }

    // Soft macOS sheet scrim
    m_dcRT->FillRectangle(body, Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, (0.20f + 0.24f * dark) * alpha)));

    constexpr float kDlgW = 308.0f;
    constexpr float kDlgH = 168.0f;
    const float cx = (body.left + body.right) * 0.5f;
    const float cy = (body.top + body.bottom) * 0.5f - 4.0f;
    const D2D1_RECT_F dlg = D2D1::RectF(cx - kDlgW * 0.5f, cy - kDlgH * 0.5f, cx + kDlgW * 0.5f, cy + kDlgH * 0.5f);

    const float scale = 0.94f + 0.06f * mix;
    D2D1_MATRIX_3X2_F prevTf{};
    m_dcRT->GetTransform(&prevTf);
    m_dcRT->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, D2D1::Point2F(cx, cy)) * prevTf);

    // Multi-pass silky alert elevation shadow
    for (int i = 10; i >= 1; --i) {
        const float t = static_cast<float>(i) / 10.0f;
        const float sp = 1.2f + 16.0f * (t * t);
        const D2D1_RECT_F sh = D2D1::RectF(dlg.left - sp * 0.7f, dlg.top - sp * 0.4f + 3.0f * t,
                                           dlg.right + sp * 0.7f, dlg.bottom + sp * 0.85f + 4.5f * t);
        FillSquircle(sh, 16.0f + sp * 0.6f, D2D1::ColorF(0.0f, 0.0f, 0.0f, (0.018f + 0.016f * dark) * (1.1f - 0.5f * t) * alpha));
    }

    const D2D1_COLOR_F sheetBg  = LerpColor(HexRgba(0xFFFFFF, alpha), HexRgba(0x2A2A30, alpha), dark);
    const D2D1_COLOR_F sheetRim = LerpColor(D2D1::ColorF(0, 0, 0, 0.06f * alpha), D2D1::ColorF(1, 1, 1, 0.14f * alpha), dark);
    FillSquircle(dlg, 16.0f, sheetBg);
    DrawSquircle(dlg, 16.0f, sheetRim, 0.9f);

    // Top centered destructive red circular badge + crisp vector macOS Trash icon
    const float icY = dlg.top + 31.0f;
    m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, icY), 16.0f, 16.0f),
                        Brush(HexRgba(0xFF3B30, (0.12f + 0.06f * dark) * alpha)));
    auto* redBr = Brush(LerpColor(HexRgba(0xE02D23, alpha), HexRgba(0xFF4F44, alpha), dark));
    // Trash lid + handle
    m_dcRT->DrawLine(D2D1::Point2F(cx - 6.2f, icY - 4.2f), D2D1::Point2F(cx + 6.2f, icY - 4.2f), redBr, 1.4f, m_roundStroke.Get());
    m_dcRT->DrawLine(D2D1::Point2F(cx - 2.3f, icY - 6.2f), D2D1::Point2F(cx + 2.3f, icY - 6.2f), redBr, 1.35f, m_roundStroke.Get());
    // Trash body + inner ribs
    const D2D1_RECT_F canRc = D2D1::RectF(cx - 4.7f, icY - 3.6f, cx + 4.7f, icY + 6.4f);
    m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(canRc, 1.5f, 1.5f), redBr, 1.35f);
    m_dcRT->DrawLine(D2D1::Point2F(cx - 1.6f, icY - 1.1f), D2D1::Point2F(cx - 1.6f, icY + 4.0f), redBr, 1.15f, m_roundStroke.Get());
    m_dcRT->DrawLine(D2D1::Point2F(cx + 1.6f, icY - 1.1f), D2D1::Point2F(cx + 1.6f, icY + 4.0f), redBr, 1.15f, m_roundStroke.Get());

    const wchar_t* modalTitle = L"永久删除历史提醒事项？";
    wchar_t descBuf[128]{};
    if (m_confirmModal == ConfirmModalKind::ClearDrawerFiles) {
        modalTitle = L"清空文件抽屉中的所有暂存文件？";
        _snwprintf_s(descBuf, _TRUNCATE, L"将永久删除抽屉文件夹中的 %d 项暂存内容，此操作无法撤销。",
                     std::max(1, m_ctx.drawerFileCount));
    } else if (m_confirmModal == ConfirmModalKind::ClearPinnedClips) {
        modalTitle = L"清空所有已固定的剪贴板内容？";
        _snwprintf_s(descBuf, _TRUNCATE, L"将永久删除 %d 条已固定文本/图片记录，此操作无法撤销。",
                     std::max(1, m_ctx.pinnedClipCount));
    } else {
        _snwprintf_s(descBuf, _TRUNCATE, L"将永久清除 %d 条已完成的提醒事项记录，此操作无法撤销。",
                     std::max(1, m_ctx.completedHistoryCount));
    }

    const D2D1_COLOR_F ttlCol = LerpColor(HexRgba(0x1D1D1F, alpha), HexRgba(0xF5F5F7, alpha), dark);
    m_fmtControlBold->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    m_dcRT->DrawTextW(modalTitle, static_cast<UINT32>(wcslen(modalTitle)), m_fmtControlBold.Get(),
                      D2D1::RectF(dlg.left + 16.0f, dlg.top + 54.0f, dlg.right - 16.0f, dlg.top + 76.0f),
                      Brush(ttlCol));

    const D2D1_COLOR_F subCol = LerpColor(HexRgba(0x6E6E73, alpha), HexRgba(0xA1A1A6, alpha), dark);
    m_fmtFootnote->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    m_dcRT->DrawTextW(descBuf, static_cast<UINT32>(wcslen(descBuf)), m_fmtFootnote.Get(),
                      D2D1::RectF(dlg.left + 20.0f, dlg.top + 79.0f, dlg.right - 20.0f, dlg.top + 116.0f),
                      Brush(subCol));
    m_fmtFootnote->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

    // Bottom symmetric dual buttons: [取消] [永久删除]
    const float btnTop = dlg.bottom - 44.0f;
    const float btnBot = dlg.bottom - 14.0f;
    const float btnGap = 10.0f;
    const float btnW = (kDlgW - 32.0f - btnGap) * 0.5f;
    const D2D1_RECT_F cancelRc  = D2D1::RectF(dlg.left + 16.0f, btnTop, dlg.left + 16.0f + btnW, btnBot);
    const D2D1_RECT_F confirmRc = D2D1::RectF(cancelRc.right + btnGap, btnTop, dlg.right - 16.0f, btnBot);

    if (m_confirmModal != ConfirmModalKind::None) {
        // Consume clicks on the card body itself so only buttons or outside backdrop trigger actions
        m_hits.push_back(HitBox{ HitKind::None, 0, dlg, {}, false });
        m_hits.push_back(HitBox{ HitKind::ModalCancelDelete, 0, cancelRc, {}, false });
        m_hits.push_back(HitBox{ HitKind::ModalConfirmDelete, 0, confirmRc, {}, false });
    }

    const bool hovCancel = (m_hoveredKind == HitKind::ModalCancelDelete);
    const bool prsCancel = (m_pressedKind == HitKind::ModalCancelDelete);
    const D2D1_COLOR_F cancelBg = prsCancel
        ? LerpColor(HexRgba(0xD4D4DA, alpha), HexRgba(0x4A4A52, alpha), dark)
        : (hovCancel
            ? LerpColor(HexRgba(0xE2E2E8, alpha), HexRgba(0x42424A, alpha), dark)
            : LerpColor(HexRgba(0xECECF0, alpha), HexRgba(0x383840, alpha), dark));
    FillSquircle(cancelRc, 7.5f, cancelBg);
    m_dcRT->DrawTextW(L"取消", 2, m_fmtControlBold.Get(), cancelRc,
                      Brush(LerpColor(HexRgba(0x1D1D1F, alpha), HexRgba(0xF5F5F7, alpha), dark)));

    const bool hovConf = (m_hoveredKind == HitKind::ModalConfirmDelete);
    const bool prsConf = (m_pressedKind == HitKind::ModalConfirmDelete);
    const D2D1_COLOR_F confBg = prsConf
        ? HexRgba(0xD62B20, alpha)
        : (hovConf ? HexRgba(0xF0352A, alpha) : LerpColor(HexRgba(0xFF3B30, alpha), HexRgba(0xFF453A, alpha), dark));
    FillSquircle(confirmRc, 7.5f, confBg);
    m_dcRT->DrawTextW(L"永久删除", 4, m_fmtControlBold.Get(), confirmRc, Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha)));

    m_dcRT->SetTransform(prevTf);
}

void SettingsWindow::DrawGeneralCategory(float left, float right, float& curY, float dark) {
    if (!m_ctx.config) return;
    constexpr float kRowH = 42.0f;

    DrawSectionHeader(left, right, curY, L"启动与交互", dark);
    const D2D1_RECT_F card1 = D2D1::RectF(left, curY, right, curY + kRowH * 4.0f);
    DrawCardContainer(card1, dark);

    DrawSwitchRow(left, right, card1.top + 0 * kRowH, kRowH, L"开机自动启动", HitKind::SwitchAutoStart, 0, dark);
    DrawCardDivider(left, right, card1.top + 1 * kRowH, dark);
    DrawSwitchRow(left, right, card1.top + 1 * kRowH, kRowH, L"鼠标悬停自动展开", HitKind::SwitchHoverExpand, 1, dark);
    DrawCardDivider(left, right, card1.top + 2 * kRowH, dark);
    DrawSwitchRow(left, right, card1.top + 2 * kRowH, kRowH, L"空闲时显示时间", HitKind::SwitchIdleClock, 9, dark);
    DrawCardDivider(left, right, card1.top + 3 * kRowH, dark);
    DrawSwitchRow(left, right, card1.top + 3 * kRowH, kRowH, L"同步系统通知", HitKind::SwitchNotifications, 3, dark);

    curY = card1.bottom + 18.0f;

    DrawSectionHeader(left, right, curY, L"最大化避让", dark);
    const int hideMode = std::clamp(m_ctx.config->maximizedHideMode, 0, 2);
    const bool showSensRow = (hideMode == 0);
    const D2D1_RECT_F cardMax = D2D1::RectF(left, curY, right, curY + kRowH * (showSensRow ? 3.0f : 2.0f));
    DrawCardContainer(cardMax, dark);

    DrawSwitchRow(left, right, cardMax.top + 0 * kRowH, kRowH, L"全屏应用自动避让", HitKind::SwitchFullscreenHide, 2, dark);
    DrawCardDivider(left, right, cardMax.top + 1 * kRowH, dark);

    static constexpr const wchar_t* kMaxModeLabels[3] = { L"默认", L"保留", L"隐藏" };
    DrawSingleRowLabel(left, right - 180.0f, cardMax.top + kRowH, kRowH, L"窗口最大化隐藏", dark);
    DrawSegmentedControl(D2D1::RectF(right - 15.0f - 156.0f, cardMax.top + kRowH + 8.5f, right - 15.0f, cardMax.top + 2.0f * kRowH - 8.5f),
                         kMaxModeLabels, 3, hideMode, HitKind::SegMaxHideMode, dark);

    if (showSensRow) {
        DrawCardDivider(left, right, cardMax.top + 2.0f * kRowH, dark);
        static constexpr const wchar_t* kSensLabels[3] = { L"灵敏", L"默认", L"从容" };
        const int sensIdx = std::clamp(m_ctx.config->edgeTriggerSensitivity, 0, 2);
        DrawSingleRowLabel(left, right - 180.0f, cardMax.top + 2.0f * kRowH, kRowH, L"贴边触发灵敏度", dark);
        DrawSegmentedControl(D2D1::RectF(right - 15.0f - 156.0f, cardMax.top + 2.0f * kRowH + 8.5f, right - 15.0f, cardMax.bottom - 8.5f),
                             kSensLabels, 3, sensIdx, HitKind::SegEdgeSensitivity, dark);
    }

    if (m_fmtFootnote) {
        const wchar_t* maxNote = (hideMode == 0)
            ? L"桌面常驻显示；窗口最大化超时后液态收起为顶部液滴，移至液滴即可唤醒，不影响浏览器标签点击。"
            : ((hideMode == 1)
                ? L"窗口最大化时始终保留完整刘海（独立于上方全屏避让开关）。"
                : L"检测到最大化窗口立即收起为默认顶部液滴，返回桌面自动恢复。");
        const float noteW = MeasureTextWidth(maxNote, m_fmtFootnote.Get());
        const float availW = std::max(100.0f, (right - 4.0f) - (left + 5.0f));
        const bool wraps = (noteW > availW - 4.0f);
        m_dcRT->DrawTextW(maxNote, static_cast<UINT32>(wcslen(maxNote)), m_fmtFootnote.Get(),
                          D2D1::RectF(left + 5.0f, cardMax.bottom + 6.5f, right - 4.0f, cardMax.bottom + 42.0f),
                          Brush(LerpColor(HexRgba(0x6E6E73, 0.90f), HexRgba(0x98989D, 0.88f), dark)));
        curY = cardMax.bottom + (wraps ? 40.0f : 27.0f) + 8.0f;
    } else {
        curY = cardMax.bottom + 18.0f;
    }

    DrawSectionHeader(left, right, curY, L"响应速度", dark);
    const D2D1_RECT_F card2 = D2D1::RectF(left, curY, right, curY + kRowH * 2.0f);
    DrawCardContainer(card2, dark);

    static constexpr const wchar_t* kHoverLabels[3] = { L"灵敏", L"标准", L"从容" };
    const int hovIdx = (m_ctx.config->hoverDelayMs <= 210) ? 0 : ((m_ctx.config->hoverDelayMs >= 360) ? 2 : 1);
    DrawSingleRowLabel(left, right - 180.0f, card2.top, kRowH, L"悬停展开延迟", dark);
    DrawSegmentedControl(D2D1::RectF(right - 15.0f - 156.0f, card2.top + 8.5f, right - 15.0f, card2.top + kRowH - 8.5f),
                         kHoverLabels, 3, hovIdx, HitKind::SegHoverDelay, dark);

    DrawCardDivider(left, right, card2.top + kRowH, dark);

    static constexpr const wchar_t* kColLabels[3] = { L"快速", L"标准", L"从容" };
    const int colIdx = (m_ctx.config->collapseDelayMs <= 350) ? 0 : ((m_ctx.config->collapseDelayMs >= 600) ? 2 : 1);
    DrawSingleRowLabel(left, right - 180.0f, card2.top + kRowH, kRowH, L"移出收起延迟", dark);
    DrawSegmentedControl(D2D1::RectF(right - 15.0f - 156.0f, card2.top + kRowH + 8.5f, right - 15.0f, card2.bottom - 8.5f),
                         kColLabels, 3, colIdx, HitKind::SegCollapseDelay, dark);

    curY = card2.bottom + 18.0f;

    DrawSectionHeader(left, right, curY, L"本地存储", dark);
    constexpr float kStoreRowH = 43.0f;
    const D2D1_RECT_F card3 = D2D1::RectF(left, curY, right, curY + kStoreRowH * 2.0f);
    DrawCardContainer(card3, dark);

    // Sub-row 1: 历史提醒事项 -> [打开事项文件夹] [永久删除历史]
    const float cyHist = card3.top + kStoreRowH * 0.5f;
    DrawSingleRowLabel(left, right - 220.0f, card3.top, kStoreRowH, L"历史提醒事项", dark);
    const D2D1_RECT_F delBtnRc  = D2D1::RectF(right - 15.0f - 92.0f, cyHist - 12.0f, right - 15.0f, cyHist + 12.0f);
    const D2D1_RECT_F remDirRc  = D2D1::RectF(delBtnRc.left - 8.0f - 102.0f, cyHist - 12.0f, delBtnRc.left - 8.0f, cyHist + 12.0f);
    DrawActionPillButton(remDirRc, L"打开事项文件夹", HitKind::BtnOpenRemindersDir, dark);

    const bool hasHist = (m_ctx.completedHistoryCount > 0);
    if (hasHist) {
        m_hits.push_back(HitBox{ HitKind::BtnClearReminderHistory, 0, delBtnRc, {}, false });
    }
    const bool hovDel = hasHist && (m_hoveredKind == HitKind::BtnClearReminderHistory);
    const bool prsDel = hasHist && (m_pressedKind == HitKind::BtnClearReminderHistory);
    const D2D1_COLOR_F delBg = prsDel
        ? HexRgba(0xFF3B30, 0.18f)
        : (hovDel ? HexRgba(0xFF3B30, 0.11f) : LerpColor(HexRgba(0xFFFFFF), D2D1::ColorF(1, 1, 1, 0.06f), dark));
    const D2D1_COLOR_F delRim = hasHist
        ? HexRgba(0xFF3B30, 0.28f)
        : LerpColor(D2D1::ColorF(0, 0, 0, 0.07f), D2D1::ColorF(1, 1, 1, 0.08f), dark);
    m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(delBtnRc, 6.5f, 6.5f), Brush(delBg));
    m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(delBtnRc, 6.5f, 6.5f), Brush(delRim), 0.85f);
    const D2D1_COLOR_F delTxt = hasHist
        ? LerpColor(HexRgba(0xE03026), HexRgba(0xFF5449), dark)
        : LerpColor(HexRgba(0x8E8E93, 0.55f), HexRgba(0x8E8E93, 0.48f), dark);
    m_dcRT->DrawTextW(L"永久删除历史", 6, m_fmtControlBold.Get(), delBtnRc, Brush(delTxt), D2D1_DRAW_TEXT_OPTIONS_CLIP);

    // Sub-row 2: 配置 -> [打开配置文件夹]
    const float rCfgTop = card3.top + kStoreRowH;
    DrawCardDivider(left, right, rCfgTop, dark);
    const float cyCfg = rCfgTop + kStoreRowH * 0.5f;
    DrawSingleRowLabel(left, right - 130.0f, rCfgTop, kStoreRowH, L"配置", dark);
    DrawActionPillButton(D2D1::RectF(right - 15.0f - 102.0f, cyCfg - 12.0f, right - 15.0f, cyCfg + 12.0f),
                         L"打开配置文件夹", HitKind::BtnOpenConfigDir, dark);

    curY = card3.bottom;
}

void SettingsWindow::DrawFontFamilyControl(const D2D1_RECT_F& rect, float dark) {
    const D2D1_COLOR_F trackBg = LerpColor(D2D1::ColorF(0.46f, 0.46f, 0.50f, 0.11f),
                                           D2D1::ColorF(0.46f, 0.46f, 0.50f, 0.25f), dark);
    m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(rect, 7.0f, 7.0f), Brush(trackBg));

    const float segW = (rect.right - rect.left - 4.0f) * 0.5f;
    const D2D1_RECT_F seg0 = D2D1::RectF(rect.left + 2.0f, rect.top + 2.0f, rect.left + 2.0f + segW, rect.bottom - 2.0f);
    const D2D1_RECT_F seg1 = D2D1::RectF(rect.left + 2.0f + segW, rect.top + 2.0f, rect.right - 2.0f, rect.bottom - 2.0f);

    const FontDlState dlState = static_cast<FontDlState>(g_pingFangDl.state.load());
    const bool pfReadyToInstall = (!m_hasPingFangInstalled && dlState == FontDlState::ReadyToInstall);
    const bool pfLocked = (!m_hasPingFangInstalled && !pfReadyToInstall);
    const int activeIdx = (m_hasPingFangInstalled && m_ctx.config && m_ctx.config->usePingFang) ? 0 : 1;

    // Register hit targets
    if (pfReadyToInstall) {
        m_hits.push_back(HitBox{ HitKind::BtnInstallPingFang, 0, seg0, {}, false });
    } else if (m_hasPingFangInstalled) {
        m_hits.push_back(HitBox{ HitKind::SegFontFamily, 0, seg0, {}, false });
    }
    m_hits.push_back(HitBox{ HitKind::SegFontFamily, 1, seg1, {}, false });

    // Active elevated white pill
    const D2D1_RECT_F actRc = (activeIdx == 0) ? seg0 : seg1;
    m_dcRT->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(actRc.left, actRc.top + 0.7f, actRc.right, actRc.bottom + 0.7f), 5.5f, 5.5f),
        Brush(D2D1::ColorF(0, 0, 0, 0.10f)));
    m_dcRT->FillRoundedRectangle(
        D2D1::RoundedRect(actRc, 5.5f, 5.5f),
        Brush(LerpColor(HexRgba(0xFFFFFF), HexRgba(0x5E5E64), dark)));

    // Segment 0: "苹方" (Unlocked / Locked with iOS padlock / Lit-up Apple Blue "苹方 · 安装" when downloaded!)
    if (pfReadyToInstall) {
        const bool hov = (m_hoveredKind == HitKind::BtnInstallPingFang);
        const bool prs = (m_pressedKind == HitKind::BtnInstallPingFang);
        const D2D1_COLOR_F litFill = prs
            ? HexRgba(0x007AFF, 0.26f)
            : (hov ? HexRgba(0x007AFF, 0.20f) : HexRgba(0x007AFF, 0.13f));
        const D2D1_COLOR_F blueCol = LerpColor(HexRgba(0x007AFF), HexRgba(0x0A84FF), dark);
        m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(seg0, 5.5f, 5.5f), Brush(litFill));
        m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(seg0, 5.5f, 5.5f), Brush(HexRgba(0x007AFF, 0.55f)), 1.0f);
        m_dcRT->DrawTextW(L"苹方 · 安装", 6, m_fmtControlBold.Get(), seg0, Brush(blueCol), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    } else if (pfLocked) {
        // Grayed-out locked "苹方" with crisp vector iOS padlock icon
        const D2D1_COLOR_F lockCol = LerpColor(HexRgba(0x8E8E93, 0.72f), HexRgba(0x98989D, 0.62f), dark);
        const float midX = (seg0.left + seg0.right) * 0.5f;
        const float midY = (seg0.top + seg0.bottom) * 0.5f;
        const float lx = midX - 16.5f;
        const float ly = midY + 0.3f;

        // Shackle arc + rounded padlock body
        m_dcRT->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(lx - 2.3f, ly - 4.7f, lx + 2.3f, ly - 0.5f), 2.3f, 2.3f),
            Brush(lockCol), 1.15f);
        m_dcRT->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(lx - 3.6f, ly - 1.2f, lx + 3.6f, ly + 4.3f), 1.3f, 1.3f),
            Brush(lockCol));

        const D2D1_RECT_F pfTxtRc = D2D1::RectF(lx + 4.5f, seg0.top, seg0.right - 2.0f, seg0.bottom);
        m_fmtControl->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_dcRT->DrawTextW(L"苹方", 2, m_fmtControl.Get(), pfTxtRc, Brush(lockCol), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        m_fmtControl->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        const D2D1_COLOR_F col0 = (activeIdx == 0)
            ? LerpColor(HexRgba(0x1D1D1F, 0.96f), HexRgba(0xFFFFFF, 0.98f), dark)
            : LerpColor(HexRgba(0x3C3C43, 0.72f), HexRgba(0xEBEBF5, 0.70f), dark);
        IDWriteTextFormat* fmt0 = (activeIdx == 0) ? m_fmtControlBold.Get() : m_fmtControl.Get();
        m_dcRT->DrawTextW(L"苹方", 2, fmt0, seg0, Brush(col0), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    // Segment 1: "系统默认"
    const D2D1_COLOR_F col1 = (activeIdx == 1)
        ? LerpColor(HexRgba(0x1D1D1F, 0.96f), HexRgba(0xFFFFFF, 0.98f), dark)
        : LerpColor(HexRgba(0x3C3C43, 0.72f), HexRgba(0xEBEBF5, 0.70f), dark);
    IDWriteTextFormat* fmt1 = (activeIdx == 1) ? m_fmtControlBold.Get() : m_fmtControl.Get();
    m_dcRT->DrawTextW(L"系统默认", 4, fmt1, seg1, Brush(col1), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void SettingsWindow::DrawTypographySection(float left, float right, float& curY, float dark) {
    if (!m_ctx.config) return;
    constexpr float kRowH = 44.0f;

    DrawSectionHeader(left, right, curY, L"排版与字号", dark);
    const D2D1_RECT_F card = D2D1::RectF(left, curY, right, curY + kRowH * 3.0f);
    DrawCardContainer(card, dark);

    DrawSingleRowLabel(left, right - 180.0f, card.top, kRowH, L"界面与歌词字体", dark);
    DrawFontFamilyControl(D2D1::RectF(right - 15.0f - 154.0f, card.top + 9.5f, right - 15.0f, card.top + kRowH - 9.5f), dark);

    const float r2Top = card.top + kRowH;
    DrawCardDivider(left, right, r2Top, dark);
    static constexpr const wchar_t* kWeightLabels[5] = { L"细体", L"常规", L"适中", L"中粗", L"粗体" };
    DrawSingleRowLabel(left, right - 246.0f, r2Top, kRowH, L"文本字重", dark);
    DrawSegmentedControl(D2D1::RectF(right - 15.0f - 224.0f, r2Top + 9.5f, right - 15.0f, r2Top + kRowH - 9.5f),
                         kWeightLabels, 5, std::clamp(m_ctx.config->fontWeightTier, 0, 4), HitKind::SegFontWeight, dark);

    const float r3Top = r2Top + kRowH;
    DrawCardDivider(left, right, r3Top, dark);
    DrawSingleRowLabel(left, right - 180.0f, r3Top, kRowH, L"字体缩放比例", dark);

    const float cy3 = r3Top + kRowH * 0.5f;
    const D2D1_RECT_F boxRc = D2D1::RectF(right - 15.0f - 104.0f, cy3 - 12.5f, right - 15.0f, cy3 + 12.5f);

    if (m_ctx.config->fontScalePercent != 100 && m_editTarget != EditTarget::FontScale) {
        DrawActionPillButton(D2D1::RectF(boxRc.left - 52.0f, cy3 - 11.5f, boxRc.left - 7.0f, cy3 + 11.5f),
                             L"重置", HitKind::ScaleReset, dark);
    }

    if (m_editTarget == EditTarget::FontScale) {
        m_activeEditRect = boxRc;
        m_hits.push_back(HitBox{ HitKind::ScaleEditBox, 0, boxRc, {}, false });
        m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(boxRc, 6.5f, 6.5f),
                                     Brush(LerpColor(HexRgba(0xFFFFFF), HexRgba(0x141417), dark)));
        m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(boxRc, 6.5f, 6.5f), Brush(HexRgba(0x007AFF)), 1.5f);

        const std::wstring disp = m_editBuf + L"%";
        if (m_editSelectAll && !m_editBuf.empty()) {
            const D2D1_RECT_F sel = D2D1::RectF(boxRc.left + 26.0f, cy3 - 8.0f, boxRc.right - 26.0f, cy3 + 8.0f);
            m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(sel, 3.5f, 3.5f), Brush(HexRgba(0x007AFF, 0.28f)));
        }
        m_dcRT->DrawTextW(disp.c_str(), static_cast<UINT32>(disp.size()), m_fmtControlBold.Get(), boxRc,
                          Brush(LerpColor(HexRgba(0x1D1D1F), HexRgba(0xFFFFFF), dark)));
    } else {
        const D2D1_COLOR_F capBg = LerpColor(D2D1::ColorF(0.46f, 0.46f, 0.50f, 0.11f),
                                             D2D1::ColorF(0.46f, 0.46f, 0.50f, 0.25f), dark);
        m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(boxRc, 6.5f, 6.5f), Brush(capBg));

        const D2D1_RECT_F prevRc = D2D1::RectF(boxRc.left, boxRc.top, boxRc.left + 25.0f, boxRc.bottom);
        const D2D1_RECT_F midRc  = D2D1::RectF(boxRc.left + 25.0f, boxRc.top, boxRc.right - 25.0f, boxRc.bottom);
        const D2D1_RECT_F nextRc = D2D1::RectF(boxRc.right - 25.0f, boxRc.top, boxRc.right, boxRc.bottom);

        m_hits.push_back(HitBox{ HitKind::ScalePrev, 0, prevRc, {}, false });
        m_hits.push_back(HitBox{ HitKind::ScaleEditBox, 0, midRc, {}, false });
        m_hits.push_back(HitBox{ HitKind::ScaleNext, 0, nextRc, {}, false });

        const D2D1_COLOR_F arrowCol = LerpColor(HexRgba(0x1D1D1F, 0.68f), HexRgba(0xFFFFFF, 0.76f), dark);
        m_dcRT->DrawTextW(L"−", 1, m_fmtControlBold.Get(), prevRc,
                          Brush(m_hoveredKind == HitKind::ScalePrev ? HexRgba(0x007AFF) : arrowCol));
        m_dcRT->DrawTextW(L"+", 1, m_fmtControlBold.Get(), nextRc,
                          Brush(m_hoveredKind == HitKind::ScaleNext ? HexRgba(0x007AFF) : arrowCol));

        wchar_t buf[16]{};
        _snwprintf_s(buf, _TRUNCATE, L"%d%%", m_ctx.config->fontScalePercent);
        m_dcRT->DrawTextW(buf, static_cast<UINT32>(wcslen(buf)), m_fmtControlBold.Get(), midRc,
                          Brush(LerpColor(HexRgba(0x1D1D1F), HexRgba(0xFFFFFF), dark)));
    }

    curY = card.bottom;

    // Row-outside PingFang UI guidance, GitHub download progress bar, & one-click installation prompt
    if (!m_hasPingFangInstalled && m_fmtFootnote) {
        const FontDlState dlState = static_cast<FontDlState>(g_pingFangDl.state.load());
        const D2D1_COLOR_F noteCol = LerpColor(HexRgba(0x6E6E73, 0.94f), HexRgba(0x98989D, 0.92f), dark);
        const D2D1_COLOR_F linkCol = LerpColor(HexRgba(0x007AFF), HexRgba(0x0A84FF), dark);
        const float noteX = left + 5.0f;

        auto drawInlineLink = [&](float x0, float yTop, const std::wstring& label, HitKind kind) -> float {
            const float w = MeasureTextWidth(label, m_fmtFootnote.Get());
            const D2D1_RECT_F hitRc = D2D1::RectF(x0 - 2.0f, yTop - 2.0f, x0 + w + 2.0f, yTop + 18.0f);
            m_hits.push_back(HitBox{ kind, 0, hitRc, {}, false });
            const bool hov = (m_hoveredKind == kind);
            const bool prs = (m_pressedKind == kind);
            D2D1_COLOR_F col = linkCol;
            if (prs) col.a = 0.65f;
            m_dcRT->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), m_fmtFootnote.Get(),
                              D2D1::RectF(x0, yTop, x0 + w + 6.0f, yTop + 18.0f), Brush(col));
            if (hov) {
                m_dcRT->DrawLine(D2D1::Point2F(x0, yTop + 14.5f), D2D1::Point2F(x0 + w, yTop + 14.5f),
                                 Brush(col), 0.9f);
            }
            return x0 + w;
        };

        if (dlState == FontDlState::Downloading) {
            const float yTop = curY + 7.5f;
            const uint64_t got = g_pingFangDl.downloadedBytes.load();
            const uint64_t tot = std::max<uint64_t>(1ULL, g_pingFangDl.totalBytes.load());
            const float ratio = std::clamp(static_cast<float>(static_cast<double>(got) / static_cast<double>(tot)), 0.0f, 1.0f);

            wchar_t progTxt[128]{};
            if (got == 0) {
                wcscpy_s(progTxt, L"正在连接 GitHub 获取苹方 UI 字体…");
            } else {
                _snwprintf_s(progTxt, _TRUNCATE, L"正在下载苹方 UI… %d%%  (%.1f / %.1f MB)",
                             static_cast<int>(std::lround(ratio * 100.0f)),
                             static_cast<double>(got) / (1024.0 * 1024.0),
                             static_cast<double>(tot) / (1024.0 * 1024.0));
            }
            m_dcRT->DrawTextW(progTxt, static_cast<UINT32>(wcslen(progTxt)), m_fmtFootnote.Get(),
                              D2D1::RectF(noteX, yTop, right - 48.0f, yTop + 18.0f), Brush(noteCol));

            const std::wstring cancelLbl = L"取消";
            const float cw = MeasureTextWidth(cancelLbl, m_fmtFootnote.Get());
            drawInlineLink(right - 5.0f - cw, yTop, cancelLbl, HitKind::BtnCancelPingFangDownload);

            // Built-in iOS linear progress bar
            const D2D1_RECT_F barTrack = D2D1::RectF(noteX, yTop + 19.5f, right - 5.0f, yTop + 23.7f);
            m_dcRT->FillRoundedRectangle(
                D2D1::RoundedRect(barTrack, 2.1f, 2.1f),
                Brush(LerpColor(D2D1::ColorF(0, 0, 0, 0.09f), D2D1::ColorF(1, 1, 1, 0.14f), dark)));
            const float fillW = std::max(6.0f, (barTrack.right - barTrack.left) * std::max(0.02f, ratio));
            const D2D1_RECT_F barFill = D2D1::RectF(barTrack.left, barTrack.top,
                                                    std::min(barTrack.right, barTrack.left + fillW), barTrack.bottom);
            m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(barFill, 2.1f, 2.1f), Brush(linkCol));
            curY = barTrack.bottom + 2.0f;
        } else if (dlState == FontDlState::ReadyToInstall) {
            const float yTop = curY + 7.5f;
            const std::wstring prefix = L"苹方 UI 下载完毕，点击上方亮起的「苹方 · 安装」或 ";
            m_dcRT->DrawTextW(prefix.c_str(), static_cast<UINT32>(prefix.size()), m_fmtFootnote.Get(),
                              D2D1::RectF(noteX, yTop, right, yTop + 18.0f), Brush(noteCol));
            const float pw = MeasureTextWidth(prefix, m_fmtFootnote.Get());
            drawInlineLink(noteX + pw, yTop, L"立即安装", HitKind::BtnInstallPingFang);
            curY = yTop + 18.0f;
        } else if (dlState == FontDlState::Failed) {
            const float yTop = curY + 7.5f;
            const std::wstring prefix = L"苹方 UI 下载未完成，请检查网络后 ";
            m_dcRT->DrawTextW(prefix.c_str(), static_cast<UINT32>(prefix.size()), m_fmtFootnote.Get(),
                              D2D1::RectF(noteX, yTop, right, yTop + 18.0f),
                              Brush(LerpColor(HexRgba(0xD9382E, 0.90f), HexRgba(0xFF6961, 0.90f), dark)));
            float xCur = noteX + MeasureTextWidth(prefix, m_fmtFootnote.Get());
            xCur = drawInlineLink(xCur, yTop, L"重新下载", HitKind::BtnDownloadPingFang);
            const std::wstring sep = L"  ·  ";
            m_dcRT->DrawTextW(sep.c_str(), static_cast<UINT32>(sep.size()), m_fmtFootnote.Get(),
                              D2D1::RectF(xCur, yTop, xCur + 30.0f, yTop + 18.0f), Brush(noteCol));
            xCur += MeasureTextWidth(sep, m_fmtFootnote.Get());
            drawInlineLink(xCur, yTop, L"浏览器打开 GitHub", HitKind::BtnOpenPingFangGithub);
            curY = yTop + 18.0f;
        } else {
            const float yTop = curY + 7.5f;
            const std::wstring prefix = L"建议使用苹方 UI 以获得最佳原生视觉排版  ";
            m_dcRT->DrawTextW(prefix.c_str(), static_cast<UINT32>(prefix.size()), m_fmtFootnote.Get(),
                              D2D1::RectF(noteX, yTop, right, yTop + 18.0f), Brush(noteCol));
            const float pw = MeasureTextWidth(prefix, m_fmtFootnote.Get());
            drawInlineLink(noteX + pw, yTop, L"点击下载", HitKind::BtnDownloadPingFang);
            curY = yTop + 18.0f;
        }
    }
}

void SettingsWindow::DrawMediaCategory(float left, float right, float& curY, float dark) {
    if (!m_ctx.config) return;

    // Count blocked sources for optional one-tap "恢复全选" header action
    int blockedCnt = 0;
    for (const auto& s : m_ctx.mediaSources) {
        if (s.isBlocked) ++blockedCnt;
    }

    const float headerY = curY;
    DrawSectionHeader(left, right, curY, L"媒体来源控制", dark);
    if (blockedCnt > 0 && m_fmtFootnote) {
        const std::wstring restoreLbl = L"恢复全选";
        const float rw = MeasureTextWidth(restoreLbl, m_fmtFootnote.Get());
        const D2D1_RECT_F rHit = D2D1::RectF(right - 4.0f - rw - 4.0f, headerY, right, headerY + 20.0f);
        m_hits.push_back(HitBox{ HitKind::BtnUnblockAllMedia, 0, rHit, {}, false });
        const D2D1_COLOR_F blueCol = LerpColor(HexRgba(0x007AFF), HexRgba(0x0A84FF), dark);
        m_dcRT->DrawTextW(restoreLbl.c_str(), static_cast<UINT32>(restoreLbl.size()), m_fmtFootnote.Get(),
                          D2D1::RectF(right - 4.0f - rw, headerY + 2.0f, right + 4.0f, headerY + 20.0f),
                          Brush(m_pressedKind == HitKind::BtnUnblockAllMedia ? HexRgba(0x007AFF, 0.6f) : blueCol));
    }

    if (m_ctx.mediaSources.empty()) {
        constexpr float kEmptyH = 52.0f;
        const D2D1_RECT_F emptyCard = D2D1::RectF(left, curY, right, curY + kEmptyH);
        DrawCardContainer(emptyCard, dark);

        const float cy = (emptyCard.top + emptyCard.bottom) * 0.5f;
        const D2D1_RECT_F badge = D2D1::RectF(left + 15.0f, cy - 12.0f, left + 39.0f, cy + 12.0f);
        FillSquircle(badge, 5.8f, LerpColor(D2D1::ColorF(0, 0, 0, 0.055f), D2D1::ColorF(1, 1, 1, 0.09f), dark));
        auto* waveBr = Brush(LerpColor(HexRgba(0x8E8E93), HexRgba(0x98989D), dark));
        const float wx = (badge.left + badge.right) * 0.5f;
        m_dcRT->DrawLine(D2D1::Point2F(wx - 4.5f, cy - 2.5f), D2D1::Point2F(wx - 4.5f, cy + 2.5f), waveBr, 1.45f, m_roundStroke.Get());
        m_dcRT->DrawLine(D2D1::Point2F(wx - 1.5f, cy - 5.2f), D2D1::Point2F(wx - 1.5f, cy + 5.2f), waveBr, 1.45f, m_roundStroke.Get());
        m_dcRT->DrawLine(D2D1::Point2F(wx + 1.5f, cy - 3.6f), D2D1::Point2F(wx + 1.5f, cy + 3.6f), waveBr, 1.45f, m_roundStroke.Get());
        m_dcRT->DrawLine(D2D1::Point2F(wx + 4.5f, cy - 1.8f), D2D1::Point2F(wx + 4.5f, cy + 1.8f), waveBr, 1.45f, m_roundStroke.Get());

        const wchar_t* emptyMsg = L"暂无运行中的媒体程序 · 播放音频时将自动载入列表";
        m_fmtFootnote->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_dcRT->DrawTextW(emptyMsg, static_cast<UINT32>(wcslen(emptyMsg)), m_fmtFootnote.Get(),
                          D2D1::RectF(badge.right + 11.0f, emptyCard.top, right - 15.0f, emptyCard.bottom),
                          Brush(LerpColor(HexRgba(0x6E6E73), HexRgba(0x98989D), dark)));
        m_fmtFootnote->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        curY = emptyCard.bottom;
    } else {
        constexpr float kAppRowH = 46.0f;
        const size_t cnt = m_ctx.mediaSources.size();
        const D2D1_RECT_F appCard = D2D1::RectF(left, curY, right, curY + kAppRowH * static_cast<float>(cnt));
        DrawCardContainer(appCard, dark);

        for (size_t i = 0; i < cnt; ++i) {
            const auto& src = m_ctx.mediaSources[i];
            const float rTop = appCard.top + static_cast<float>(i) * kAppRowH;
            const float rBot = rTop + kAppRowH;
            const float cy   = (rTop + rBot) * 0.5f;
            if (i > 0) {
                DrawCardDivider(left, right, rTop, dark);
            }

            const D2D1_RECT_F rowHit = D2D1::RectF(left, rTop, right, rBot);
            m_hits.push_back(HitBox{ HitKind::MediaSourceToggle, static_cast<int>(i), rowHit, {}, false });

            const bool hov = (m_hoveredKind == HitKind::MediaSourceToggle && m_hoveredPayload == static_cast<int>(i));
            const bool prs = (m_pressedKind == HitKind::MediaSourceToggle && m_pressedPayload == static_cast<int>(i));
            if (prs || hov) {
                const D2D1_RECT_F hl = D2D1::RectF(left + 4.0f, rTop + 2.5f, right - 4.0f, rBot - 2.5f);
                const float hlA = prs ? (0.055f + 0.025f * dark) : (0.026f + 0.018f * dark);
                m_dcRT->FillRoundedRectangle(
                    D2D1::RoundedRect(hl, 8.0f, 8.0f),
                    Brush(LerpColor(D2D1::ColorF(0, 0, 0, hlA), D2D1::ColorF(1, 1, 1, hlA), dark)));
            }

            const float contentAlpha = src.isBlocked ? 0.50f : 1.0f;

            // Left 26x26 G2 squircle real app icon (or clean Apple Music-style vector squircle fallback)
            const D2D1_RECT_F icRc = D2D1::RectF(left + 14.0f, cy - 13.0f, left + 40.0f, cy + 13.0f);
            ID2D1Bitmap* appBmp = EnsureMediaAppBitmap(src);
            if (appBmp && m_dc) {
                auto icGeo = CreateSquircleGeometry(icRc, 6.0f);
                if (icGeo) {
                    D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                        icRc, icGeo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                        D2D1::IdentityMatrix(), contentAlpha, nullptr, D2D1_LAYER_OPTIONS1_NONE);
                    m_dc->PushLayer(lp, nullptr);
                    m_dc->DrawBitmap(appBmp, &icRc, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                    m_dc->PopLayer();
                } else {
                    m_dcRT->DrawBitmap(appBmp, icRc, contentAlpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
                DrawSquircle(icRc, 6.0f, LerpColor(D2D1::ColorF(0, 0, 0, 0.06f * contentAlpha),
                                                   D2D1::ColorF(1, 1, 1, 0.10f * contentAlpha), dark), 0.7f);
            } else {
                FillSquircle(icRc, 6.0f, HexRgba(0xFA2D55, 0.88f * contentAlpha));
                const float nx = (icRc.left + icRc.right) * 0.5f;
                auto* wBr = Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f * contentAlpha));
                m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(nx - 2.8f, cy + 3.4f), 2.3f, 1.8f), wBr);
                m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(nx + 2.8f, cy + 2.4f), 2.3f, 1.8f), wBr);
                m_dcRT->DrawLine(D2D1::Point2F(nx - 0.8f, cy + 3.0f), D2D1::Point2F(nx - 0.8f, cy - 4.4f), wBr, 1.35f, m_roundStroke.Get());
                m_dcRT->DrawLine(D2D1::Point2F(nx + 4.8f, cy + 2.0f), D2D1::Point2F(nx + 4.8f, cy - 5.4f), wBr, 1.35f, m_roundStroke.Get());
                m_dcRT->DrawLine(D2D1::Point2F(nx - 0.8f, cy - 4.4f), D2D1::Point2F(nx + 4.8f, cy - 5.4f), wBr, 1.8f, m_roundStroke.Get());
            }

            // App display name
            const D2D1_COLOR_F nameCol = LerpColor(HexRgba(0x1D1D1F, 0.94f * contentAlpha),
                                                   HexRgba(0xF2F2F7, 0.94f * contentAlpha), dark);
            m_dcRT->DrawTextW(src.displayName.c_str(), static_cast<UINT32>(src.displayName.size()),
                              m_fmtRowTitle.Get(),
                              D2D1::RectF(icRc.right + 11.0f, rTop, right - 148.0f, rBot),
                              Brush(nameCol), D2D1_DRAW_TEXT_OPTIONS_CLIP);

            // Live status indicator to the left of the iOS checkmark circle
            const wchar_t* statusTxt = L"运行中";
            D2D1_COLOR_F statusCol = LerpColor(HexRgba(0x8E8E93, 0.88f), HexRgba(0x98989D, 0.84f), dark);
            bool showLiveDot = false;
            if (src.isBlocked) {
                statusTxt = src.isRunning ? L"运行中 · 已屏蔽" : L"已屏蔽";
                statusCol = LerpColor(HexRgba(0xD9382E, 0.80f), HexRgba(0xFF6961, 0.82f), dark);
            } else if (src.isPlaying) {
                statusTxt = L"正在播放";
                statusCol = LerpColor(HexRgba(0x248A3D, 0.92f), HexRgba(0x32D74B, 0.92f), dark);
                showLiveDot = true;
            } else if (!src.isRunning) {
                statusTxt = L"最近运行";
                statusCol = LerpColor(HexRgba(0x8E8E93, 0.65f), HexRgba(0x98989D, 0.60f), dark);
            }

            const D2D1_RECT_F stRc = D2D1::RectF(right - 150.0f, rTop, right - 46.0f, rBot);
            m_dcRT->DrawTextW(statusTxt, static_cast<UINT32>(wcslen(statusTxt)), m_fmtRowValue.Get(), stRc, Brush(statusCol));
            if (showLiveDot) {
                const float stW = MeasureTextWidth(statusTxt, m_fmtRowValue.Get());
                m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(stRc.right - stW - 6.5f, cy), 2.7f, 2.7f),
                                    Brush(LerpColor(HexRgba(0x28CD41), HexRgba(0x32D74B), dark)));
            }

            // Rightmost 1:1 iOS circular checkmark badge (Checked = allowed by default; Unchecked = blocked)
            const float chkCx = right - 24.5f;
            const float chkR  = 9.5f;
            if (!src.isBlocked) {
                D2D1_COLOR_F chkFill = LerpColor(HexRgba(0x007AFF), HexRgba(0x0A84FF), dark);
                if (prs) {
                    chkFill.r *= 0.86f; chkFill.g *= 0.86f; chkFill.b *= 0.86f;
                }
                m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(chkCx, cy), chkR, chkR), Brush(chkFill));
                auto* ckBr = Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f));
                m_dcRT->DrawLine(D2D1::Point2F(chkCx - 3.6f, cy + 0.2f), D2D1::Point2F(chkCx - 1.0f, cy + 2.9f), ckBr, 1.65f, m_roundStroke.Get());
                m_dcRT->DrawLine(D2D1::Point2F(chkCx - 1.0f, cy + 2.9f), D2D1::Point2F(chkCx + 4.0f, cy - 2.6f), ckBr, 1.65f, m_roundStroke.Get());
            } else {
                const D2D1_COLOR_F ringCol = hov
                    ? LerpColor(HexRgba(0x007AFF, 0.55f), HexRgba(0x0A84FF, 0.65f), dark)
                    : LerpColor(HexRgba(0x3C3C43, 0.28f), HexRgba(0xEBEBF5, 0.28f), dark);
                m_dcRT->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(chkCx, cy), chkR - 0.5f, chkR - 0.5f), Brush(ringCol), 1.45f);
            }
        }
        curY = appCard.bottom;
    }

    // Footnote guidance below media source card
    if (m_fmtFootnote) {
        const wchar_t* mediaNote = L"默认全选允许接入刘海；取消勾选可屏蔽短视频或浏览器占用，关闭程序后仍保留屏蔽。";
        m_dcRT->DrawTextW(mediaNote, static_cast<UINT32>(wcslen(mediaNote)), m_fmtFootnote.Get(),
                          D2D1::RectF(left + 5.0f, curY + 7.0f, right - 4.0f, curY + 38.0f),
                          Brush(LerpColor(HexRgba(0x6E6E73, 0.90f), HexRgba(0x98989D, 0.88f), dark)));
        curY += 29.0f;
    } else {
        curY += 18.0f;
    }

    curY += 10.0f;
    DrawSectionHeader(left, right, curY, L"在线歌词", dark);
    constexpr float kSubH = 42.0f;
    const D2D1_RECT_F card2 = D2D1::RectF(left, curY, right, curY + kSubH * 3.0f);
    DrawCardContainer(card2, dark);

    DrawSwitchRow(left, right, card2.top, kSubH, L"显示双语歌词译文", HitKind::SwitchTranslation, 4, dark);
    DrawCardDivider(left, right, card2.top + kSubH, dark);
    DrawSingleRowLabel(left, right - 260.0f, card2.top + kSubH, kSubH, L"歌词源", dark);
    const wchar_t* srcTag = L"酷狗 / 网易云 / QQ 多源智能 · 零缓存";
    m_dcRT->DrawTextW(srcTag, static_cast<UINT32>(wcslen(srcTag)), m_fmtRowValue.Get(),
                      D2D1::RectF(right - 260.0f, card2.top + kSubH, right - 15.0f, card2.top + kSubH * 2.0f),
                      Brush(LerpColor(HexRgba(0x6E6E73), HexRgba(0x98989D), dark)));

    const float r3Top = card2.top + kSubH * 2.0f;
    DrawCardDivider(left, right, r3Top, dark);
    DrawSingleRowLabel(left, right - 310.0f, r3Top, kSubH, L"网易云播放拉取", dark);

    const BetterNcmDlState ncmState = static_cast<BetterNcmDlState>(g_betterNcmDl.state.load());
    const D2D1_COLOR_F linkCol = LerpColor(HexRgba(0x007AFF), HexRgba(0x0A84FF), dark);
    const D2D1_COLOR_F mutedCol = LerpColor(HexRgba(0x6E6E73), HexRgba(0x98989D), dark);
    const D2D1_COLOR_F okCol = LerpColor(HexRgba(0x248A3D, 0.92f), HexRgba(0x32D74B, 0.92f), dark);
    const D2D1_COLOR_F errCol = LerpColor(HexRgba(0xD9382E, 0.92f), HexRgba(0xFF6961, 0.92f), dark);
    const float r3Right = right - 15.0f;
    const float r3Cy = r3Top + kSubH * 0.5f;

    if (m_fmtRowValue) {
        m_fmtRowValue->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        auto drawRightLink = [&](float& rx, const std::wstring& label, HitKind kind) {
            const float w = MeasureTextWidth(label, m_fmtRowValue.Get());
            const float x0 = rx - w;
            const D2D1_RECT_F hitRc = D2D1::RectF(x0 - 3.0f, r3Top + 6.0f, rx + 3.0f, r3Top + kSubH - 6.0f);
            m_hits.push_back(HitBox{ kind, 0, hitRc, {}, false });
            const bool hov = (m_hoveredKind == kind);
            const bool prs = (m_pressedKind == kind);
            D2D1_COLOR_F col = linkCol;
            if (prs) col.a = 0.65f;
            m_dcRT->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), m_fmtRowValue.Get(),
                              D2D1::RectF(x0, r3Top, rx + 4.0f, r3Top + kSubH), Brush(col));
            if (hov) {
                m_dcRT->DrawLine(D2D1::Point2F(x0, r3Cy + 8.0f), D2D1::Point2F(rx, r3Cy + 8.0f), Brush(col), 0.95f);
            }
            rx = x0;
        };
        auto drawRightText = [&](float& rx, const std::wstring& txt, D2D1_COLOR_F col) {
            const float w = MeasureTextWidth(txt, m_fmtRowValue.Get());
            const float x0 = rx - w;
            m_dcRT->DrawTextW(txt.c_str(), static_cast<UINT32>(txt.size()), m_fmtRowValue.Get(),
                              D2D1::RectF(x0, r3Top, rx + 4.0f, r3Top + kSubH), Brush(col));
            rx = x0;
        };

        float rx = r3Right;
        if (ncmState == BetterNcmDlState::Downloading) {
            drawRightLink(rx, L"取消", HitKind::BtnCancelBetterNcmDownload);
            const uint64_t got = g_betterNcmDl.downloadedBytes.load();
            const uint64_t tot = std::max<uint64_t>(1ULL, g_betterNcmDl.totalBytes.load());
            wchar_t progLbl[64]{};
            if (got == 0) {
                wcscpy_s(progLbl, L"正在连接 GitHub…  ");
            } else {
                const int pct = static_cast<int>(std::lround(
                    std::clamp(static_cast<double>(got) / static_cast<double>(tot), 0.0, 1.0) * 100.0));
                _snwprintf_s(progLbl, _TRUNCATE, L"正在下载… %d%%  ", pct);
            }
            drawRightText(rx, progLbl, mutedCol);
        } else if (ncmState == BetterNcmDlState::ReadyToLaunch) {
            drawRightLink(rx, L"立即启动安装器", HitKind::BtnLaunchBetterNcm);
            drawRightText(rx, L"下载完成  ·  ", okCol);
        } else if (ncmState == BetterNcmDlState::Launched) {
            drawRightLink(rx, L"重新打开", HitKind::BtnLaunchBetterNcm);
            drawRightText(rx, L"已启动 BetterNCM 安装器  ·  ", okCol);
        } else if (ncmState == BetterNcmDlState::Failed || ncmState == BetterNcmDlState::LaunchFailed) {
            drawRightLink(rx, L"GitHub", HitKind::BtnOpenBetterNcmGithub);
            drawRightText(rx, L"  ·  ", mutedCol);
            drawRightLink(rx, L"重试", ncmState == BetterNcmDlState::LaunchFailed
                ? HitKind::BtnLaunchBetterNcm : HitKind::BtnInstallBetterNcm);
            drawRightText(rx, ncmState == BetterNcmDlState::LaunchFailed ? L"启动失败  " : L"下载失败  ", errCol);
        } else if (m_hasInfLinkPlugin) {
            drawRightLink(rx, L"重装", HitKind::BtnInstallBetterNcm);
            drawRightText(rx, L"已安装 BetterNCM · InfLink-rs  ", okCol);
        } else if (m_hasBetterNcmDir) {
            drawRightLink(rx, L"重装", HitKind::BtnInstallBetterNcm);
            drawRightText(rx, L"  ·  ", mutedCol);
            drawRightLink(rx, L"InfLink-rs", HitKind::BtnOpenInfLinkGithub);
            drawRightText(rx, L"BetterNCM 已就绪，待装 ", mutedCol);
        } else {
            drawRightLink(rx, L"一键安装 BetterNCM", HitKind::BtnInstallBetterNcm);
        }
        m_fmtRowValue->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    curY = card2.bottom;

    // Download progress bar right below the Online Lyrics card when downloading BetterNCM-Installer
    if (ncmState == BetterNcmDlState::Downloading && m_fmtFootnote) {
        const float noteX = left + 5.0f;
        const float yTop = curY + 7.5f;
        const uint64_t got = g_betterNcmDl.downloadedBytes.load();
        const uint64_t tot = std::max<uint64_t>(1ULL, g_betterNcmDl.totalBytes.load());
        const float ratio = std::clamp(static_cast<float>(static_cast<double>(got) / static_cast<double>(tot)), 0.0f, 1.0f);

        wchar_t sizeTxt[96]{};
        if (got == 0) {
            wcscpy_s(sizeTxt, L"正在从 GitHub 获取 BetterNCM 安装器…");
        } else {
            _snwprintf_s(sizeTxt, _TRUNCATE, L"BetterNCM-Installer  %.2f / %.2f MB",
                         static_cast<double>(got) / (1024.0 * 1024.0),
                         static_cast<double>(tot) / (1024.0 * 1024.0));
        }
        m_dcRT->DrawTextW(sizeTxt, static_cast<UINT32>(wcslen(sizeTxt)), m_fmtFootnote.Get(),
                          D2D1::RectF(noteX, yTop, right - 5.0f, yTop + 18.0f), Brush(mutedCol));

        const D2D1_RECT_F barTrack = D2D1::RectF(noteX, yTop + 19.5f, right - 5.0f, yTop + 23.7f);
        m_dcRT->FillRoundedRectangle(
            D2D1::RoundedRect(barTrack, 2.1f, 2.1f),
            Brush(LerpColor(D2D1::ColorF(0, 0, 0, 0.09f), D2D1::ColorF(1, 1, 1, 0.14f), dark)));
        const float fillW = std::max(6.0f, (barTrack.right - barTrack.left) * std::max(0.03f, ratio));
        const D2D1_RECT_F barFill = D2D1::RectF(barTrack.left, barTrack.top,
                                                std::min(barTrack.right, barTrack.left + fillW), barTrack.bottom);
        m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(barFill, 2.1f, 2.1f), Brush(linkCol));
        curY = barTrack.bottom + 2.0f;
    }

    // Footnote explaining why NetEase Cloud Music cannot provide timeline sync natively
    if (m_fmtFootnote) {
        const wchar_t* ncmNote =
            L"网易云音乐桌面端未完整实现 Windows SMTC 时间轴接口，仅上报歌名与播放状态，不上报实时进度与拖动位置，导致歌词无法精准定位。"
            L"点击上方安装 BetterNCM 后，在内置插件商店安装 InfLink-rs 并重启网易云即可完整拉取进度；"
            L"QQ 音乐请更新至新版并在「设置 → 常规设置 → 通知」开启 SMTC。";
        const float noteX = left + 5.0f;
        const float noteW = std::max(40.0f, right - 4.0f - noteX);
        float noteH = 48.0f;
        if (m_dwrite) {
            Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
            if (SUCCEEDED(m_dwrite->CreateTextLayout(
                    ncmNote, static_cast<UINT32>(wcslen(ncmNote)),
                    m_fmtFootnote.Get(), noteW, 400.0f, &layout)) && layout) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(layout->GetMetrics(&tm))) {
                    noteH = std::ceil(tm.height) + 2.0f;
                }
            }
        }
        const float noteY = curY + 7.5f;
        m_dcRT->DrawTextW(ncmNote, static_cast<UINT32>(wcslen(ncmNote)), m_fmtFootnote.Get(),
                          D2D1::RectF(noteX, noteY, right - 4.0f, noteY + noteH + 4.0f),
                          Brush(LerpColor(HexRgba(0x6E6E73, 0.90f), HexRgba(0x98989D, 0.88f), dark)));
        curY = noteY + noteH;
    }
}

void SettingsWindow::DrawThemePreviewThumbnail(const D2D1_RECT_F& thumbRect, int mode, bool selected, bool hovered, float dark) {
    auto drawHalf = [&](bool isDarkPreview, const D2D1_RECT_F& clipRc) {
        m_dcRT->PushAxisAlignedClip(clipRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(thumbRect, 6.5f, 6.5f),
                                     Brush(isDarkPreview ? HexRgba(0x2B3040) : HexRgba(0xCFE4FA)));

        const D2D1_RECT_F miniWin = D2D1::RectF(thumbRect.left + 7.0f, thumbRect.top + 7.0f, thumbRect.right - 7.0f, thumbRect.bottom - 5.0f);
        m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(miniWin, 4.0f, 4.0f),
                                     Brush(isDarkPreview ? HexRgba(0x1C1C20) : HexRgba(0xFFFFFF)));

        const D2D1_RECT_F miniSide = D2D1::RectF(miniWin.left + 2.0f, miniWin.top + 2.0f, miniWin.left + 17.0f, miniWin.bottom - 2.0f);
        m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(miniSide, 3.0f, 3.0f),
                                     Brush(isDarkPreview ? HexRgba(0x26262B) : HexRgba(0xF3F3F6)));

        m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(miniSide.left + 3.2f, miniSide.top + 3.2f), 1.15f, 1.15f), Brush(HexRgba(0xFF5F57)));
        m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(miniSide.left + 6.4f, miniSide.top + 3.2f), 1.15f, 1.15f), Brush(HexRgba(0xFEBC2E)));
        m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(miniSide.left + 9.6f, miniSide.top + 3.2f), 1.15f, 1.15f), Brush(HexRgba(0x28C840)));

        const D2D1_COLOR_F miniCard = isDarkPreview ? HexRgba(0x2E2E34) : HexRgba(0xF6F6F9);
        m_dcRT->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(miniSide.right + 3.5f, miniWin.top + 5.5f, miniWin.right - 3.5f, miniWin.top + 15.0f), 2.5f, 2.5f),
            Brush(miniCard));
        m_dcRT->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(miniSide.right + 3.5f, miniWin.top + 18.0f, miniWin.right - 3.5f, miniWin.bottom - 3.5f), 2.5f, 2.5f),
            Brush(miniCard));
        m_dcRT->PopAxisAlignedClip();
    };

    if (mode == 0) {
        const float midX = (thumbRect.left + thumbRect.right) * 0.5f;
        drawHalf(false, D2D1::RectF(thumbRect.left, thumbRect.top, midX, thumbRect.bottom));
        drawHalf(true,  D2D1::RectF(midX, thumbRect.top, thumbRect.right, thumbRect.bottom));
    } else {
        drawHalf(mode == 2, thumbRect);
    }

    const D2D1_COLOR_F innerRim = LerpColor(D2D1::ColorF(0, 0, 0, 0.12f), D2D1::ColorF(1, 1, 1, 0.15f), dark);
    m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(thumbRect, 6.5f, 6.5f), Brush(innerRim), 0.9f);

    if (selected) {
        const D2D1_RECT_F ring = D2D1::RectF(thumbRect.left - 2.5f, thumbRect.top - 2.5f, thumbRect.right + 2.5f, thumbRect.bottom + 2.5f);
        m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(ring, 8.8f, 8.8f), Brush(LerpColor(HexRgba(0x007AFF), HexRgba(0x0A84FF), dark)), 2.1f);
    } else if (hovered) {
        const D2D1_RECT_F ring = D2D1::RectF(thumbRect.left - 2.0f, thumbRect.top - 2.0f, thumbRect.right + 2.0f, thumbRect.bottom + 2.0f);
        m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(ring, 8.5f, 8.5f),
                                     Brush(LerpColor(D2D1::ColorF(0, 0, 0, 0.18f), D2D1::ColorF(1, 1, 1, 0.25f), dark)), 1.2f);
    }
}

void SettingsWindow::DrawAppearanceCategory(float left, float right, float& curY, float dark) {
    if (!m_ctx.config) return;

    DrawSectionHeader(left, right, curY, L"主题模式", dark);
    constexpr float kCard1H = 98.0f;
    const D2D1_RECT_F card1 = D2D1::RectF(left, curY, right, curY + kCard1H);
    DrawCardContainer(card1, dark);

    DrawSingleRowLabel(left, right - 260.0f, card1.top, kCard1H, L"外观", dark);

    static constexpr const wchar_t* kThemeNames[3] = { L"跟随系统", L"浅色", L"深色" };
    constexpr float kThumbW = 70.0f;
    constexpr float kThumbH = 44.0f;
    constexpr float kGap = 14.0f;
    const float startX = right - 16.0f - (3.0f * kThumbW + 2.0f * kGap);
    const float thumbTop = card1.top + 15.0f;

    for (int i = 0; i < 3; ++i) {
        const float x0 = startX + i * (kThumbW + kGap);
        const D2D1_RECT_F thRc = D2D1::RectF(x0, thumbTop, x0 + kThumbW, thumbTop + kThumbH);
        const D2D1_RECT_F fullHit = D2D1::RectF(x0 - 4.0f, thumbTop - 4.0f, x0 + kThumbW + 4.0f, card1.bottom - 8.0f);
        m_hits.push_back(HitBox{ HitKind::ThemeCard, i, fullHit, {}, false });

        const bool sel = (m_ctx.config->settingsTheme == i);
        const bool hov = (m_hoveredKind == HitKind::ThemeCard && m_hoveredPayload == i);
        DrawThemePreviewThumbnail(thRc, i, sel, hov, dark);

        const D2D1_RECT_F lblRc = D2D1::RectF(x0 - 6.0f, thRc.bottom + 6.0f, x0 + kThumbW + 6.0f, card1.bottom - 7.0f);
        IDWriteTextFormat* fmt = sel ? m_fmtControlBold.Get() : m_fmtControl.Get();
        const D2D1_COLOR_F txtCol = sel
            ? LerpColor(HexRgba(0x1D1D1F), HexRgba(0xFFFFFF), dark)
            : LerpColor(HexRgba(0x6E6E73), HexRgba(0x98989D), dark);
        m_dcRT->DrawTextW(kThemeNames[i], static_cast<UINT32>(wcslen(kThemeNames[i])), fmt, lblRc, Brush(txtCol));
    }

    curY = card1.bottom + 18.0f;

    // 2nd Section in Appearance: Typography & Font Scale (with PingFang UI lock/download/install lifecycle)
    DrawTypographySection(left, right, curY, dark);
    curY += 18.0f;

    DrawSectionHeader(left, right, curY, L"刘海光效", dark);
    constexpr float kRowH = 42.0f;
    const D2D1_RECT_F card2 = D2D1::RectF(left, curY, right, curY + kRowH);
    DrawCardContainer(card2, dark);
    DrawSwitchRow(left, right, card2.top, kRowH, L"专辑封面底部动态流光", HitKind::SwitchCoverGlow, 5, dark);

    curY = card2.bottom;
}

void SettingsWindow::DrawWeatherCategory(float left, float right, float& curY, float dark) {
    if (!m_ctx.config) return;
    constexpr float kRowH = 44.0f;

    DrawSectionHeader(left, right, curY, L"位置与实况", dark);
    const D2D1_RECT_F card1 = D2D1::RectF(left, curY, right, curY + kRowH * 2.0f);
    DrawCardContainer(card1, dark);

    std::wstring liveTxt = L"正在获取…";
    if (m_ctx.weather && m_ctx.weather->ready) {
        wchar_t buf[128]{};
        _snwprintf_s(buf, _TRUNCATE, L"%s · %s %d°",
                     m_ctx.weather->city.c_str(),
                     m_ctx.weather->conditionText.c_str(),
                     m_ctx.weather->tempC);
        liveTxt = buf;
    }
    DrawSingleRowLabel(left, right - 240.0f, card1.top, kRowH, L"当前天气", dark);
    const float cy1 = card1.top + kRowH * 0.5f;
    m_dcRT->DrawTextW(liveTxt.c_str(), static_cast<UINT32>(liveTxt.size()), m_fmtRowValue.Get(),
                      D2D1::RectF(left + 110.0f, card1.top, right - 98.0f, card1.top + kRowH),
                      Brush(LerpColor(HexRgba(0x6E6E73), HexRgba(0x98989D), dark)));
    DrawActionPillButton(D2D1::RectF(right - 15.0f - 72.0f, cy1 - 12.0f, right - 15.0f, cy1 + 12.0f),
                         L"立即刷新", HitKind::BtnRefreshWeather, dark);

    const float r2Top = card1.top + kRowH;
    DrawCardDivider(left, right, r2Top, dark);
    DrawSingleRowLabel(left, right - 210.0f, r2Top, kRowH, L"地区定位", dark);

    const float cy2 = r2Top + kRowH * 0.5f;
    const D2D1_RECT_F cityBox = D2D1::RectF(right - 15.0f - 134.0f, cy2 - 12.5f, right - 15.0f, cy2 + 12.5f);
    m_hits.push_back(HitBox{ HitKind::CityEditBox, 0, cityBox, {}, false });

    if (!m_ctx.config->weatherCity.empty() && m_editTarget != EditTarget::WeatherCity) {
        DrawActionPillButton(D2D1::RectF(cityBox.left - 56.0f, cy2 - 11.5f, cityBox.left - 7.0f, cy2 + 11.5f),
                             L"自动", HitKind::CityClearAuto, dark);
    }

    const bool editingCity = (m_editTarget == EditTarget::WeatherCity);
    if (editingCity) m_activeEditRect = cityBox;

    const D2D1_COLOR_F fieldBg = editingCity
        ? LerpColor(HexRgba(0xFFFFFF), HexRgba(0x141417), dark)
        : LerpColor(D2D1::ColorF(0, 0, 0, 0.04f), D2D1::ColorF(1, 1, 1, 0.07f), dark);
    const D2D1_COLOR_F fieldRim = editingCity
        ? HexRgba(0x007AFF)
        : LerpColor(D2D1::ColorF(0, 0, 0, 0.09f), D2D1::ColorF(1, 1, 1, 0.11f), dark);

    m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(cityBox, 6.5f, 6.5f), Brush(fieldBg));
    m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(cityBox, 6.5f, 6.5f), Brush(fieldRim), editingCity ? 1.5f : 0.85f);

    std::wstring displayCity;
    bool isPlaceholder = false;
    if (editingCity) {
        displayCity = m_editBuf + m_imeComp;
        if (m_caretVisible && !m_editSelectAll) displayCity.push_back(L'|');
    } else if (!m_ctx.config->weatherCity.empty()) {
        displayCity = m_ctx.config->weatherCity;
    } else {
        displayCity = L"自动 IP 定位";
        isPlaceholder = true;
    }

    m_dcRT->DrawTextW(displayCity.c_str(), static_cast<UINT32>(displayCity.size()), m_fmtControl.Get(),
                      D2D1::RectF(cityBox.left + 8.0f, cityBox.top, cityBox.right - 8.0f, cityBox.bottom),
                      Brush(isPlaceholder ? HexRgba(0x8E8E93) : LerpColor(HexRgba(0x1D1D1F), HexRgba(0xFFFFFF), dark)),
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);

    curY = card1.bottom;
}

void SettingsWindow::DrawScheduleCategory(float left, float right, float& curY, float dark) {
    if (!m_ctx.config) return;
    constexpr float kRowH = 42.0f;

    DrawSectionHeader(left, right, curY, L"日历与提醒事项", dark);
    const D2D1_RECT_F card1 = D2D1::RectF(left, curY, right, curY + kRowH * 2.0f);
    DrawCardContainer(card1, dark);

    DrawSwitchRow(left, right, card1.top, kRowH, L"在日历页同步显示日程", HitKind::SwitchCalendarSchedule, 6, dark);

    const float r2Top = card1.top + kRowH;
    DrawCardDivider(left, right, r2Top, dark);
    DrawSingleRowLabel(left, right - 200.0f, r2Top, kRowH, L"当前事项统计", dark);

    wchar_t statBuf[64]{};
    _snwprintf_s(statBuf, _TRUNCATE, L"%d 项待办 · %d 项已排期",
                 m_ctx.activeReminderCount, m_ctx.scheduledReminderCount);
    m_dcRT->DrawTextW(statBuf, static_cast<UINT32>(wcslen(statBuf)), m_fmtRowValue.Get(),
                      D2D1::RectF(right - 220.0f, r2Top, right - 15.0f, card1.bottom),
                      Brush(LerpColor(HexRgba(0x6E6E73), HexRgba(0x98989D), dark)));

    curY = card1.bottom;
}

std::wstring SettingsWindow::PickDrawerFolderDialog(const wchar_t* title, const std::wstring& initialDir) {
    std::wstring result;
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return result;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (title) dlg->SetTitle(title);
    if (!initialDir.empty()) {
        Microsoft::WRL::ComPtr<IShellItem> initItem;
        if (SUCCEEDED(SHCreateItemFromParsingName(initialDir.c_str(), nullptr, IID_PPV_ARGS(&initItem))) && initItem) {
            dlg->SetFolder(initItem.Get());
        }
    }
    if (SUCCEEDED(dlg->Show(m_hwnd))) {
        Microsoft::WRL::ComPtr<IShellItem> chosen;
        if (SUCCEEDED(dlg->GetResult(&chosen)) && chosen) {
            PWSTR pathStr = nullptr;
            if (SUCCEEDED(chosen->GetDisplayName(SIGDN_FILESYSPATH, &pathStr)) && pathStr) {
                result.assign(pathStr);
                CoTaskMemFree(pathStr);
            }
        }
    }
    return result;
}

void SettingsWindow::DrawDrawerCategory(float left, float right, float& curY, float dark) {
    if (!m_ctx.config) return;
    constexpr float kRowH = 42.0f;

    auto shortenPath = [](const std::wstring& full) -> std::wstring {
        if (full.size() <= 38) return full;
        return full.substr(0, 14) + L"…" + full.substr(full.size() - 21);
    };
    auto drawDangerPill = [&](const D2D1_RECT_F& rc, const wchar_t* label, bool enabled, HitKind kind) {
        if (enabled) m_hits.push_back(HitBox{ kind, 0, rc, {}, false });
        const bool hov = enabled && (m_hoveredKind == kind);
        const bool prs = enabled && (m_pressedKind == kind);
        const D2D1_COLOR_F bg = prs
            ? HexRgba(0xFF3B30, 0.18f)
            : (hov ? HexRgba(0xFF3B30, 0.11f) : LerpColor(HexRgba(0xFFFFFF), D2D1::ColorF(1, 1, 1, 0.06f), dark));
        const D2D1_COLOR_F rim = enabled
            ? HexRgba(0xFF3B30, 0.28f)
            : LerpColor(D2D1::ColorF(0, 0, 0, 0.07f), D2D1::ColorF(1, 1, 1, 0.08f), dark);
        m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.5f, 6.5f), Brush(bg));
        m_dcRT->DrawRoundedRectangle(D2D1::RoundedRect(rc, 6.5f, 6.5f), Brush(rim), 0.85f);
        const D2D1_COLOR_F txt = enabled
            ? LerpColor(HexRgba(0xE03026), HexRgba(0xFF5449), dark)
            : LerpColor(HexRgba(0x8E8E93, 0.55f), HexRgba(0x8E8E93, 0.48f), dark);
        m_dcRT->DrawTextW(label, static_cast<UINT32>(wcslen(label)), m_fmtControlBold.Get(), rc,
                          Brush(txt), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };

    DrawSectionHeader(left, right, curY, L"文件抽屉", dark);
    const D2D1_RECT_F card1 = D2D1::RectF(left, curY, right, curY + kRowH * 3.0f);
    DrawCardContainer(card1, dark);

    DrawSwitchRow(left, right, card1.top, kRowH, L"有暂存文件时优先展开抽屉页", HitKind::SwitchDrawerAutoOpen, 7, dark);

    // Row 2: 抽屉文件夹
    const float r2 = card1.top + kRowH;
    DrawCardDivider(left, right, r2, dark);
    const float cy2 = r2 + kRowH * 0.5f;
    const bool customDrawerDir = !m_ctx.config->drawerFolderPath.empty();
    const std::wstring effDrawer = Config::EffectiveDrawerDirectory(*m_ctx.config);
    DrawSingleRowLabel(left, right - 220.0f, r2, kRowH, L"抽屉暂存文件夹", dark);
    float bx = right - 15.0f;
    DrawActionPillButton(D2D1::RectF(bx - 74.0f, cy2 - 12.0f, bx, cy2 + 12.0f), L"打开文件夹", HitKind::BtnOpenDrawerDir, dark);
    bx -= 80.0f;
    DrawActionPillButton(D2D1::RectF(bx - 64.0f, cy2 - 12.0f, bx, cy2 + 12.0f), L"更改位置", HitKind::BtnChangeDrawerDir, dark);
    bx -= 70.0f;
    if (customDrawerDir) {
        DrawActionPillButton(D2D1::RectF(bx - 44.0f, cy2 - 12.0f, bx, cy2 + 12.0f), L"默认", HitKind::BtnResetDrawerDir, dark);
    }

    // Row 3: 当前暂存 + [清空抽屉]
    const float r3 = r2 + kRowH;
    DrawCardDivider(left, right, r3, dark);
    const float cy3 = r3 + kRowH * 0.5f;
    wchar_t dStat[64]{};
    _snwprintf_s(dStat, _TRUNCATE, L"当前暂存 (%d 项)", m_ctx.drawerFileCount);
    DrawSingleRowLabel(left, right - 150.0f, r3, kRowH, dStat, dark);
    drawDangerPill(D2D1::RectF(right - 15.0f - 76.0f, cy3 - 12.0f, right - 15.0f, cy3 + 12.0f),
                   L"清空抽屉", m_ctx.drawerFileCount > 0, HitKind::BtnClearDrawerFiles);

    if (m_fmtFootnote) {
        const std::wstring dPathLine = L"暂存路径：" + shortenPath(effDrawer);
        m_dcRT->DrawTextW(dPathLine.c_str(), static_cast<UINT32>(dPathLine.size()), m_fmtFootnote.Get(),
                          D2D1::RectF(left + 5.0f, card1.bottom + 5.5f, right - 4.0f, card1.bottom + 24.0f),
                          Brush(LerpColor(HexRgba(0x6E6E73, 0.90f), HexRgba(0x98989D, 0.88f), dark)));
        curY = card1.bottom + 29.0f;
    } else {
        curY = card1.bottom + 18.0f;
    }

    DrawSectionHeader(left, right, curY, L"剪贴板", dark);
    const D2D1_RECT_F card2 = D2D1::RectF(left, curY, right, curY + kRowH * 3.0f);
    DrawCardContainer(card2, dark);

    DrawSwitchRow(left, right, card2.top, kRowH, L"同步系统剪贴板", HitKind::SwitchClipboardSync, 8, dark);

    const float p2 = card2.top + kRowH;
    DrawCardDivider(left, right, p2, dark);
    const float pcy2 = p2 + kRowH * 0.5f;
    const bool customPinDir = !m_ctx.config->clipboardPinFolderPath.empty();
    const std::wstring effPin = Config::EffectiveClipboardPinDirectory(*m_ctx.config);
    DrawSingleRowLabel(left, right - 220.0f, p2, kRowH, L"剪贴板固定文件夹", dark);
    bx = right - 15.0f;
    DrawActionPillButton(D2D1::RectF(bx - 74.0f, pcy2 - 12.0f, bx, pcy2 + 12.0f), L"打开文件夹", HitKind::BtnOpenPinDir, dark);
    bx -= 80.0f;
    DrawActionPillButton(D2D1::RectF(bx - 64.0f, pcy2 - 12.0f, bx, pcy2 + 12.0f), L"更改位置", HitKind::BtnChangePinDir, dark);
    bx -= 70.0f;
    if (customPinDir) {
        DrawActionPillButton(D2D1::RectF(bx - 44.0f, pcy2 - 12.0f, bx, pcy2 + 12.0f), L"默认", HitKind::BtnResetPinDir, dark);
    }

    const float p3 = p2 + kRowH;
    DrawCardDivider(left, right, p3, dark);
    const float pcy3 = p3 + kRowH * 0.5f;
    wchar_t pStat[64]{};
    _snwprintf_s(pStat, _TRUNCATE, L"已固定记录 (%d 项)", m_ctx.pinnedClipCount);
    DrawSingleRowLabel(left, right - 150.0f, p3, kRowH, pStat, dark);
    drawDangerPill(D2D1::RectF(right - 15.0f - 84.0f, pcy3 - 12.0f, right - 15.0f, pcy3 + 12.0f),
                   L"清空已固定", m_ctx.pinnedClipCount > 0, HitKind::BtnClearPinnedClips);

    if (m_fmtFootnote) {
        const std::wstring pPathLine = L"固定路径：" + shortenPath(effPin) + L" · 未固定记录仅存于内存";
        m_dcRT->DrawTextW(pPathLine.c_str(), static_cast<UINT32>(pPathLine.size()), m_fmtFootnote.Get(),
                          D2D1::RectF(left + 5.0f, card2.bottom + 5.5f, right - 4.0f, card2.bottom + 24.0f),
                          Brush(LerpColor(HexRgba(0x6E6E73, 0.90f), HexRgba(0x98989D, 0.88f), dark)));
        curY = card2.bottom + 28.0f;
    } else {
        curY = card2.bottom;
    }
}

void SettingsWindow::DrawAboutCategory(float left, float right, float& curY, float dark) {
    constexpr float kHeroH = 84.0f;
    const D2D1_RECT_F card1 = D2D1::RectF(left, curY + 4.0f, right, curY + 4.0f + kHeroH);
    DrawCardContainer(card1, dark);

    const float cy = (card1.top + card1.bottom) * 0.5f;
    const D2D1_RECT_F iconRc = SnapSquareIconRect(left + 44.0f, cy, m_heroPx);
    if (m_aboutHeroBmp) {
        const float scrollPx = m_scrollY * (m_dpi / 96.0f);
        const bool scrollAligned = (std::fabs(scrollPx - std::round(scrollPx)) < 0.02f);
        m_dcRT->DrawBitmap(
            m_aboutHeroBmp.Get(),
            iconRc,
            1.0f,
            scrollAligned ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR
        );
    }

    const D2D1_COLOR_F primary   = LerpColor(HexRgba(0x1D1D1F), HexRgba(0xF5F5F7), dark);
    const D2D1_COLOR_F secondary = LerpColor(HexRgba(0x6E6E73), HexRgba(0x98989D), dark);
    m_dcRT->DrawTextW(L"Wacove", 6, m_fmtHeroTitle.Get(),
                      D2D1::RectF(iconRc.right + 14.0f, cy - 22.0f, right - 150.0f, cy - 1.0f), Brush(primary));

    const std::wstring verLine = L"Version " WACOVE_VERSION_WSTR L" · Native C++20 & Direct2D";
    m_fmtFootnote->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    m_dcRT->DrawTextW(verLine.c_str(), static_cast<UINT32>(verLine.size()), m_fmtFootnote.Get(),
                      D2D1::RectF(iconRc.right + 14.0f, cy + 3.0f, right - 140.0f, cy + 22.0f), Brush(secondary));
    m_fmtFootnote->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

    const D2D1_RECT_F badgeRc = D2D1::RectF(right - 15.0f - 122.0f, cy - 12.5f, right - 15.0f, cy + 12.5f);
    const D2D1_COLOR_F dotCol = m_ctx.isHigherBand ? HexRgba(0x28CD41) : HexRgba(0xFF9F0A);
    m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(badgeRc, 12.5f, 12.5f),
                                 Brush(m_ctx.isHigherBand ? HexRgba(0x28CD41, 0.13f) : HexRgba(0xFF9F0A, 0.14f)));
    m_dcRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(badgeRc.left + 12.5f, cy), 3.2f, 3.2f), Brush(dotCol));

    const wchar_t* bandTxt = m_ctx.isHigherBand ? L"Band 2 内核置顶" : L"Band 1 标准置顶";
    m_dcRT->DrawTextW(bandTxt, static_cast<UINT32>(wcslen(bandTxt)), m_fmtControlBold.Get(),
                      D2D1::RectF(badgeRc.left + 17.5f, badgeRc.top, badgeRc.right - 6.0f, badgeRc.bottom),
                      Brush(dotCol));

    curY = card1.bottom + 18.0f;

    DrawSectionHeader(left, right, curY, L"系统与维护", dark);
    constexpr float kActH = 42.0f;
    const D2D1_RECT_F card2 = D2D1::RectF(left, curY, right, curY + kActH * 3.0f);
    DrawCardContainer(card2, dark);

    struct ActionRow {
        const wchar_t* label;
        HitKind kind;
    };
    const ActionRow actions[3] = {
        { L"打开安装文件夹", HitKind::BtnOpenAppDir },
        { L"打开配置文件夹", HitKind::BtnOpenConfigDir },
        { L"打开日志文件夹", HitKind::BtnOpenLogDir }
    };

    for (int i = 0; i < 3; ++i) {
        const float rTop = card2.top + i * kActH;
        if (i > 0) DrawCardDivider(left, right, rTop, dark);

        const D2D1_RECT_F rowRc = D2D1::RectF(left, rTop, right, rTop + kActH);
        m_hits.push_back(HitBox{ actions[i].kind, 0, rowRc, {}, false });

        if (m_pressedKind == actions[i].kind) {
            const D2D1_RECT_F hl = D2D1::RectF(left + 4.0f, rTop + 2.5f, right - 4.0f, rTop + kActH - 2.5f);
            m_dcRT->FillRoundedRectangle(D2D1::RoundedRect(hl, 8.0f, 8.0f),
                                         Brush(LerpColor(D2D1::ColorF(0, 0, 0, 0.045f), D2D1::ColorF(1, 1, 1, 0.06f), dark)));
        }

        DrawSingleRowLabel(left, right - 40.0f, rTop, kActH, actions[i].label, dark);
        // Crisp macOS disclosure chevron '>'
        const float chX = right - 20.0f;
        const float chY = rTop + kActH * 0.5f;
        auto* cb = Brush(LerpColor(HexRgba(0x3C3C43, 0.36f), HexRgba(0xEBEBF5, 0.36f), dark));
        m_dcRT->DrawLine(D2D1::Point2F(chX - 2.2f, chY - 3.8f), D2D1::Point2F(chX + 1.8f, chY), cb, 1.4f, m_roundStroke.Get());
        m_dcRT->DrawLine(D2D1::Point2F(chX + 1.8f, chY), D2D1::Point2F(chX - 2.2f, chY + 3.8f), cb, 1.4f, m_roundStroke.Get());
    }

    curY = card2.bottom;
}

const SettingsWindow::HitBox* SettingsWindow::HitTest(float dipX, float dipY) const {
    for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it) {
        if (it->rect.bottom <= it->rect.top) continue;
        if (it->isCircle) {
            const float cx = (it->rect.left + it->rect.right) * 0.5f;
            const float cy = (it->rect.top + it->rect.bottom) * 0.5f;
            const float r = (it->rect.right - it->rect.left) * 0.5f;
            const float dx = dipX - cx;
            const float dy = dipY - cy;
            if (dx * dx + dy * dy <= r * r) return &(*it);
        } else {
            if (dipX >= it->rect.left && dipX <= it->rect.right &&
                dipY >= it->rect.top && dipY <= it->rect.bottom) {
                return &(*it);
            }
        }
    }
    return nullptr;
}

void SettingsWindow::SelectCategory(Category cat) {
    if (m_category == cat) return;
    EndEdit(true);
    m_category = cat;
    if (cat == Category::Media) {
        RefreshBetterNcmStatus();
        if (m_ctx.onRequestRefreshMediaSources) {
            m_ctx.onRequestRefreshMediaSources();
        }
    }
    m_scrollY = 0.0f;
    m_scrollTarget = 0.0f;
    m_scrollbarAlpha = 0.0f;
    Render();
}

void SettingsWindow::ToggleWindowPinned() {
    m_isPinned = !m_isPinned;
    if (m_hwnd) {
        SetWindowPos(m_hwnd,
                     m_isPinned ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    // Spring-driven upright pin rotation + elastic pop on the green pin dot
    m_pinStateSpring.SetTarget(m_isPinned ? 1.0f : 0.0f, 0.28f, 0.62f);
    m_trafficDotSpring[2].velocity += m_isPinned ? 2.6f : -1.8f;
    m_dirty = true;
}

void SettingsWindow::BeginEdit(EditTarget target) {
    if (!m_ctx.config || m_editTarget == target) return;
    EndEdit(true);
    m_editTarget = target;
    m_imeComp.clear();
    m_caretVisible = true;
    if (target == EditTarget::FontScale) {
        m_editBuf = std::to_wstring(m_ctx.config->fontScalePercent);
        m_editSelectAll = true;
    } else if (target == EditTarget::WeatherCity) {
        m_editBuf = m_ctx.config->weatherCity;
        m_editSelectAll = false;
    }
    if (m_hwnd) {
        SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
    }
    m_dirty = true;
}

void SettingsWindow::EndEdit(bool commit) {
    if (m_editTarget == EditTarget::None) return;
    const EditTarget finished = m_editTarget;
    const std::wstring text = m_editBuf;
    m_editTarget = EditTarget::None;
    m_editBuf.clear();
    m_imeComp.clear();
    m_editSelectAll = false;
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerCaretBlink);
    }

    if (commit && m_ctx.config) {
        if (finished == EditTarget::FontScale && !text.empty()) {
            const int val = std::clamp(_wtoi(text.c_str()), 75, 135);
            if (val != m_ctx.config->fontScalePercent) {
                m_ctx.config->fontScalePercent = val;
                if (m_ctx.onConfigChanged) m_ctx.onConfigChanged();
            }
        } else if (finished == EditTarget::WeatherCity) {
            const std::wstring clean = TrimWhitespace(text);
            if (clean != m_ctx.config->weatherCity) {
                m_ctx.config->weatherCity = clean;
                if (m_ctx.onConfigChanged) m_ctx.onConfigChanged();
                if (m_ctx.onWeatherCityChanged) m_ctx.onWeatherCityChanged(clean);
            }
        }
    }
    m_dirty = true;
}

void SettingsWindow::UpdateImeCaretPosition() {
    if (!m_hwnd || m_editTarget == EditTarget::None) return;
    HIMC hImc = ImmGetContext(m_hwnd);
    if (!hImc) return;
    const float scale = m_dpi / 96.0f;
    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos.x = static_cast<LONG>(std::lround(m_activeEditRect.left * scale));
    cf.ptCurrentPos.y = static_cast<LONG>(std::lround(m_activeEditRect.bottom * scale));
    ImmSetCompositionWindow(hImc, &cf);
    ImmReleaseContext(m_hwnd, hImc);
}

void SettingsWindow::HandleClick(const HitBox& hit) {
    if (!m_ctx.config) return;

    auto notifyChanged = [&]() {
        if (m_ctx.onConfigChanged) m_ctx.onConfigChanged();
        m_dirty = true;
    };

    switch (hit.kind) {
    case HitKind::TrafficClose:
        Close();
        return;
    case HitKind::TrafficMinimize:
        if (m_hwnd) ShowWindow(m_hwnd, SW_MINIMIZE);
        return;
    case HitKind::TrafficPin:
        ToggleWindowPinned();
        return;
    case HitKind::NavCategory:
        SelectCategory(static_cast<Category>(std::clamp(hit.payload, 0, static_cast<int>(Category::Count) - 1)));
        return;

    case HitKind::SegHoverDelay: {
        static constexpr int kDelays[3] = { 180, 280, 420 };
        m_ctx.config->hoverDelayMs = kDelays[std::clamp(hit.payload, 0, 2)];
        notifyChanged();
        return;
    }
    case HitKind::SegCollapseDelay: {
        static constexpr int kDelays[3] = { 300, 450, 700 };
        m_ctx.config->collapseDelayMs = kDelays[std::clamp(hit.payload, 0, 2)];
        notifyChanged();
        return;
    }
    case HitKind::SegMaxHideMode:
        m_ctx.config->maximizedHideMode = std::clamp(hit.payload, 0, 2);
        notifyChanged();
        return;
    case HitKind::SegEdgeSensitivity:
        m_ctx.config->edgeTriggerSensitivity = std::clamp(hit.payload, 0, 2);
        notifyChanged();
        return;
    case HitKind::SegFontFamily: {
        const bool wantPingFang = (hit.payload == 0);
        if (wantPingFang && !m_hasPingFangInstalled) {
            return;
        }
        if (m_ctx.config->usePingFang != wantPingFang) {
            m_ctx.config->usePingFang = wantPingFang;
            CreateFonts(false);
            notifyChanged();
        }
        return;
    }
    case HitKind::BtnDownloadPingFang:
        StartPingFangDownloadFlow();
        return;
    case HitKind::BtnCancelPingFangDownload:
        CancelPingFangDownload();
        return;
    case HitKind::BtnInstallPingFang:
        InstallDownloadedPingFang();
        return;
    case HitKind::BtnOpenPingFangGithub:
        ShellExecuteW(nullptr, L"open", L"https://github.com/ACT-02/PingFangUI-VF/releases/latest", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    case HitKind::BtnInstallBetterNcm:
        StartBetterNcmDownloadFlow();
        return;
    case HitKind::BtnCancelBetterNcmDownload:
        CancelBetterNcmDownload();
        return;
    case HitKind::BtnLaunchBetterNcm:
        LaunchBetterNcmInstaller();
        return;
    case HitKind::BtnOpenBetterNcmGithub:
        ShellExecuteW(nullptr, L"open", L"https://github.com/std-microblock/BetterNCM-Installer/releases/latest", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    case HitKind::BtnOpenInfLinkGithub:
        ShellExecuteW(nullptr, L"open", L"https://github.com/apoint123/inflink-rs/releases/latest", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    case HitKind::MediaSourceToggle: {
        const int idx = hit.payload;
        if (idx >= 0 && idx < static_cast<int>(m_ctx.mediaSources.size())) {
            auto& src = m_ctx.mediaSources[static_cast<size_t>(idx)];
            const bool nextAllowed = src.isBlocked; // toggle blocked <-> allowed
            src.isBlocked = !nextAllowed;
            if (src.isBlocked) {
                src.isPlaying = false;
            }
            if (m_ctx.onToggleMediaSourceAllowed) {
                m_ctx.onToggleMediaSourceAllowed(src, nextAllowed);
            }
            m_dirty = true;
        }
        return;
    }
    case HitKind::BtnUnblockAllMedia:
        for (auto& src : m_ctx.mediaSources) {
            src.isBlocked = false;
        }
        if (m_ctx.onUnblockAllMediaSources) {
            m_ctx.onUnblockAllMediaSources();
        }
        m_dirty = true;
        return;
    case HitKind::SegFontWeight: {
        const int w = std::clamp(hit.payload, 0, 4);
        if (m_ctx.config->fontWeightTier != w) {
            m_ctx.config->fontWeightTier = w;
            CreateFonts();
            notifyChanged();
        }
        return;
    }
    case HitKind::ThemeCard: {
        const int mode = std::clamp(hit.payload, 0, 2);
        if (m_ctx.config->settingsTheme != mode) {
            m_ctx.config->settingsTheme = mode;
            m_darkTarget = ResolveIsDarkTheme() ? 1.0f : 0.0f;
            notifyChanged();
        }
        return;
    }
    case HitKind::ScalePrev: {
        const int next = std::clamp(((m_ctx.config->fontScalePercent - 1) / 5) * 5, 75, 135);
        if (next != m_ctx.config->fontScalePercent) {
            m_ctx.config->fontScalePercent = next;
            notifyChanged();
        }
        return;
    }
    case HitKind::ScaleNext: {
        const int next = std::clamp(((m_ctx.config->fontScalePercent / 5) + 1) * 5, 75, 135);
        if (next != m_ctx.config->fontScalePercent) {
            m_ctx.config->fontScalePercent = next;
            notifyChanged();
        }
        return;
    }
    case HitKind::ScaleReset:
        if (m_ctx.config->fontScalePercent != 100) {
            m_ctx.config->fontScalePercent = 100;
            notifyChanged();
        }
        return;
    case HitKind::ScaleEditBox:
        if (m_editTarget != EditTarget::FontScale) {
            BeginEdit(EditTarget::FontScale);
        } else {
            m_editSelectAll = true;
            m_dirty = true;
        }
        return;
    case HitKind::CityEditBox:
        BeginEdit(EditTarget::WeatherCity);
        return;
    case HitKind::CityClearAuto:
        if (!m_ctx.config->weatherCity.empty()) {
            m_ctx.config->weatherCity.clear();
            notifyChanged();
            if (m_ctx.onWeatherCityChanged) m_ctx.onWeatherCityChanged(L"");
        }
        return;
    case HitKind::BtnRefreshWeather:
        if (m_ctx.onRefreshWeather) m_ctx.onRefreshWeather();
        return;
    case HitKind::BtnOpenRemindersDir: {
        const std::wstring remFile = Config::DataDirectory() + L"\\reminders.json";
        if (GetFileAttributesW(remFile.c_str()) != INVALID_FILE_ATTRIBUTES) {
            const std::wstring args = L"/select,\"" + remFile + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        } else {
            const std::wstring dir = Config::DataDirectory();
            ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return;
    }
    case HitKind::BtnClearReminderHistory:
        if (m_ctx.completedHistoryCount > 0) {
            m_confirmModal = ConfirmModalKind::ClearReminderHistory;
            m_confirmDeleteSpring.SetTarget(1.0f, 0.22f, 0.80f);
            m_dirty = true;
        }
        return;
    case HitKind::BtnOpenDrawerDir: {
        const std::wstring d = Config::EffectiveDrawerDirectory(*m_ctx.config);
        ShellExecuteW(nullptr, L"open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    case HitKind::BtnChangeDrawerDir: {
        const std::wstring cur = Config::EffectiveDrawerDirectory(*m_ctx.config);
        const std::wstring picked = PickDrawerFolderDialog(L"选择文件抽屉暂存文件夹", cur);
        if (!picked.empty() && picked != m_ctx.config->drawerFolderPath) {
            m_ctx.config->drawerFolderPath = picked;
            if (m_ctx.onDrawerFolderChanged) m_ctx.onDrawerFolderChanged();
            else notifyChanged();
            m_dirty = true;
        }
        return;
    }
    case HitKind::BtnResetDrawerDir:
        if (!m_ctx.config->drawerFolderPath.empty()) {
            m_ctx.config->drawerFolderPath.clear();
            if (m_ctx.onDrawerFolderChanged) m_ctx.onDrawerFolderChanged();
            else notifyChanged();
            m_dirty = true;
        }
        return;
    case HitKind::BtnClearDrawerFiles:
        if (m_ctx.drawerFileCount > 0) {
            m_confirmModal = ConfirmModalKind::ClearDrawerFiles;
            m_confirmDeleteSpring.SetTarget(1.0f, 0.22f, 0.80f);
            m_dirty = true;
        }
        return;
    case HitKind::BtnOpenPinDir: {
        const std::wstring d = Config::EffectiveClipboardPinDirectory(*m_ctx.config);
        ShellExecuteW(nullptr, L"open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    case HitKind::BtnChangePinDir: {
        const std::wstring cur = Config::EffectiveClipboardPinDirectory(*m_ctx.config);
        const std::wstring picked = PickDrawerFolderDialog(L"选择剪贴板固定文件夹", cur);
        if (!picked.empty() && picked != m_ctx.config->clipboardPinFolderPath) {
            m_ctx.config->clipboardPinFolderPath = picked;
            if (m_ctx.onDrawerFolderChanged) m_ctx.onDrawerFolderChanged();
            else notifyChanged();
            m_dirty = true;
        }
        return;
    }
    case HitKind::BtnResetPinDir:
        if (!m_ctx.config->clipboardPinFolderPath.empty()) {
            m_ctx.config->clipboardPinFolderPath.clear();
            if (m_ctx.onDrawerFolderChanged) m_ctx.onDrawerFolderChanged();
            else notifyChanged();
            m_dirty = true;
        }
        return;
    case HitKind::BtnClearPinnedClips:
        if (m_ctx.pinnedClipCount > 0) {
            m_confirmModal = ConfirmModalKind::ClearPinnedClips;
            m_confirmDeleteSpring.SetTarget(1.0f, 0.22f, 0.80f);
            m_dirty = true;
        }
        return;
    case HitKind::ModalBackdropCancel:
    case HitKind::ModalCancelDelete:
        if (m_confirmModal != ConfirmModalKind::None) {
            m_confirmModal = ConfirmModalKind::None;
            m_confirmDeleteSpring.SetTarget(0.0f, 0.18f, 0.86f);
            m_dirty = true;
        }
        return;
    case HitKind::ModalConfirmDelete:
        if (m_confirmModal != ConfirmModalKind::None) {
            const ConfirmModalKind kind = m_confirmModal;
            m_confirmModal = ConfirmModalKind::None;
            m_confirmDeleteSpring.SetTarget(0.0f, 0.18f, 0.86f);
            if (kind == ConfirmModalKind::ClearReminderHistory && m_ctx.completedHistoryCount > 0 && m_ctx.onClearReminderHistory) {
                m_ctx.onClearReminderHistory();
            } else if (kind == ConfirmModalKind::ClearDrawerFiles && m_ctx.drawerFileCount > 0 && m_ctx.onClearDrawerFiles) {
                m_ctx.onClearDrawerFiles();
            } else if (kind == ConfirmModalKind::ClearPinnedClips && m_ctx.pinnedClipCount > 0 && m_ctx.onClearPinnedClips) {
                m_ctx.onClearPinnedClips();
            }
            m_dirty = true;
        }
        return;
    case HitKind::BtnOpenConfigDir: {
        Config::EnsureDefaultFileExists();
        const std::wstring cfgFile = Config::ConfigFilePath();
        const std::wstring args = L"/select,\"" + cfgFile + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        return;
    }
    case HitKind::BtnOpenAppDir: {
        wchar_t exePath[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0) {
            const std::wstring args = std::wstring(L"/select,\"") + exePath + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        }
        return;
    }
    case HitKind::BtnOpenLogDir: {
        const std::wstring dir = Log::LogDirectory();
        ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    default:
        return;
    }
}

LRESULT CALLBACK SettingsWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        return self->WndProc(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    const float scale = m_dpi / 96.0f;

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ACTIVATE: {
        const bool active = (LOWORD(wp) != WA_INACTIVE);
        if (m_isActiveWindow != active) {
            m_isActiveWindow = active;
            if (!active) {
                EndEdit(true);
            } else if (m_category == Category::Media) {
                RefreshBetterNcmStatus();
            }
            m_dirty = true;
        }
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            const bool isHandLink =
                (m_hoveredKind == HitKind::BtnInstallBetterNcm ||
                 m_hoveredKind == HitKind::BtnCancelBetterNcmDownload ||
                 m_hoveredKind == HitKind::BtnLaunchBetterNcm ||
                 m_hoveredKind == HitKind::BtnOpenBetterNcmGithub ||
                 m_hoveredKind == HitKind::BtnOpenInfLinkGithub);
            if (isHandLink) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;

    case WM_SETTINGCHANGE:
        if (m_ctx.config && m_ctx.config->settingsTheme == 0) {
            m_darkTarget = ResolveIsDarkTheme() ? 1.0f : 0.0f;
            m_dirty = true;
        }
        return 0;

    case WM_DPICHANGED: {
        const UINT newDpi = HIWORD(wp);
        if (newDpi > 0) {
            m_dpi = static_cast<float>(newDpi);
            const float newScale = m_dpi / 96.0f;
            const int winW = static_cast<int>(std::lround((m_bodyW + 2.0f * m_shadowPad) * newScale));
            const int winH = static_cast<int>(std::lround((m_bodyH + 2.0f * m_shadowPad) * newScale));
            const auto* suggested = reinterpret_cast<const RECT*>(lp);
            const int nx = suggested ? suggested->left : 0;
            const int ny = suggested ? suggested->top : 0;
            SetWindowPos(hwnd, nullptr, nx, ny, winW, winH,
                         SWP_NOZORDER | SWP_NOACTIVATE | (suggested ? 0 : SWP_NOMOVE));
            CreateLayeredSurface(static_cast<uint32_t>(winW), static_cast<uint32_t>(winH));
            EnsureDeviceResources();
            Render();
        }
        return 0;
    }

    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        const float dipX = static_cast<float>(pt.x) / scale;
        const float dipY = static_cast<float>(pt.y) / scale;

        // Clicks in the outer drop-shadow margin pass transparently through
        if (dipX < m_shadowPad || dipX > m_shadowPad + m_bodyW ||
            dipY < m_shadowPad || dipY > m_shadowPad + m_bodyH) {
            return HTTRANSPARENT;
        }

        const float localX = dipX - m_shadowPad;
        const float localY = dipY - m_shadowPad;
        const bool inTraffic = (localX >= 8.0f && localX <= 100.0f && localY >= 8.0f && localY <= 46.0f);

        if (localY >= 0.0f && localY < 50.0f && !inTraffic) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) return 0;
        break;

    case WM_NCMOUSEMOVE:
        if (m_inTrafficGroup || m_hoveredKind != HitKind::None) {
            m_inTrafficGroup = false;
            m_trafficGroupSpring.SetTarget(0.0f, 0.24f, 0.78f);
            for (auto& ds : m_trafficDotSpring) ds.SetTarget(1.0f, 0.24f, 0.76f);
            m_hoveredKind = HitKind::None;
            m_hoveredPayload = -1;
            m_dirty = true;
        }
        break;

    case WM_MOUSEMOVE: {
        if (!m_trackingMouse) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            m_trackingMouse = true;
        }

        const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / scale;
        const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / scale;

        // Active pill-switch drag: stretch & follow cursor horizontally without committing yet!
        if (m_dragSwitchSlot >= 0) {
            if (std::fabs(dipX - m_dragStartDipX) > 2.2f) {
                m_switchWasDragged = true;
            }
            if (m_switchWasDragged) {
                const float trackSpan = std::max(10.0f, (m_dragSwitchTrack.right - m_dragSwitchTrack.left) - 16.0f);
                const float rawPos = (dipX - (m_dragSwitchTrack.left + 8.0f)) / trackSpan;
                m_switchPos[static_cast<size_t>(m_dragSwitchSlot)].SetTarget(
                    std::clamp(rawPos, 0.0f, 1.0f), 0.06f, 0.94f);
                m_dirty = true;
            }
            return 0;
        }

        const float localX = dipX - m_shadowPad;
        const float localY = dipY - m_shadowPad;
        const bool nowInTraffic = (localX >= 9.0f && localX <= 98.0f && localY >= 9.0f && localY <= 44.0f);
        if (nowInTraffic != m_inTrafficGroup) {
            m_inTrafficGroup = nowInTraffic;
            m_trafficGroupSpring.SetTarget(nowInTraffic ? 1.0f : 0.0f,
                                           nowInTraffic ? 0.22f : 0.25f,
                                           nowInTraffic ? 0.65f : 0.78f);
            m_dirty = true;
        }

        const HitBox* hit = HitTest(dipX, dipY);
        const HitKind nextKind = hit ? hit->kind : HitKind::None;
        const int nextPayload = hit ? hit->payload : -1;

        if (nextKind != m_hoveredKind || nextPayload != m_hoveredPayload) {
            constexpr HitKind kTraffic[3] = { HitKind::TrafficClose, HitKind::TrafficMinimize, HitKind::TrafficPin };
            for (int i = 0; i < 3; ++i) {
                if (m_pressedKind == kTraffic[i]) continue;
                const bool dotHov = (nextKind == kTraffic[i]);
                m_trafficDotSpring[static_cast<size_t>(i)].SetTarget(
                    dotHov ? 1.13f : 1.0f,
                    dotHov ? 0.20f : 0.24f,
                    dotHov ? 0.60f : 0.74f);
            }
            m_hoveredKind = nextKind;
            m_hoveredPayload = nextPayload;
            m_dirty = true;
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        m_inTrafficGroup = false;
        m_trafficGroupSpring.SetTarget(0.0f, 0.24f, 0.78f);
        for (auto& ds : m_trafficDotSpring) ds.SetTarget(1.0f, 0.24f, 0.76f);
        m_hoveredKind = HitKind::None;
        m_hoveredPayload = -1;
        m_dirty = true;
        return 0;

    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / scale;
        const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
        const HitBox* hit = HitTest(dipX, dipY);

        if (m_editTarget == EditTarget::FontScale && (!hit || hit->kind != HitKind::ScaleEditBox)) {
            EndEdit(true);
        } else if (m_editTarget == EditTarget::WeatherCity && (!hit || hit->kind != HitKind::CityEditBox)) {
            EndEdit(true);
        }

        m_pressedKind = hit ? hit->kind : HitKind::None;
        m_pressedPayload = hit ? hit->payload : -1;

        constexpr HitKind kTraffic[3] = { HitKind::TrafficClose, HitKind::TrafficMinimize, HitKind::TrafficPin };
        for (int i = 0; i < 3; ++i) {
            if (m_pressedKind == kTraffic[i]) {
                m_trafficDotSpring[static_cast<size_t>(i)].SetTarget(0.88f, 0.11f, 0.84f);
            }
        }

        const int swSlot = hit
            ? SwitchSlotFromKind(static_cast<int>(hit->kind), static_cast<int>(HitKind::SwitchAutoStart))
            : -1;
        if (swSlot >= 0 && hit) {
            // Elongate horizontal pill thumb immediately; defer state commit until WM_LBUTTONUP
            m_dragSwitchSlot = swSlot;
            m_dragSwitchKind = hit->kind;
            m_dragSwitchTrack = hit->trackRect;
            m_dragStartDipX = dipX;
            m_switchWasDragged = false;
            m_switchPress[static_cast<size_t>(swSlot)].SetTarget(1.0f, 0.14f, 0.84f);
        }

        SetCapture(hwnd);
        m_dirty = true;
        return 0;
    }

    case WM_LBUTTONUP: {
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / scale;
        const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
        const HitBox* hit = HitTest(dipX, dipY);

        if (m_dragSwitchSlot >= 0) {
            const int slot = m_dragSwitchSlot;
            const HitKind startKind = m_dragSwitchKind;
            const bool dragged = m_switchWasDragged;
            m_dragSwitchSlot = -1;
            m_dragSwitchKind = HitKind::None;
            m_switchWasDragged = false;
            m_switchPress[static_cast<size_t>(slot)].SetTarget(0.0f, 0.22f, 0.74f);

            const bool oldVal = GetSwitchConfigValue(slot);
            bool finalVal = oldVal;
            if (dragged) {
                // Commit wherever the stretched capsule was dragged to on release
                finalVal = (m_switchPos[static_cast<size_t>(slot)].target >= 0.5f);
            } else if (hit && hit->kind == startKind) {
                // Clean click without drag: toggle on release
                finalVal = !oldVal;
            }
            CommitSwitchValue(slot, finalVal);
            m_pressedKind = HitKind::None;
            m_pressedPayload = -1;
            return 0;
        }

        const HitKind pressedK = m_pressedKind;
        const int pressedP = m_pressedPayload;
        m_pressedKind = HitKind::None;
        m_pressedPayload = -1;

        constexpr HitKind kTraffic[3] = { HitKind::TrafficClose, HitKind::TrafficMinimize, HitKind::TrafficPin };
        for (int i = 0; i < 3; ++i) {
            if (pressedK == kTraffic[i]) {
                const bool stillHov = (hit && hit->kind == kTraffic[i]);
                m_trafficDotSpring[static_cast<size_t>(i)].SetTarget(
                    stillHov ? 1.13f : 1.0f, 0.24f, 0.54f);
            }
        }
        m_dirty = true;

        if (hit && hit->kind == pressedK && hit->payload == pressedP) {
            HandleClick(*hit);
        }
        return 0;
    }

    case WM_CANCELMODE:
        if (m_dragSwitchSlot >= 0) {
            const int slot = m_dragSwitchSlot;
            m_dragSwitchSlot = -1;
            m_switchWasDragged = false;
            m_switchPress[static_cast<size_t>(slot)].SetTarget(0.0f, 0.20f, 0.76f);
            m_switchPos[static_cast<size_t>(slot)].SetTarget(GetSwitchConfigValue(slot) ? 1.0f : 0.0f, 0.22f, 0.80f);
            m_dirty = true;
        }
        m_pressedKind = HitKind::None;
        m_pressedPayload = -1;
        return 0;

    case WM_APP_FONT_DL_PROGRESS:
        m_dirty = true;
        Render();
        return 0;

    case WM_APP_BETTERNCM_DL_PROGRESS:
        RefreshBetterNcmStatus();
        if (wp == 1 && g_betterNcmDl.state.load() == static_cast<int>(BetterNcmDlState::ReadyToLaunch)) {
            LaunchBetterNcmInstaller();
        }
        m_dirty = true;
        Render();
        return 0;

    case WM_MOUSEWHEEL:
        if (m_confirmModal == ConfirmModalKind::None && m_maxScrollY > 0.5f) {
            const float notches = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / static_cast<float>(WHEEL_DELTA);
            m_scrollTarget = std::clamp(m_scrollTarget - notches * 44.0f, 0.0f, m_maxScrollY);
            m_scrollbarAlpha = 1.0f;
            m_lastScrollTickMs = GetTickCount64();
            m_dirty = true;
        }
        return 0;

    case WM_TIMER:
        if (wp == kTimerCaretBlink && m_editTarget != EditTarget::None) {
            m_caretVisible = !m_caretVisible;
            m_dirty = true;
        }
        return 0;

    case WM_IME_STARTCOMPOSITION:
        UpdateImeCaretPosition();
        break;

    case WM_IME_COMPOSITION:
        if (m_editTarget == EditTarget::WeatherCity) {
            UpdateImeCaretPosition();
            HIMC hImc = ImmGetContext(hwnd);
            if (hImc) {
                if (lp & GCS_COMPSTR) {
                    const LONG bytes = ImmGetCompositionStringW(hImc, GCS_COMPSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring comp(static_cast<size_t>(bytes / sizeof(wchar_t)), L'\0');
                        ImmGetCompositionStringW(hImc, GCS_COMPSTR, comp.data(), static_cast<DWORD>(bytes));
                        m_imeComp = std::move(comp);
                    } else {
                        m_imeComp.clear();
                    }
                    m_dirty = true;
                }
                if (lp & GCS_RESULTSTR) {
                    const LONG bytes = ImmGetCompositionStringW(hImc, GCS_RESULTSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring res(static_cast<size_t>(bytes / sizeof(wchar_t)), L'\0');
                        ImmGetCompositionStringW(hImc, GCS_RESULTSTR, res.data(), static_cast<DWORD>(bytes));
                        if (m_editBuf.size() + res.size() <= 48) {
                            m_editBuf += res;
                        }
                    }
                    m_imeComp.clear();
                    m_caretVisible = true;
                    m_dirty = true;
                    ImmReleaseContext(hwnd, hImc);
                    return 0;
                }
                ImmReleaseContext(hwnd, hImc);
            }
        }
        break;

    case WM_IME_ENDCOMPOSITION:
        if (!m_imeComp.empty()) {
            m_imeComp.clear();
            m_dirty = true;
        }
        break;

    case WM_KEYDOWN:
        if (m_editTarget != EditTarget::None) {
            switch (wp) {
            case VK_RETURN: EndEdit(true); return 0;
            case VK_ESCAPE: EndEdit(false); return 0;
            case VK_BACK:
            case VK_DELETE:
                if (m_editSelectAll) {
                    m_editBuf.clear();
                    m_editSelectAll = false;
                } else if (!m_editBuf.empty()) {
                    m_editBuf.pop_back();
                }
                m_caretVisible = true;
                m_dirty = true;
                return 0;
            case VK_UP:
            case VK_DOWN:
                if (m_editTarget == EditTarget::FontScale) {
                    int cur = m_editBuf.empty()
                        ? (m_ctx.config ? m_ctx.config->fontScalePercent : 100)
                        : _wtoi(m_editBuf.c_str());
                    cur = std::clamp(cur + (wp == VK_UP ? 1 : -1), 75, 135);
                    m_editBuf = std::to_wstring(cur);
                    m_editSelectAll = false;
                    m_caretVisible = true;
                    m_dirty = true;
                    return 0;
                }
                break;
            default:
                break;
            }
        } else if (wp == VK_ESCAPE) {
            if (m_confirmModal != ConfirmModalKind::None) {
                m_confirmModal = ConfirmModalKind::None;
                m_confirmDeleteSpring.SetTarget(0.0f, 0.18f, 0.86f);
                m_dirty = true;
                return 0;
            }
            Close();
            return 0;
        }
        break;

    case WM_CHAR: {
        wchar_t ch = static_cast<wchar_t>(wp);
        if (m_editTarget == EditTarget::FontScale) {
            if (ch >= 0xFF10 && ch <= 0xFF19) ch = static_cast<wchar_t>(L'0' + (ch - 0xFF10));
            if (ch >= L'0' && ch <= L'9') {
                if (m_editSelectAll) {
                    m_editBuf.clear();
                    m_editSelectAll = false;
                }
                if (m_editBuf.size() < 3) {
                    m_editBuf.push_back(ch);
                    m_caretVisible = true;
                    m_dirty = true;
                }
            }
            return 0;
        }
        if (m_editTarget == EditTarget::WeatherCity) {
            if (ch >= 0x20 && ch != 0x7F && m_editBuf.size() < 48) {
                m_editBuf.push_back(ch);
                m_caretVisible = true;
                m_dirty = true;
            }
            return 0;
        }
        break;
    }

    case WM_CLOSE:
        Close();
        return 0;

    case WM_NCDESTROY:
        if (g_pingFangDl.notifyHwnd.load() == hwnd) {
            g_pingFangDl.notifyHwnd.store(nullptr);
        }
        if (g_betterNcmDl.notifyHwnd.load() == hwnd) {
            g_betterNcmDl.notifyHwnd.store(nullptr);
        }
        m_hwnd = nullptr;
        ReleaseAllResources();
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace yland
