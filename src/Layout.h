#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>

namespace yland {

struct LayoutMetrics {
    static constexpr float kPagePadX = 18.0f;
    static constexpr float kPagePadTop = 28.0f;    // compact top-left 4-icon page switcher row
    static constexpr float kPagePadBottom = 10.0f; // clean bottom breathing room (no bottom dots)

    float collapsedWidth = 156.0f;
    float activityWidth = 210.0f;
    float barHeight = 32.0f;
    float expandedWidth = 480.0f;
    float clockExpandedWidth = 604.0f;
    float remindersExpandedWidth = 498.0f;
    float drawerExpandedWidth = 524.0f;
    float maxDrawerExpandedWidth = 696.0f;
    float expandedHeight = 160.0f;

    float PageContentHeight() const {
        return std::max(100.0f, expandedHeight - kPagePadTop - kPagePadBottom);
    }

    float ExpandedWidthForPage(int page) const {
        if (page == 1) return std::max(expandedWidth, clockExpandedWidth);
        if (page == 2) return std::max(expandedWidth, remindersExpandedWidth);
        if (page == 3) return std::clamp(drawerExpandedWidth, expandedWidth, maxDrawerExpandedWidth);
        return expandedWidth;
    }

    float MaxExpandedWidth() const {
        return std::max({ expandedWidth, clockExpandedWidth, remindersExpandedWidth, maxDrawerExpandedWidth });
    }

    float CanvasDipWidth() const {
        // Extra headroom for expanded spring overshoot + Apple continuous concave ears (1.53x earRadius) + melt flare
        return MaxExpandedWidth() * 1.08f + 2.0f * 30.0f + 16.0f;
    }

    float CanvasDipHeight() const {
        return expandedHeight * 1.08f + 8.0f;
    }
};

inline float DetectTopBarHeightDip(int configCollapsedHeight, const RECT& monitorRect, float scale) {
    if (configCollapsedHeight > 0) {
        return static_cast<float>(configCollapsedHeight);
    }
    HWND finder = FindWindowW(L"MyFinderApp", nullptr);
    if (finder && IsWindowVisible(finder)) {
        RECT rc{};
        if (GetWindowRect(finder, &rc)) {
            if (std::abs(rc.top - monitorRect.top) <= 2 && rc.bottom > rc.top) {
                float dipH = static_cast<float>(rc.bottom - rc.top) / std::max(scale, 0.5f);
                if (dipH >= 20.0f && dipH <= 64.0f) {
                    return dipH;
                }
            }
        }
    }
    return 32.0f;
}

} // namespace yland
