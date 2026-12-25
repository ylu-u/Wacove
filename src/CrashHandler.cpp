#include "CrashHandler.h"
#include "Log.h"

#include <windows.h>
#include <dbghelp.h>

#include <cstdio>
#include <string>

namespace yland {

namespace {

LONG WINAPI UnhandledExceptionCallback(EXCEPTION_POINTERS* exInfo) {
    std::wstring crashDir = Log::LogDirectory() + L"\\crash";
    CreateDirectoryW(crashDir.c_str(), nullptr);

    SYSTEMTIME st{};
    GetLocalTime(&st);

    wchar_t fileName[128];
    _snwprintf_s(
        fileName, _TRUNCATE,
        L"\\wacove_%04u%02u%02u_%02u%02u%02u.dmp",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond
    );
    std::wstring dumpPath = crashDir + fileName;

    HANDLE hFile = CreateFileW(
        dumpPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (hFile != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = GetCurrentThreadId();
        mei.ExceptionPointers = exInfo;
        mei.ClientPointers = FALSE;

        MiniDumpWriteDump(
            GetCurrentProcess(),
            GetCurrentProcessId(),
            hFile,
            MiniDumpNormal,
            exInfo ? &mei : nullptr,
            nullptr,
            nullptr
        );
        CloseHandle(hFile);
        Log::Error(L"Unhandled exception caught; minidump saved to %s", dumpPath.c_str());
    }

    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

void CrashHandler::Install() {
    SetUnhandledExceptionFilter(UnhandledExceptionCallback);
}

} // namespace yland
