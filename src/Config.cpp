#include "Config.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cwctype>
#include <string>

namespace yland {

namespace {

std::wstring CleanIniToken(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        if (ch == L';' || ch == L'|' || ch == L'\r' || ch == L'\n') {
            continue;
        }
        out.push_back(ch);
    }
    return out;
}

std::vector<BlockedMediaAppEntry> ParseBlockedMediaApps(const std::wstring& raw) {
    std::vector<BlockedMediaAppEntry> list;
    size_t start = 0;
    while (start < raw.size()) {
        size_t semi = raw.find(L';', start);
        if (semi == std::wstring::npos) semi = raw.size();
        const std::wstring item = raw.substr(start, semi - start);
        start = semi + 1;
        if (item.empty()) continue;

        BlockedMediaAppEntry entry{};
        const size_t p1 = item.find(L'|');
        if (p1 == std::wstring::npos) {
            entry.appKey = item;
            entry.displayName = item;
        } else {
            entry.appKey = item.substr(0, p1);
            const size_t p2 = item.find(L'|', p1 + 1);
            if (p2 == std::wstring::npos) {
                entry.displayName = item.substr(p1 + 1);
            } else {
                entry.displayName = item.substr(p1 + 1, p2 - (p1 + 1));
                entry.rawAumid = item.substr(p2 + 1);
            }
        }
        for (auto& ch : entry.appKey) {
            ch = static_cast<wchar_t>(std::towlower(ch));
        }
        if (entry.appKey.empty()) continue;
        if (entry.displayName.empty()) entry.displayName = entry.appKey;

        bool dup = false;
        for (const auto& ex : list) {
            if (ex.appKey == entry.appKey) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            list.push_back(std::move(entry));
        }
    }
    return list;
}

std::wstring SerializeBlockedMediaApps(const std::vector<BlockedMediaAppEntry>& list) {
    std::wstring out;
    for (size_t i = 0; i < list.size(); ++i) {
        const std::wstring k = CleanIniToken(list[i].appKey);
        if (k.empty()) continue;
        if (!out.empty()) out.push_back(L';');
        out += k;
        out.push_back(L'|');
        out += CleanIniToken(list[i].displayName.empty() ? k : list[i].displayName);
        out.push_back(L'|');
        out += CleanIniToken(list[i].rawAumid);
    }
    return out;
}

void MoveFileNoOverwrite(const std::wstring& src, const std::wstring& dst) {
    if (GetFileAttributesW(src.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return;
    }
    if (!MoveFileExW(src.c_str(), dst.c_str(), 0)) {
        if (CopyFileW(src.c_str(), dst.c_str(), TRUE)) {
            DeleteFileW(src.c_str());
        }
    }
}

void MoveDirectoryContentsNoOverwrite(const std::wstring& srcDir, const std::wstring& dstDir) {
    const DWORD srcAttr = GetFileAttributesW(srcDir.c_str());
    if (srcAttr == INVALID_FILE_ATTRIBUTES || (srcAttr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return;
    }
    SHCreateDirectoryExW(nullptr, dstDir.c_str(), nullptr);

    WIN32_FIND_DATAW fd{};
    const std::wstring pattern = srcDir + L"\\*";
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        const std::wstring subSrc = srcDir + L"\\" + fd.cFileName;
        const std::wstring subDst = dstDir + L"\\" + fd.cFileName;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            MoveDirectoryContentsNoOverwrite(subSrc, subDst);
            RemoveDirectoryW(subSrc.c_str());
        } else {
            MoveFileNoOverwrite(subSrc, subDst);
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
    RemoveDirectoryW(srcDir.c_str());
}

void EnsureStorageMigrated(const std::wstring& rootDir) {
    static bool s_migrated = false;
    if (s_migrated) {
        return;
    }
    s_migrated = true;

    const std::wstring cfgDir = rootDir + L"\\config";
    const std::wstring dataDir = rootDir + L"\\data";
    CreateDirectoryW(cfgDir.c_str(), nullptr);
    CreateDirectoryW(dataDir.c_str(), nullptr);

    PWSTR roamingBase = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roamingBase)) && roamingBase) {
        const std::wstring base(roamingBase);
        CoTaskMemFree(roamingBase);

        // Migrate previous Roaming\Wacove layout into unified LocalAppData\Wacove\{config,data}
        const std::wstring oldWacove = base + L"\\Wacove";
        if (GetFileAttributesW(oldWacove.c_str()) != INVALID_FILE_ATTRIBUTES) {
            MoveFileNoOverwrite(oldWacove + L"\\config.ini", cfgDir + L"\\config.ini");
            MoveFileNoOverwrite(oldWacove + L"\\reminders.json", dataDir + L"\\reminders.json");
            MoveDirectoryContentsNoOverwrite(oldWacove + L"\\Drawer", dataDir + L"\\Drawer");
            MoveDirectoryContentsNoOverwrite(oldWacove + L"\\ClipboardPins", dataDir + L"\\ClipboardPins");
            RemoveDirectoryW(oldWacove.c_str());
        }

        // One-time non-destructive migration from legacy Roaming\YLand (never overwrites existing Wacove files)
        const std::wstring legacyYLand = base + L"\\YLand";
        if (GetFileAttributesW(legacyYLand.c_str()) != INVALID_FILE_ATTRIBUTES) {
            CopyFileW((legacyYLand + L"\\config.ini").c_str(), (cfgDir + L"\\config.ini").c_str(), TRUE);
            CopyFileW((legacyYLand + L"\\reminders.json").c_str(), (dataDir + L"\\reminders.json").c_str(), TRUE);
        }
    }
}

} // namespace

