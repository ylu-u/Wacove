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

    void ForceRaise(const wchar_t* reason);
    // Returns true if fullscreen visibility state changed (e.g., exited fullscreen and needs repaint).
    bool CheckAndEnforce();
    bool IsHiddenForFullscreen() const { return m_hiddenForFullscreen; }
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

    void OnWinEvent(DWORD event, HWND hwnd, LONG idObject);
    bool IsCovered(std::wstring& outCoveringClass) const;
    static bool IsExcludedClass(const std::wstring& cls);
    bool DetectFullscreen(std::wstring* outDiag = nullptr) const;
    void UpdateFullscreenVisibility();
    bool TryConsumeRateToken(uint64_t nowMs);

    HWND m_hwnd = nullptr;
    HMONITOR m_monitor = nullptr;
    RECT m_monitorRect{};
    RECT m_shapeScreenRect{};

    bool m_enabled = true;
    bool m_hideInFullscreen = true;
    bool m_hiddenForFullscreen = false;
    bool m_inHigherBand = false;
    std::function<void(bool)> m_onFullscreenChanged;

    HWINEVENTHOOK m_hookForeground = nullptr;
    HWINEVENTHOOK m_hookShow = nullptr;

    // Rate limiting: 5 raises per 2000ms, exponential backoff 1s..30s
    std::deque<uint64_t> m_raiseTimestamps;
    uint64_t m_backoffUntilMs = 0;
    uint64_t m_backoffDurationMs = 1000;
    uint64_t m_lastBackoffLogMs = 0;
    uint64_t m_lastUncoveredMs = 0;

    static ZOrderGuard* s_instance;
};

} // namespace yland
