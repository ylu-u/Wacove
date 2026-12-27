#pragma once

#include <string>
#include <vector>

namespace yland {

struct BlockedMediaAppEntry {
    std::wstring appKey;
    std::wstring displayName;
    std::wstring rawAumid;
};

struct AppConfig {
    // [notch]
    int collapsedWidth = 156;
    int collapsedHeight = 0; // 0 = auto detect MyFinderApp height
    int expandedWidth = 480;
    int expandedHeight = 160;
    bool hoverExpand = true;
    int hoverDelayMs = 280;
    int collapseDelayMs = 450;

    // [behavior]
    bool showIdleClock = true;
    bool hideInFullscreen = true;
    bool enableNotifications = true;
    bool enableSystemHud = true;
    bool showCalendarSchedule = true;
    int maximizedHideMode = 0;      // 0=默认(超时收起贴边), 1=保留, 2=隐藏(最大化立即收起贴边)
    int edgeTriggerSensitivity = 1; // 0=灵敏, 1=默认, 2=从容 (默认模式下生效，仅改变触发区域与延时，不改变液滴尺寸)

    // [appearance]
    int settingsTheme = 0;       // 0=Follow System, 1=Light, 2=Dark
    bool usePingFang = true;
    int fontWeightTier = 3;      // 0=Light, 1=Regular, 2=Medium, 3=Semibold, 4=Bold
    int fontScalePercent = 100;  // 75..135 (%)
    bool showTranslation = true;
    bool coverGlow = true;

    // [zorder]
    bool zorderGuard = true;
    int safetyIntervalMs = 1500;

    // [weather]
    std::wstring weatherCity; // empty = automatic IP city detection

    // [media]
    std::vector<BlockedMediaAppEntry> blockedMediaApps; // default empty = allow all media apps

    // [drawer]
    bool drawerAutoOpenPage = true;
    bool enableClipboardSync = true;
    std::wstring drawerFolderPath;       // empty = %LOCALAPPDATA%\Wacove\data\Drawer
    std::wstring clipboardPinFolderPath; // empty = %LOCALAPPDATA%\Wacove\data\ClipboardPins
};

class Config {
public:
    static std::wstring AppDataRootDirectory();
    static std::wstring DataDirectory();
    static std::wstring ConfigDirectory();
    static std::wstring ConfigFilePath();
    static std::wstring DefaultDrawerDirectory();
    static std::wstring DefaultClipboardPinDirectory();
    static std::wstring EffectiveDrawerDirectory(const AppConfig& cfg);
    static std::wstring EffectiveClipboardPinDirectory(const AppConfig& cfg);
    static AppConfig Load();
    static void Save(const AppConfig& cfg);
    static void EnsureDefaultFileExists();

    static bool IsAutoStartEnabled();
    static bool SetAutoStartEnabled(bool enabled);
};

} // namespace yland
