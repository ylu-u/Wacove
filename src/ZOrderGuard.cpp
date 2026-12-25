#include "ZOrderGuard.h"
#include "Log.h"

#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>

namespace yland {

namespace {

std::wstring GetProcessBaseNameLower(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) {
        return {};
    }
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) {
        return {};
    }
    wchar_t pathBuf[MAX_PATH * 2]{};
    DWORD len = static_cast<DWORD>(std::size(pathBuf));
    std::wstring res;
    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &len) && len > 0) {
        std::wstring full(pathBuf, len);
        const size_t slash = full.find_last_of(L"\\/");
        res = (slash != std::wstring::npos) ? full.substr(slash + 1) : std::move(full);
        for (wchar_t& ch : res) {
            ch = static_cast<wchar_t>(std::towlower(ch));
        }
    }
    CloseHandle(hProc);
    return res;
}

bool IsExcludedFullscreenClass(const std::wstring& cls) {
    return cls == L"Progman" ||
           cls == L"WorkerW" ||
           cls == L"Shell_TrayWnd" ||
           cls == L"Shell_SecondaryTrayWnd" ||
           cls == L"MyFinderApp" ||
           cls == L"MyDockApp" ||
           cls == L"MultitaskingViewFrame" ||
           cls == L"ForegroundStaging" ||
           cls == L"TaskListThumbnailWnd" ||
           cls == L"XamlExplorerHostIslandWindow" ||
           cls == L"Xaml_WindowedPopupClass" ||
           cls == L"Windows.UI.Core.CoreWindow";
}

bool IsExcludedFullscreenProcess(const std::wstring& exeLower) {
    return exeLower == L"explorer.exe" ||
           exeLower == L"winwidget.exe" ||
           exeLower == L"widgets.exe" ||
           exeLower == L"widgetservice.exe" ||
           exeLower == L"searchhost.exe" ||
           exeLower == L"startmenuexperiencehost.exe" ||
           exeLower == L"shellexperiencehost.exe" ||
           exeLower == L"textinputhost.exe" ||
           exeLower == L"lockapp.exe" ||
           exeLower == L"gamebar.exe" ||
           exeLower == L"gamebarftserver.exe" ||
           exeLower == L"snippingtool.exe" ||
           exeLower == L"screenclippinghost.exe" ||
           exeLower == L"wallpaper32.exe" ||
           exeLower == L"wallpaper64.exe" ||
           exeLower == L"lively.exe" ||
           exeLower == L"rainmeter.exe" ||
           exeLower == L"dock_64.exe" ||
           exeLower == L"dock.exe" ||
           exeLower == L"myfinder.exe";
}

} // namespace

ZOrderGuard* ZOrderGuard::s_instance = nullptr;

ZOrderGuard::~ZOrderGuard() {
    Shutdown();
}

void ZOrderGuard::Initialize(HWND hwnd, bool enabled, bool hideInFullscreen) {
    Shutdown();
    m_hwnd = hwnd;
    m_enabled = enabled;
    m_hideInFullscreen = hideInFullscreen;
    m_hiddenForFullscreen = false;
    m_hasMaximizedWindow = false;
    m_hasTopOcclusion = false;
    m_lastLocCheckMs = 0;
    m_lastLocHwnd = nullptr;
    m_lastLocZoomed = false;
    m_inHigherBand = false;
    m_raiseTimestamps.clear();
    m_backoffUntilMs = 0;
    m_backoffDurationMs = 1000;
    s_instance = this;

    // Detect if Windows Kernel placed our window in Band 2+ (ZBID_UIACCESS),
    // which natively sits above all Band 1 desktop topmost apps (like MyFinderApp).
    using GetWindowBandFn = BOOL(WINAPI*)(HWND, PDWORD);
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    auto fnGetWindowBand = hUser32
        ? reinterpret_cast<GetWindowBandFn>(GetProcAddress(hUser32, "GetWindowBand"))
        : nullptr;
    DWORD band = 0;
    if (fnGetWindowBand && m_hwnd && fnGetWindowBand(m_hwnd, &band)) {
        m_inHigherBand = (band > 1);
        Log::Info(L"ZOrderGuard: window band=%lu (%s)",
            static_cast<unsigned long>(band),
            m_inHigherBand ? L"kernel band protection active, active re-raise bypassed" : L"desktop band, guard active");
    }

    ForceRaise(L"startup");

    // Foreground hook always needed for fullscreen game/video auto-hide
    m_hookForeground = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND,
        EVENT_SYSTEM_FOREGROUND,
        nullptr,
        WinEventCallback,
        0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );

    // Object-show hook only needed in Band 1 where desktop topmost windows compete
    if (m_enabled && !m_inHigherBand) {
        m_hookShow = SetWinEventHook(
            EVENT_OBJECT_SHOW,
            EVENT_OBJECT_SHOW,
            nullptr,
            WinEventCallback,
            0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
        );
    }

    // Event-driven maximize / restore / snap / minimize / Win+D detection (zero idle polling)
    m_hookMoveSize = SetWinEventHook(
        EVENT_SYSTEM_MOVESIZEEND,
        EVENT_SYSTEM_MOVESIZEEND,
        nullptr,
        WinEventCallback,
        0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );
    m_hookMinMax = SetWinEventHook(
        EVENT_SYSTEM_MINIMIZESTART,
        EVENT_SYSTEM_MINIMIZEEND,
        nullptr,
        WinEventCallback,
        0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );
    m_hookLocation = SetWinEventHook(
        EVENT_OBJECT_LOCATIONCHANGE,
        EVENT_OBJECT_LOCATIONCHANGE,
        nullptr,
        WinEventCallback,
        0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );

    UpdateTopOcclusionState();
}

