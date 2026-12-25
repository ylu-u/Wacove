#pragma once

#include <windows.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <string>

namespace yland {

class ZOrderGuard {
public:
    ZOrderGuard() = default;
    ~ZOrderGuard();

    ZOrderGuard(const ZOrderGuard&) = delete;
    ZOrderGuard& operator=(const ZOrderGuard&) = delete;

    void Initialize(HWND hwnd, bool enabled, bool hideInFullscreen);
    void Shutdown();

    void SetShapeScreenRect(const RECT& rect) { m_shapeScreenRect = rect; }
    void SetMonitorRect(HMONITOR monitor, const RECT& rect) {
        m_monitor = monitor;
        m_monitorRect = rect;
    }

    void SetEnabled(bool enabled) {
        m_enabled = enabled;
        if (m_enabled) {
            ForceRaise(L"SettingsToggle");
        }
    }

    void SetHideInFullscreen(bool hide) {
        m_hideInFullscreen = hide;
        UpdateFullscreenVisibility();
    }

    void SetFullscreenCallback(std::function<void(bool)> cb) {
        m_onFullscreenChanged = std::move(cb);
    }

    void SetTopOcclusionCallback(std::function<void(bool hasMaximized, bool hasTopOcclusion)> cb) {
        m_onTopOcclusionChanged = std::move(cb);
    }

    void ForceRaise(const wchar_t* reason);
    // Returns true if fullscreen visibility state changed (e.g., exited fullscreen and needs repaint).
    bool CheckAndEnforce();
    bool IsHiddenForFullscreen() const { return m_hiddenForFullscreen; }
    bool HasMaximizedWindow() const { return m_hasMaximizedWindow; }
    bool HasTopOcclusion() const { return m_hasTopOcclusion; }
    bool IsInHigherBand() const { return m_inHigherBand; }

private:
    static void CALLBACK WinEventCallback(
        HWINEVENTHOOK hook,
        DWORD event,
        HWND hwnd,
        LONG idObject,
        LONG idChild,
        DWORD eventThread,
        DWORD eventTime
    );

    void OnWinEvent(DWORD event, HWND hwnd, LONG idObject, LONG idChild);
    bool IsCovered(std::wstring& outCoveringClass) const;
    static bool IsExcludedClass(const std::wstring& cls);
    bool DetectFullscreen(std::wstring* outDiag = nullptr) const;
    void DetectTopWindowStates(bool& outHasMaximized, bool& outHasTopOcclusion) const;
    void UpdateFullscreenVisibility();
    void UpdateTopOcclusionState();
    bool TryConsumeRateToken(uint64_t nowMs);

    HWND m_hwnd = nullptr;
    HMONITOR m_monitor = nullptr;
    RECT m_monitorRect{};
    RECT m_shapeScreenRect{};

    bool m_enabled = true;
    bool m_hideInFullscreen = true;
    bool m_hiddenForFullscreen = false;
    bool m_hasMaximizedWindow = false;
    bool m_hasTopOcclusion = false;
    bool m_inHigherBand = false;
    std::function<void(bool)> m_onFullscreenChanged;
    std::function<void(bool, bool)> m_onTopOcclusionChanged;

    HWINEVENTHOOK m_hookForeground = nullptr;
    HWINEVENTHOOK m_hookShow = nullptr;
    HWINEVENTHOOK m_hookMoveSize = nullptr;
    HWINEVENTHOOK m_hookMinMax = nullptr;
    HWINEVENTHOOK m_hookLocation = nullptr;
    uint64_t m_lastLocCheckMs = 0;
    HWND m_lastLocHwnd = nullptr;
    bool m_lastLocZoomed = false;

    // Rate limiting: 5 raises per 2000ms, exponential backoff 1s..30s
    std::deque<uint64_t> m_raiseTimestamps;
    uint64_t m_backoffUntilMs = 0;
    uint64_t m_backoffDurationMs = 1000;
    uint64_t m_lastBackoffLogMs = 0;
    uint64_t m_lastUncoveredMs = 0;

    static ZOrderGuard* s_instance;
};

} // namespace yland