std::wstring Config::AppDataRootDirectory() {
    std::wstring root = L".";
    PWSTR localAppData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        root = std::wstring(localAppData) + L"\\Wacove";
        CoTaskMemFree(localAppData);
    }
    CreateDirectoryW(root.c_str(), nullptr);
    EnsureStorageMigrated(root);
    return root;
}

std::wstring Config::DataDirectory() {
    const std::wstring dir = AppDataRootDirectory() + L"\\data";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring Config::ConfigDirectory() {
    const std::wstring dir = AppDataRootDirectory() + L"\\config";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring Config::ConfigFilePath() {
    return ConfigDirectory() + L"\\config.ini";
}

std::wstring Config::DefaultDrawerDirectory() {
    const std::wstring dir = DataDirectory() + L"\\Drawer";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring Config::DefaultClipboardPinDirectory() {
    const std::wstring dir = DataDirectory() + L"\\ClipboardPins";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring Config::EffectiveDrawerDirectory(const AppConfig& cfg) {
    if (!cfg.drawerFolderPath.empty()) {
        SHCreateDirectoryExW(nullptr, cfg.drawerFolderPath.c_str(), nullptr);
        if (GetFileAttributesW(cfg.drawerFolderPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return cfg.drawerFolderPath;
        }
    }
    return DefaultDrawerDirectory();
}

std::wstring Config::EffectiveClipboardPinDirectory(const AppConfig& cfg) {
    if (!cfg.clipboardPinFolderPath.empty()) {
        SHCreateDirectoryExW(nullptr, cfg.clipboardPinFolderPath.c_str(), nullptr);
        if (GetFileAttributesW(cfg.clipboardPinFolderPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return cfg.clipboardPinFolderPath;
        }
    }
    return DefaultClipboardPinDirectory();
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
        "expanded_height=160\r\n"
        "hover_expand=1\r\n"
        "hover_delay_ms=280\r\n"
        "collapse_delay_ms=450\r\n"
        "\r\n"
        "[behavior]\r\n"
        "show_idle_clock=1\r\n"
        "hide_in_fullscreen=1\r\n"
        "enable_notifications=1\r\n"
        "enable_system_hud=1\r\n"
        "show_calendar_schedule=1\r\n"
        "maximized_hide_mode=0\r\n"
        "edge_trigger_sensitivity=1\r\n"
        "\r\n"
        "[appearance]\r\n"
        "settings_theme=0\r\n"
        "use_pingfang=1\r\n"
        "font_weight=3\r\n"
        "font_scale=100\r\n"
        "show_translation=1\r\n"
        "cover_glow=1\r\n"
        "\r\n"
        "[zorder]\r\n"
        "guard=1\r\n"
        "safety_interval_ms=1500\r\n"
        "\r\n"
        "[drawer]\r\n"
        "auto_open_page=1\r\n"
        "clipboard_sync=1\r\n";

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
        static_cast<int>(GetPrivateProfileIntW(L"notch", L"expanded_height", 160, path.c_str())),
        152, 360);
    cfg.hoverExpand = GetPrivateProfileIntW(L"notch", L"hover_expand", 1, path.c_str()) != 0;
    cfg.hoverDelayMs = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"notch", L"hover_delay_ms", 280, path.c_str())),
        50, 2000);
    cfg.collapseDelayMs = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"notch", L"collapse_delay_ms", 450, path.c_str())),
        100, 3000);

    cfg.showIdleClock = GetPrivateProfileIntW(L"behavior", L"show_idle_clock", 1, path.c_str()) != 0;
    cfg.hideInFullscreen = GetPrivateProfileIntW(L"behavior", L"hide_in_fullscreen", 1, path.c_str()) != 0;
    cfg.enableNotifications = GetPrivateProfileIntW(L"behavior", L"enable_notifications", 1, path.c_str()) != 0;
    cfg.enableSystemHud = GetPrivateProfileIntW(L"behavior", L"enable_system_hud", 1, path.c_str()) != 0;
    cfg.showCalendarSchedule = GetPrivateProfileIntW(L"behavior", L"show_calendar_schedule", 1, path.c_str()) != 0;
    cfg.maximizedHideMode = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"behavior", L"maximized_hide_mode", 0, path.c_str())),
        0, 2);
    cfg.edgeTriggerSensitivity = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"behavior", L"edge_trigger_sensitivity", 1, path.c_str())),
        0, 2);

    cfg.settingsTheme = std::clamp(
        static_cast<int>(GetPrivateProfileIntW(L"appearance", L"settings_theme", 0, path.c_str())),
        0, 2);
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

    wchar_t blockedBuf[4096]{};
    const DWORD blockedLen = GetPrivateProfileStringW(
        L"media", L"blocked_apps", L"", blockedBuf, static_cast<DWORD>(std::size(blockedBuf)), path.c_str()
    );
    if (blockedLen > 0) {
        cfg.blockedMediaApps = ParseBlockedMediaApps(std::wstring(blockedBuf, blockedLen));
    }

    cfg.drawerAutoOpenPage = GetPrivateProfileIntW(L"drawer", L"auto_open_page", 1, path.c_str()) != 0;
    cfg.enableClipboardSync = GetPrivateProfileIntW(L"drawer", L"clipboard_sync", 1, path.c_str()) != 0;
    wchar_t drawerDirBuf[MAX_PATH]{};
    const DWORD drawerDirLen = GetPrivateProfileStringW(
        L"drawer", L"drawer_folder", L"", drawerDirBuf, static_cast<DWORD>(std::size(drawerDirBuf)), path.c_str()
    );
    if (drawerDirLen > 0) {
        cfg.drawerFolderPath.assign(drawerDirBuf, drawerDirLen);
    }
    wchar_t pinDirBuf[MAX_PATH]{};
    const DWORD pinDirLen = GetPrivateProfileStringW(
        L"drawer", L"clipboard_pin_folder", L"", pinDirBuf, static_cast<DWORD>(std::size(pinDirBuf)), path.c_str()
    );
    if (pinDirLen > 0) {
        cfg.clipboardPinFolderPath.assign(pinDirBuf, pinDirLen);
    }

    return cfg;
}

