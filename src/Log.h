#pragma once

#include <string>

namespace yland {

class Log {
public:
    static void Init(bool verbose = false);
    static void Shutdown();
    static void Info(const wchar_t* fmt, ...);
    static void Warn(const wchar_t* fmt, ...);
    static void Error(const wchar_t* fmt, ...);
    static void Verbose(const wchar_t* fmt, ...);
    static std::wstring LogDirectory();
    static std::wstring LogFilePath();

private:
    static void Write(const wchar_t* level, const wchar_t* msg);
    static void RotateIfNeeded();
};

} // namespace yland
