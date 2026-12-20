#include "Config.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <string>

namespace yland {

std::wstring Config::ConfigDirectory() {
    PWSTR appData = nullptr;
    std::wstring dir = L".";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
        const std::wstring base(appData);
        dir = base + L"\\Wacove";
        CreateDirectoryW(dir.c_str(), nullptr);

        // One-time seamless migration from legacy YLand data directory (never overwrites existing Wacove files)
        const std::wstring legacyDir = base + L"\\YLand";
        const wchar_t* migrateFiles[2] = { L"\\config.ini", L"\\reminders.json" };
        for (const wchar_t* rel : migrateFiles) {
            const std::wstring src = legacyDir + rel;
            const std::wstring dst = dir + rel;
            if (GetFileAttributesW(src.c_str()) != INVALID_FILE_ATTRIBUTES &&
                GetFileAttributesW(dst.c_str()) == INVALID_FILE_ATTRIBUTES) {
                CopyFileW(src.c_str(), dst.c_str(), TRUE);
            }
        }
        CoTaskMemFree(appData);
    } else {
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    return dir;
}

std::wstring Config::ConfigFilePath() {
    return ConfigDirectory() + L"\\config.ini";
}

void Config::EnsureDefaultFileExists() {
    std::wstring path = ConfigFilePath();
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) {
        return;
    }

    const char* defaultIni =
        "[notch]\r\n"
        "collapsed_width=156\r\n"
        "collapsed_height=0\r\n"
        "expanded_width=480\r\n"
        "expanded_height=148\r\n"
        "hover_expand=1\r\n"
        "hover_delay_ms=280\r\n"
        "collapse_delay_ms=450\r\n"
        "\r\n"
        "[behavior]\r\n"
        "hide_in_fullscreen=1\r\n"
        "\r\n"
        "[appearance]\r\n"
        "use_pingfang=1\r\n"
        "font_weight=3\r\n"
        "font_scale=100\r\n"
        "show_translation=1\r\n"
        "cover_glow=1\r\n"
        "\r\n"
        "[zorder]\r\n"
        "guard=1\r\n"
        "safety_interval_ms=1500\r\n";

    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hFile, defaultIni, static_cast<DWORD>(strlen(defaultIni)), &written, nullptr);
        CloseHandle(hFile);
    }
}

AppConfig Config::Load() {
    EnsureDefaultFileExists();
    std::wstring path = ConfigFilePath();
    AppConfig cfg{};

    cfg.collapsedWidth = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"notch", L"collapsed_width", 156, path.c_str())),
        110, 360);
    cfg.collapsedHeight = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"notch", L"collapsed_height", 0, path.c_str())),
        0, 64);
    cfg.expandedWidth = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"notch", L"expanded_width", 480, path.c_str())),
        380, 900);
    cfg.expandedHeight = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"notch", L"expanded_height", 148, path.c_str())),
        120, 360);
    cfg.hoverExpand = GetPrivateProfileIntW(L"notch", L"hover_expand", 1, path.c_str()) != 0;
    cfg.hoverDelayMs = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"notch", L"hover_delay_ms", 280, path.c_str())),
        50, 2000);
    cfg.collapseDelayMs = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"notch", L"collapse_delay_ms", 450, path.c_str())),
        100, 3000);

    cfg.hideInFullscreen = GetPrivateProfileIntW(L"behavior", L"hide_in_fullscreen", 1, path.c_str()) != 0;

    cfg.usePingFang = GetPrivateProfileIntW(L"appearance", L"use_pingfang", 1, path.c_str()) != 0;
    cfg.fontWeightTier = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"appearance", L"font_weight", 3, path.c_str())),
        0, 4);
    cfg.fontScalePercent = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"appearance", L"font_scale", 100, path.c_str())),
        75, 135);
    cfg.showTranslation = GetPrivateProfileIntW(L"appearance", L"show_translation", 1, path.c_str()) != 0;
    cfg.coverGlow = GetPrivateProfileIntW(L"appearance", L"cover_glow", 1, path.c_str()) != 0;

    // Topmost guard stays permanently enabled (automatically bypassed in Kernel Band 2 / UIAccess)
    cfg.zorderGuard = true;
    cfg.safetyIntervalMs = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"zorder", L"safety_interval_ms", 1500, path.c_str())),
        500, 30000);

    wchar_t cityBuf[128]{};
    const DWORD cityLen = GetPrivateProfileStringW(
        L"weather", L"city", L"", cityBuf, static_cast<DWORD>(std::size(cityBuf)), path.c_str()
    );
    if (cityLen > 0) {
        cfg.weatherCity.assign(cityBuf, cityLen);
    }

    return cfg;
}

void Config::Save(const AppConfig& cfg) {
    EnsureDefaultFileExists();
    const std::wstring path = ConfigFilePath();
    const wchar_t* p = path.c_str();

    WritePrivateProfileStringW(L"notch", L"hover_expand", cfg.hoverExpand ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"behavior", L"hide_in_fullscreen", cfg.hideInFullscreen ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"appearance", L"use_pingfang", cfg.usePingFang ? L"1" : L"0", p);
    const std::wstring weightStr = std::to_wstring(std::clamp(cfg.fontWeightTier, 0, 4));
    WritePrivateProfileStringW(L"appearance", L"font_weight", weightStr.c_str(), p);
    const std::wstring scaleStr = std::to_wstring(std::clamp(cfg.fontScalePercent, 75, 135));
    WritePrivateProfileStringW(L"appearance", L"font_scale", scaleStr.c_str(), p);
    WritePrivateProfileStringW(L"appearance", L"show_translation", cfg.showTranslation ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"appearance", L"cover_glow", cfg.coverGlow ? L"1" : L"0", p);
}

bool Config::IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0,
        KEY_QUERY_VALUE,
        &hKey
    ) != ERROR_SUCCESS || !hKey) {
        return false;
    }
    DWORD type = 0;
    DWORD cbData = 0;
    const LSTATUS st = RegQueryValueExW(hKey, L"Wacove", nullptr, &type, nullptr, &cbData);
    RegCloseKey(hKey);
    return (st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && cbData > sizeof(wchar_t));
}

bool Config::SetAutoStartEnabled(bool enabled) {
    HKEY hKey = nullptr;
    const LSTATUS openSt = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE,
        nullptr,
        &hKey,
        nullptr
    );
    if (openSt != ERROR_SUCCESS || !hKey) {
        return false;
    }

    bool ok = false;
    if (enabled) {
        wchar_t exeBuf[MAX_PATH]{};
        const DWORD len = GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            std::wstring quoted = L"\"";
            quoted.append(exeBuf, len);
            quoted.push_back(L'"');
            const DWORD byteSize = static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t));
            ok = (RegSetValueExW(
                hKey,
                L"Wacove",
                0,
                REG_SZ,
                reinterpret_cast<const BYTE*>(quoted.c_str()),
                byteSize
            ) == ERROR_SUCCESS);
            if (ok) {
                // Clean legacy YLand autostart entry when switching over to Wacove
                RegDeleteValueW(hKey, L"YLand");
            }
        }
    } else {
        const LSTATUS delSt = RegDeleteValueW(hKey, L"Wacove");
        RegDeleteValueW(hKey, L"YLand");
        ok = (delSt == ERROR_SUCCESS || delSt == ERROR_FILE_NOT_FOUND);
    }

    RegCloseKey(hKey);
    return ok;
}

} // namespace yland
