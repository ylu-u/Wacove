#include "Log.h"

#include <windows.h>
#include <shlobj.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace yland {

namespace {
std::mutex g_logMutex;
HANDLE g_logFile = INVALID_HANDLE_VALUE;
bool g_verbose = false;
std::wstring g_logDir;
std::wstring g_logPath;
constexpr ULONGLONG kMaxLogSize = 1024ull * 1024ull; // 1 MB
void MoveLegacyLogItem(const std::wstring& src, const std::wstring& dst) {
    if (GetFileAttributesW(src.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return;
    }
    MoveFileExW(src.c_str(), dst.c_str(), 0);
}

void MigrateLegacyCrashDir(const std::wstring& srcDir, const std::wstring& dstDir) {
    const DWORD attr = GetFileAttributesW(srcDir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return;
    }
    CreateDirectoryW(dstDir.c_str(), nullptr);
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((srcDir + L"\\*").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        RemoveDirectoryW(srcDir.c_str());
        return;
    }
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            MoveLegacyLogItem(srcDir + L"\\" + fd.cFileName, dstDir + L"\\" + fd.cFileName);
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
    RemoveDirectoryW(srcDir.c_str());
}

} // namespace

std::wstring Log::LogDirectory() {
    if (!g_logDir.empty()) {
        return g_logDir;
    }
    std::wstring rootDir = L".";
    PWSTR localAppData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        rootDir = std::wstring(localAppData) + L"\\Wacove";
        CoTaskMemFree(localAppData);
    }
    CreateDirectoryW(rootDir.c_str(), nullptr);
    g_logDir = rootDir + L"\\logs";
    CreateDirectoryW(g_logDir.c_str(), nullptr);

    // One-time move of legacy root-level logs and crash dumps into LocalAppData\Wacove\logs
    MoveLegacyLogItem(rootDir + L"\\wacove.log", g_logDir + L"\\wacove.log");
    MoveLegacyLogItem(rootDir + L"\\wacove.log.1", g_logDir + L"\\wacove.log.1");
    MigrateLegacyCrashDir(rootDir + L"\\crash", g_logDir + L"\\crash");

    g_logPath = g_logDir + L"\\wacove.log";
    return g_logDir;
}

std::wstring Log::LogFilePath() {
    if (g_logPath.empty()) {
        LogDirectory();
    }
    return g_logPath;
}

void Log::Init(bool verbose) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_verbose = verbose;
    LogDirectory();
    RotateIfNeeded();
    if (g_logFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_logFile);
    }
    g_logFile = CreateFileW(
        g_logPath.c_str(),
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
}

void Log::Shutdown() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_logFile);
        g_logFile = INVALID_HANDLE_VALUE;
    }
}

void Log::RotateIfNeeded() {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &fad)) {
        ULONGLONG size = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        if (size >= kMaxLogSize) {
            if (g_logFile != INVALID_HANDLE_VALUE) {
                CloseHandle(g_logFile);
                g_logFile = INVALID_HANDLE_VALUE;
            }
            std::wstring oldPath = g_logPath + L".1";
            MoveFileExW(g_logPath.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
}

void Log::Write(const wchar_t* level, const wchar_t* msg) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile == INVALID_HANDLE_VALUE) {
        return;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    wchar_t line[2048];
    int n = _snwprintf_s(
        line, _TRUNCATE,
        L"%04u-%02u-%02u %02u:%02u:%02u.%03u [%s] %s\r\n",
        st.wYear, st.wMonth, st.wDay,
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
        level, msg
    );
    if (n <= 0) {
        return;
    }

    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, line, n, nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) {
        return;
    }
    std::string utf8(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, line, n, utf8.data(), utf8Len, nullptr, nullptr);

    DWORD written = 0;
    WriteFile(g_logFile, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);

    // Periodically rotate
    LARGE_INTEGER fileSize{};
    if (GetFileSizeEx(g_logFile, &fileSize) && static_cast<ULONGLONG>(fileSize.QuadPart) >= kMaxLogSize) {
        RotateIfNeeded();
        g_logFile = CreateFileW(
            g_logPath.c_str(),
            FILE_APPEND_DATA,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        );
    }
}

void Log::Info(const wchar_t* fmt, ...) {
    wchar_t buf[1536];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, args);
    va_end(args);
    Write(L"INFO", buf);
}

void Log::Warn(const wchar_t* fmt, ...) {
    wchar_t buf[1536];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, args);
    va_end(args);
    Write(L"WARN", buf);
}

void Log::Error(const wchar_t* fmt, ...) {
    wchar_t buf[1536];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, args);
    va_end(args);
    Write(L"ERROR", buf);
}

void Log::Verbose(const wchar_t* fmt, ...) {
    if (!g_verbose) {
        return;
    }
    wchar_t buf[1536];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, args);
    va_end(args);
    Write(L"DEBUG", buf);
}

} // namespace yland