void Config::Save(const AppConfig& cfg) {
    EnsureDefaultFileExists();
    const std::wstring path = ConfigFilePath();
    const wchar_t* p = path.c_str();

    WritePrivateProfileStringW(L"notch", L"hover_expand", cfg.hoverExpand ? L"1" : L"0", p);
    const std::wstring hoverDelayStr = std::to_wstring(std::clamp(cfg.hoverDelayMs, 50, 2000));
    WritePrivateProfileStringW(L"notch", L"hover_delay_ms", hoverDelayStr.c_str(), p);
    const std::wstring collapseDelayStr = std::to_wstring(std::clamp(cfg.collapseDelayMs, 100, 3000));
    WritePrivateProfileStringW(L"notch", L"collapse_delay_ms", collapseDelayStr.c_str(), p);

    WritePrivateProfileStringW(L"behavior", L"show_idle_clock", cfg.showIdleClock ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"behavior", L"hide_in_fullscreen", cfg.hideInFullscreen ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"behavior", L"enable_notifications", cfg.enableNotifications ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"behavior", L"enable_system_hud", cfg.enableSystemHud ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"behavior", L"show_calendar_schedule", cfg.showCalendarSchedule ? L"1" : L"0", p);
    const std::wstring maxModeStr = std::to_wstring(std::clamp(cfg.maximizedHideMode, 0, 2));
    WritePrivateProfileStringW(L"behavior", L"maximized_hide_mode", maxModeStr.c_str(), p);
    const std::wstring edgeSensStr = std::to_wstring(std::clamp(cfg.edgeTriggerSensitivity, 0, 2));
    WritePrivateProfileStringW(L"behavior", L"edge_trigger_sensitivity", edgeSensStr.c_str(), p);

    const std::wstring themeStr = std::to_wstring(std::clamp(cfg.settingsTheme, 0, 2));
    WritePrivateProfileStringW(L"appearance", L"settings_theme", themeStr.c_str(), p);
    WritePrivateProfileStringW(L"appearance", L"use_pingfang", cfg.usePingFang ? L"1" : L"0", p);
    const std::wstring weightStr = std::to_wstring(std::clamp(cfg.fontWeightTier, 0, 4));
    WritePrivateProfileStringW(L"appearance", L"font_weight", weightStr.c_str(), p);
    const std::wstring scaleStr = std::to_wstring(std::clamp(cfg.fontScalePercent, 75, 135));
    WritePrivateProfileStringW(L"appearance", L"font_scale", scaleStr.c_str(), p);
    WritePrivateProfileStringW(L"appearance", L"show_translation", cfg.showTranslation ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"appearance", L"cover_glow", cfg.coverGlow ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"weather", L"city", cfg.weatherCity.c_str(), p);
    const std::wstring blockedStr = SerializeBlockedMediaApps(cfg.blockedMediaApps);
    WritePrivateProfileStringW(L"media", L"blocked_apps", blockedStr.c_str(), p);

    WritePrivateProfileStringW(L"drawer", L"auto_open_page", cfg.drawerAutoOpenPage ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"drawer", L"clipboard_sync", cfg.enableClipboardSync ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"drawer", L"drawer_folder", cfg.drawerFolderPath.c_str(), p);
    WritePrivateProfileStringW(L"drawer", L"clipboard_pin_folder", cfg.clipboardPinFolderPath.c_str(), p);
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