void ZOrderGuard::Shutdown() {
    if (m_hookForeground) {
        UnhookWinEvent(m_hookForeground);
        m_hookForeground = nullptr;
    }
    if (m_hookShow) {
        UnhookWinEvent(m_hookShow);
        m_hookShow = nullptr;
    }
    if (m_hookMoveSize) {
        UnhookWinEvent(m_hookMoveSize);
        m_hookMoveSize = nullptr;
    }
    if (m_hookMinMax) {
        UnhookWinEvent(m_hookMinMax);
        m_hookMinMax = nullptr;
    }
    if (m_hookLocation) {
        UnhookWinEvent(m_hookLocation);
        m_hookLocation = nullptr;
    }
    if (s_instance == this) {
        s_instance = nullptr;
    }
    m_hwnd = nullptr;
}

void CALLBACK ZOrderGuard::WinEventCallback(
    HWINEVENTHOOK,
    DWORD event,
    HWND hwnd,
    LONG idObject,
    LONG idChild,
    DWORD,
    DWORD
) {
    if (s_instance) {
        s_instance->OnWinEvent(event, hwnd, idObject, idChild);
    }
}

void ZOrderGuard::OnWinEvent(DWORD event, HWND hwnd, LONG idObject, LONG idChild) {
    if (!m_hwnd) {
        return;
    }
    if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        if (idObject != OBJID_WINDOW || idChild != 0 || !hwnd || hwnd == m_hwnd) {
            return;
        }
        const LONG_PTR st = GetWindowLongPtrW(hwnd, GWL_STYLE);
        if ((st & WS_CHILD) != 0) {
            return;
        }
        const bool zoomed = (IsZoomed(hwnd) != FALSE);
        const uint64_t nowMs = GetTickCount64();
        // Throttle continuous window drags while firing maximize/restore edges with 0ms latency
        if (hwnd == m_lastLocHwnd && zoomed == m_lastLocZoomed && (nowMs - m_lastLocCheckMs) < 120) {
            return;
        }
        m_lastLocHwnd = hwnd;
        m_lastLocZoomed = zoomed;
        m_lastLocCheckMs = nowMs;
        UpdateFullscreenVisibility();
        UpdateTopOcclusionState();
        return;
    }
    if (event == EVENT_OBJECT_SHOW) {
        if (idObject != OBJID_WINDOW || !hwnd) {
            return;
        }
        if (GetAncestor(hwnd, GA_ROOT) != hwnd) {
            return;
        }
    }
    CheckAndEnforce();
}

void ZOrderGuard::ForceRaise(const wchar_t* reason) {
    if (!m_hwnd || m_hiddenForFullscreen) {
        return;
    }
    SetWindowPos(
        m_hwnd,
        HWND_TOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER
    );
    Log::Info(L"ZOrder raise (%s)", reason ? reason : L"force");
}

bool ZOrderGuard::IsExcludedClass(const std::wstring& cls) {
    if (cls == L"#32768" ||
        cls == L"tooltips_class32" ||
        cls == L"Windows.UI.Core.CoreWindow" ||
        cls == L"Shell_TrayWnd" ||
        cls == L"IME" ||
        cls == L"MSCTFIME UI") {
        return true;
    }
    if (cls.rfind(L"Xaml", 0) == 0) {
        return true;
    }
    return false;
}

