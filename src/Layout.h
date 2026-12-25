#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>

namespace yland {

struct LayoutMetrics {
    float collapsedWidth = 156.0f;
    float activityWidth = 210.0f;
    float barHeight = 32.0f;
    float expandedWidth = 480.0f;
    float clockExpandedWidth = 604.0f;
    float drawerExpandedWidth = 524.0f;
    float maxDrawerExpandedWidth = 696.0f;
    float expandedHeight = 148.0f;

    float ExpandedWidthForPage(int page) const {
        if (page == 1) return std::max(expandedWidth, clockExpandedWidth);
        if (page == 3) return std::clamp(drawerExpandedWidth, expandedWidth, maxDrawerExpandedWidth);
        return expandedWidth;
    }

    float MaxExpandedWidth() const {
        return std::max({ expandedWidth, clockExpandedWidth, maxDrawerExpandedWidth });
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
