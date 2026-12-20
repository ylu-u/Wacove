#pragma once

#include <string>

namespace yland {

struct AppConfig {
    // [notch]
    int collapsedWidth = 156;
    int collapsedHeight = 0; // 0 = auto detect MyFinderApp height
    int expandedWidth = 480;
    int expandedHeight = 148;
    bool hoverExpand = true;
    int hoverDelayMs = 280;
    int collapseDelayMs = 450;

    // [behavior]
    bool hideInFullscreen = true;

    // [appearance]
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
};

class Config {
public:
    static std::wstring ConfigDirectory();
    static std::wstring ConfigFilePath();
    static AppConfig Load();
    static void Save(const AppConfig& cfg);
    static void EnsureDefaultFileExists();

    static bool IsAutoStartEnabled();
    static bool SetAutoStartEnabled(bool enabled);
};

} // namespace yland