bool ZOrderGuard::IsCovered(std::wstring& outCoveringClass) const {
    if (!m_hwnd || !IsWindowVisible(m_hwnd)) {
        return false;
    }

    RECT selfRect = m_shapeScreenRect;
    if (IsRectEmpty(&selfRect)) {
        GetWindowRect(m_hwnd, &selfRect);
    }

    HWND cur = GetWindow(m_hwnd, GW_HWNDPREV);
    int steps = 0;
    while (cur && steps < 512) {
        ++steps;
        if (IsWindowVisible(cur)) {
            LONG_PTR ex = GetWindowLongPtrW(cur, GWL_EXSTYLE);
            if ((ex & WS_EX_TOPMOST) != 0) {
                DWORD cloaked = 0;
                HRESULT hr = DwmGetWindowAttribute(cur, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
                if (FAILED(hr) || cloaked == 0) {
                    RECT rc{};
                    RECT inter{};
                    if (GetWindowRect(cur, &rc) && IntersectRect(&inter, &selfRect, &rc)) {
                        wchar_t clsBuf[128]{};
                        GetClassNameW(cur, clsBuf, static_cast<int>(std::size(clsBuf)));
                        std::wstring cls(clsBuf);
                        if (!IsExcludedClass(cls)) {
                            outCoveringClass = std::move(cls);
                            return true;
                        }
                    }
                }
            }
        }
        cur = GetWindow(cur, GW_HWNDPREV);
    }
    return false;
}

bool ZOrderGuard::DetectFullscreen(std::wstring* outDiag) const {
    if (!m_hideInFullscreen) {
        return false;
    }

    HWND fg = GetForegroundWindow();
    if (!fg || fg == m_hwnd) {
        return false;
    }
    HWND root = GetAncestor(fg, GA_ROOT);
    if (root) {
        fg = root;
    }
    if (!fg || fg == m_hwnd || !IsWindowVisible(fg) || IsIconic(fg)) {
        return false;
    }

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(fg, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    const LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(fg, GWL_EXSTYLE);
    if ((style & WS_CHILD) != 0) {
        return false;
    }
    // Reject desktop widgets, tool windows, non-activating overlays, and click-through overlays (e.g., WinWidget)
    if ((exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)) != 0) {
        return false;
    }
    if ((exStyle & WS_EX_LAYERED) != 0) {
        COLORREF cr = 0;
        BYTE alpha = 255;
        DWORD flags = 0;
        if (!GetLayeredWindowAttributes(fg, &cr, &alpha, &flags)) {
            // UpdateLayeredWindow per-pixel alpha canvas (desktop widgets/HUDs)
            return false;
        }
        if ((flags & LWA_COLORKEY) != 0 || ((flags & LWA_ALPHA) != 0 && alpha < 245)) {
            return false;
        }
    }

    wchar_t clsBuf[128]{};
    GetClassNameW(fg, clsBuf, static_cast<int>(std::size(clsBuf)));
    const std::wstring cls(clsBuf);
    if (IsExcludedFullscreenClass(cls)) {
        return false;
    }

    const std::wstring exeLower = GetProcessBaseNameLower(fg);
    if (IsExcludedFullscreenProcess(exeLower)) {
        return false;
    }

    HMONITOR fgMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONULL);
    if (m_monitor && fgMon != m_monitor) {
        return false;
    }

    // Exclusive Direct3D fullscreen game on this monitor (never use QUNS_BUSY, which fires on widgets/shell)
    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns)) && quns == QUNS_RUNNING_D3D_FULL_SCREEN) {
        if (outDiag) {
            *outDiag = L"d3d-exclusive exe='" + exeLower + L"' cls='" + cls + L"'";
        }
        return true;
    }

    RECT visRect{};
    if (FAILED(DwmGetWindowAttribute(fg, DWMWA_EXTENDED_FRAME_BOUNDS, &visRect, sizeof(visRect)))) {
        if (!GetWindowRect(fg, &visRect)) {
            return false;
        }
    }

    if (visRect.left <= m_monitorRect.left + 1 &&
        visRect.top <= m_monitorRect.top + 1 &&
        visRect.right >= m_monitorRect.right - 1 &&
        visRect.bottom >= m_monitorRect.bottom - 1) {
        const bool hasCaption = ((style & WS_CAPTION) == WS_CAPTION);
        const bool hasThickFrame = ((style & WS_THICKFRAME) != 0);
        // Any maximized window retaining caption or thick sizing frame (including WM_NCCALCSIZE
        // custom-titlebar apps like Edge, Chrome, Electron, VS Code, WeChat) is a maximized desktop
        // window (handled by Liquid Droplet mode), never true fullscreen. True F11 / HTML5 video
        // fullscreen strips both WS_CAPTION and WS_THICKFRAME.
        if ((IsZoomed(fg) != FALSE) && (hasCaption || hasThickFrame)) {
            return false;
        }
        // A non-maximized window that still has both WS_CAPTION and WS_THICKFRAME and whose outer
        // frame top was not shifted off-screen above the monitor is just a large desktop window.
        if (hasCaption && hasThickFrame) {
            RECT rawWinRc{};
            if (GetWindowRect(fg, &rawWinRc) && rawWinRc.top >= m_monitorRect.top - 10) {
                return false;
            }
        }
        if (outDiag) {
            wchar_t diagBuf[256]{};
            _snwprintf_s(
                diagBuf, _TRUNCATE,
                L"exe='%s' cls='%s' rect=[%ld,%ld,%ld,%ld]",
                exeLower.c_str(), cls.c_str(),
                visRect.left, visRect.top, visRect.right, visRect.bottom
            );
            *outDiag = diagBuf;
        }
        return true;
    }
    return false;
}

void ZOrderGuard::DetectTopWindowStates(bool& outHasMaximized, bool& outHasTopOcclusion) const {
    outHasMaximized = false;
    outHasTopOcclusion = false;
    if (!m_hwnd) {
        return;
    }

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!m_monitor || !GetMonitorInfoW(m_monitor, &mi)) {
        mi.rcMonitor = m_monitorRect;
        mi.rcWork = m_monitorRect;
    }

    const LONG monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const LONG monCx = (mi.rcMonitor.left + mi.rcMonitor.right) / 2;
    const LONG workTop = std::max(mi.rcMonitor.top, mi.rcWork.top);
    const LONG workH = std::max<LONG>(100, mi.rcWork.bottom - workTop);
    const LONG zoneHalfW = 140;
    const LONG zoneBottom = workTop + 14;
    const DWORD selfPid = GetCurrentProcessId();

    HWND cur = GetTopWindow(nullptr);
    int steps = 0;
    while (cur && steps < 160) {
        ++steps;
        HWND next = GetWindow(cur, GW_HWNDNEXT);
        if (cur == m_hwnd || !IsWindowVisible(cur) || IsIconic(cur)) {
            cur = next;
            continue;
        }

        DWORD pid = 0;
        GetWindowThreadProcessId(cur, &pid);
        if (pid == selfPid) {
            cur = next;
            continue;
        }

        wchar_t clsBuf[128]{};
        GetClassNameW(cur, clsBuf, static_cast<int>(std::size(clsBuf)));
        const std::wstring cls(clsBuf);

        // Show Desktop (Win+D) barrier: desktop surface sits ahead of any windows behind it
        if ((cls == L"Progman" || cls == L"WorkerW") &&
            FindWindowExW(cur, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr) {
            break;
        }
        if (IsExcludedFullscreenClass(cls) || IsExcludedClass(cls) ||
            cls == L"NotifyIconOverflowWindow" ||
            cls == L"TopLevelWindowForOverflowXamlIsland") {
            cur = next;
            continue;
        }

        const LONG_PTR style = GetWindowLongPtrW(cur, GWL_STYLE);
        const LONG_PTR exStyle = GetWindowLongPtrW(cur, GWL_EXSTYLE);
        if ((style & WS_CHILD) != 0 ||
            (exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)) != 0) {
            cur = next;
            continue;
        }
        if ((exStyle & WS_EX_LAYERED) != 0) {
            COLORREF cr = 0;
            BYTE alpha = 255;
            DWORD flags = 0;
            if (!GetLayeredWindowAttributes(cur, &cr, &alpha, &flags) ||
                (flags & LWA_COLORKEY) != 0 ||
                ((flags & LWA_ALPHA) != 0 && alpha < 220)) {
                cur = next;
                continue;
            }
        }

        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(cur, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
            cur = next;
            continue;
        }

        HMONITOR curMon = MonitorFromWindow(cur, MONITOR_DEFAULTTONULL);
        if (m_monitor && curMon != m_monitor) {
            cur = next;
            continue;
        }

        if (IsZoomed(cur) != FALSE) {
            if (!IsExcludedFullscreenProcess(GetProcessBaseNameLower(cur))) {
                outHasMaximized = true;
                outHasTopOcclusion = true;
                break;
            }
            cur = next;
            continue;
        }

        RECT visRect{};
        if (FAILED(DwmGetWindowAttribute(cur, DWMWA_EXTENDED_FRAME_BOUNDS, &visRect, sizeof(visRect)))) {
            if (!GetWindowRect(cur, &visRect)) {
                cur = next;
                continue;
            }
        }

        if ((visRect.right - visRect.left) >= (monW - 4) &&
            visRect.top <= (workTop + 4) &&
            (visRect.bottom - visRect.top) >= (workH - 4)) {
            if (!IsExcludedFullscreenProcess(GetProcessBaseNameLower(cur))) {
                outHasMaximized = true;
                outHasTopOcclusion = true;
                break;
            }
            cur = next;
            continue;
        }

        if (!outHasTopOcclusion &&
            visRect.top <= zoneBottom &&
            visRect.bottom > (mi.rcMonitor.top + 8) &&
            visRect.left < (monCx + zoneHalfW) &&
            visRect.right > (monCx - zoneHalfW)) {
            if (!IsExcludedFullscreenProcess(GetProcessBaseNameLower(cur))) {
                outHasTopOcclusion = true;
            }
        }

        cur = next;
    }
}

void ZOrderGuard::UpdateTopOcclusionState() {
    if (!m_hwnd) {
        return;
    }
    bool hasMax = false;
    bool hasTop = false;
    DetectTopWindowStates(hasMax, hasTop);
    if (hasMax != m_hasMaximizedWindow || hasTop != m_hasTopOcclusion) {
        m_hasMaximizedWindow = hasMax;
        m_hasTopOcclusion = hasTop;
        if (m_onTopOcclusionChanged) {
            m_onTopOcclusionChanged(m_hasMaximizedWindow, m_hasTopOcclusion);
        }
    }
}

void ZOrderGuard::UpdateFullscreenVisibility() {
    if (!m_hwnd) {
        return;
    }
    std::wstring diag;
    const bool shouldHide = DetectFullscreen(&diag);
    if (shouldHide != m_hiddenForFullscreen) {
        m_hiddenForFullscreen = shouldHide;
        if (m_hiddenForFullscreen) {
            Log::Info(L"Fullscreen detected (%s); retracting notch", diag.c_str());
        } else {
            Log::Info(L"Exited fullscreen; restoring notch");
        }
        if (m_onFullscreenChanged) {
            m_onFullscreenChanged(m_hiddenForFullscreen);
        }
    }
}

bool ZOrderGuard::TryConsumeRateToken(uint64_t nowMs) {
    if (nowMs < m_backoffUntilMs) {
        return false;
    }

    while (!m_raiseTimestamps.empty() && nowMs - m_raiseTimestamps.front() > 2000) {
        m_raiseTimestamps.pop_front();
    }

    if (m_raiseTimestamps.size() >= 5) {
        m_backoffUntilMs = nowMs + m_backoffDurationMs;
        if (nowMs - m_lastBackoffLogMs > 500) {
            Log::Warn(L"ZOrder rate limit hit; backing off for %llu ms", m_backoffDurationMs);
            m_lastBackoffLogMs = nowMs;
        }
        m_backoffDurationMs = std::min<uint64_t>(m_backoffDurationMs * 2, 30000);
        return false;
    }

    m_raiseTimestamps.push_back(nowMs);
    return true;
}

bool ZOrderGuard::CheckAndEnforce() {
    if (!m_hwnd) {
        return false;
    }

    const bool wasHidden = m_hiddenForFullscreen;
    UpdateFullscreenVisibility();
    UpdateTopOcclusionState();
    const bool visibilityChanged = (wasHidden != m_hiddenForFullscreen);
    if (m_hiddenForFullscreen || !m_enabled || m_inHigherBand) {
        return visibilityChanged;
    }

    const uint64_t nowMs = GetTickCount64();
    std::wstring coveringClass;
    if (!IsCovered(coveringClass)) {
        if (m_lastUncoveredMs == 0) {
            m_lastUncoveredMs = nowMs;
        } else if (nowMs - m_lastUncoveredMs > 5000) {
            m_backoffDurationMs = 1000;
        }
        return visibilityChanged;
    }

    m_lastUncoveredMs = 0;
    if (!TryConsumeRateToken(nowMs)) {
        return visibilityChanged;
    }

    SetWindowPos(
        m_hwnd,
        HWND_TOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER
    );
    Log::Info(L"raise over %s", coveringClass.c_str());
    return visibilityChanged;
}

} // namespace yland
