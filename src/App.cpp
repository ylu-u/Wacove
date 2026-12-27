#include "App.h"
#include "DropBridgeProtocol.h"
#include "Log.h"
#include "NotchShape.h"

#include <exdisp.h>
#include <ole2.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>

namespace yland {

namespace {
constexpr UINT_PTR kTimerHoverDwell = 1;
constexpr UINT_PTR kTimerCollapseDelay = 2;
constexpr UINT_PTR kTimerZOrderSafety = 3;
constexpr UINT_PTR kTimerClockMinute = 4;
constexpr UINT_PTR kTimerProgress = 5;
constexpr UINT_PTR kTimerActivityBar = 6;
constexpr UINT_PTR kTimerTrimMemory = 7;
constexpr UINT_PTR kTimerStress = 8;
constexpr UINT_PTR kTimerPlayReconcile = 9;
constexpr UINT_PTR kTimerCaretBlink = 11;
constexpr UINT_PTR kTimerHudDismiss = 12;
constexpr UINT_PTR kTimerNotifDismiss = 13;
constexpr UINT_PTR kTimerNotifMarquee = 14;
constexpr UINT_PTR kTimerMediaAutoCollapse = 15;
constexpr UINT_PTR kTimerMediaMorphLead = 16;
constexpr UINT_PTR kTimerReminderCommit = 17;
constexpr UINT_PTR kTimerMaxAutoDock = 18;
constexpr UINT_PTR kTimerEdgeWakeDwell = 19;
constexpr UINT_PTR kTimerClipboardRetry = 20;
constexpr UINT_PTR kTimerDrawerClearConfirm = 21;
constexpr UINT_PTR kTimerClipCopiedClear = 22;
constexpr UINT_PTR kTimerDropBridgeRetry = 23;
constexpr UINT_PTR kTimerExternalDragSafety = 24;
constexpr UINT_PTR kTimerClipClearConfirm = 25;
constexpr UINT_PTR kTimerCountdown = 26;

int ButtonScaleIndex(HitId id) {
    switch (id) {
    case HitId::MediaPrev: return 0;
    case HitId::MediaPlayPause: return 1;
    case HitId::MediaNext: return 2;
    default: return -1;
    }
}

std::wstring TrimStr(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) {
        --end;
    }
    return s.substr(start, end - start);
}

std::wstring MakeTrackKey(const std::wstring& title, const std::wstring& artist) {
    return TrimStr(title) + L"\n" + TrimStr(artist);
}
} // namespace

App::~App() {
    Shutdown();
}

bool App::Initialize(HINSTANCE hInst, const LaunchOptions& opts) {
    m_hInst = hInst;
    m_opts = opts;
    m_config = Config::Load();

    LARGE_INTEGER freq{}, now{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    m_qpcFreq = freq.QuadPart > 0 ? freq.QuadPart : 1;
    m_lastFrameQpc = now.QuadPart;
    m_bootTickMs = GetTickCount64();

    m_metrics.collapsedWidth = static_cast<float>(m_config.collapsedWidth);
    m_metrics.expandedWidth = static_cast<float>(m_config.expandedWidth);
    m_metrics.clockExpandedWidth = std::max(604.0f, m_metrics.expandedWidth + 124.0f);
    m_metrics.expandedHeight = std::max(160.0f, static_cast<float>(m_config.expandedHeight));
    m_baseActivityWidth = std::max(216.0f, m_metrics.collapsedWidth + 62.0f);
    m_maxActivityWidth = std::max(m_baseActivityWidth, std::min(344.0f, m_metrics.expandedWidth - 96.0f));
    m_metrics.activityWidth = m_baseActivityWidth;

    WindowCallbacks cbs{};
    cbs.onMouseMove = [this](float x, float y) { OnMouseMove(x, y); };
    cbs.onMouseLeave = [this]() { OnMouseLeave(); };
    cbs.onLButtonDown = [this](float x, float y) { OnLButtonDown(x, y); };
    cbs.onLButtonUp = [this](float x, float y) { OnLButtonUp(x, y); };
    cbs.onCancelMode = [this]() { OnCancelMode(); };
    cbs.onRButtonUp = [this](POINT pt) { OnRButtonUp(pt); };
    cbs.onMouseWheel = [this](int delta, bool isH, float x, float y) { OnMouseWheel(delta, isH, x, y); };
    cbs.onChar = [this](wchar_t ch) { OnChar(ch); };
    cbs.onKeyDown = [this](UINT vk) { OnKeyDown(vk); };
    cbs.onImeComposition = [this](const std::wstring& comp) { OnImeComposition(comp); };
    cbs.onPasteText = [this](const std::wstring& text) { OnPasteText(text); };
    cbs.onOutsideClick = [this]() { OnOutsideClick(); };
    cbs.onTimer = [this](UINT_PTR id) { OnTimer(id); };
    cbs.onMediaUpdate = [this]() { RefreshMediaState(); };
    cbs.onLyricsUpdate = [this]() { RefreshLyricsState(); };
    cbs.onWeatherUpdate = [this]() { RefreshWeatherState(); };
    cbs.onHudUpdate = [this]() { RefreshHudState(); };
    cbs.onNotificationUpdate = [this]() { RefreshNotificationState(); };
    cbs.onAudioDevicesUpdate = [this]() { RefreshAudioDevices(); };
    cbs.onBatteryUpdate = [this]() { RefreshBatteryDevices(); };
    cbs.onClipboardUpdate = [this]() { OnClipboardUpdate(); };
    cbs.onDrawerDirChanged = [this]() {
        m_drawerService.RefreshDirectories();
        RefreshDrawerState();
    };
    cbs.onDropFiles = [this](HDROP hDrop) {
        const int added = m_drawerService.IngestHDrop(hDrop);
        if (added > 0) {
            RefreshDrawerState();
            m_animator.TriggerDrawerDropPulse();
            if (m_edgeDocked) SetEdgeDocked(false, false);
            m_activePage = 3;
            m_animator.SetPage(3, m_metrics);
            if (!m_opts.forcedState.has_value() && m_state != NotchState::Expanded) {
                m_oleDragActive = true;
                TransitionTo(NotchState::Expanded);
                m_oleDragActive = false;
            }
            m_dirty = true;
        }
    };
    cbs.onDropBridgeMessage = [this](WPARAM wp, LPARAM lp) {
        OnDropBridgeMessage(wp, lp);
    };
    cbs.onPowerOrDeviceChange = [this]() { m_hudService.RefreshBatteryDevices(); };
    cbs.onShellFlash = [this](HWND hwnd) { m_notifService.OnShellFlash(hwnd); };
    cbs.onDisplayChanged = [this](uint32_t w, uint32_t h, float dpi, HMONITOR mon, const RECT& r) {
        OnDisplayChanged(w, h, dpi, mon, r);
    };
    cbs.onTaskbarCreated = [this]() { OnTaskbarCreated(); };

    if (!m_window.Create(hInst, m_metrics.CanvasDipWidth(), m_metrics.CanvasDipHeight(), std::move(cbs))) {
        return false;
    }

    m_metrics.barHeight = DetectTopBarHeightDip(
        m_config.collapsedHeight, m_window.MonitorRect(), m_window.Scale()
    );
    Log::Info(L"Detected top bar height: %.1f DIP (scale=%.2f)", m_metrics.barHeight, m_window.Scale());

    if (!m_renderer.Initialize(m_window.Hwnd(), m_window.PixelWidth(), m_window.PixelHeight(), m_window.Dpi())) {
        Log::Error(L"Renderer::Initialize failed");
        return false;
    }
    m_renderer.SetTypography(m_config.usePingFang, m_config.fontWeightTier, m_config.fontScalePercent);
    m_autoStart = Config::IsAutoStartEnabled();

    m_activePage = std::clamp(m_opts.initialPage, 0, 3);
    m_state = m_opts.forcedState.value_or(NotchState::Collapsed);

    m_lyricsService.Start(m_window.Hwnd(), m_opts.mockMedia);
    m_mediaService.SetBlockedApps(m_config.blockedMediaApps);
    m_mediaService.Start(m_window.Hwnd(), m_opts.mockMedia, m_opts.mockMono);
    if (m_opts.mockMedia && !m_config.blockedMediaApps.empty()) {
        m_mediaService.SetBlockedApps(m_config.blockedMediaApps);
    }
    m_weatherService.Start(m_window.Hwnd(), m_config.weatherCity, m_opts.mockMedia);
    m_hudService.Start(m_window.Hwnd(), m_opts.mockMedia);
    m_audioDevices = m_hudService.GetAudioOutputs();
    m_batteryDevices = m_hudService.GetBatteryDevices();
    m_notifService.Start(m_window.Hwnd(), m_opts.mockMedia);
    m_reminderService.Load();
    SyncRemindersCache();

    m_useDropBridge = ProcessNeedsMediumIlDropBridge();
    m_wmDropBridge = RegisterWindowMessageW(kDropBridgeMsgName);

    DrawerDropCallbacks dropCbs{};
    dropCbs.onDragEnter = [this]() {
        HandleInboundDragEnter();
    };
    dropCbs.onDragOver = [this](POINT) {
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerCollapseDelay);
        }
    };
    dropCbs.onDragLeave = [this]() {
        m_oleDragActive = false;
        m_animator.SetDropHighlight(false, false);
        m_dirty = true;
        if (!m_isMouseInside && !m_opts.forcedState.has_value() &&
            m_state == NotchState::Expanded && !m_editingReminder && m_window.Hwnd()) {
            SetTimer(m_window.Hwnd(), kTimerCollapseDelay, static_cast<UINT>(m_config.collapseDelayMs), nullptr);
        }
    };
    dropCbs.onDropCompleted = [this](int addedCount) {
        m_oleDragActive = false;
        m_animator.SetDropHighlight(false, false);
        if (addedCount > 0) {
            RefreshDrawerState();
            m_animator.TriggerDrawerDropPulse();
        }
        m_dirty = true;
    };
    m_drawerService.Start(
        m_window.Hwnd(),
        Config::EffectiveDrawerDirectory(m_config),
        Config::EffectiveClipboardPinDirectory(m_config),
        m_config.enableClipboardSync,
        std::move(dropCbs),
        !m_useDropBridge
    );
    m_drawer = m_drawerService.GetSnapshot();
    SyncDrawerLayoutWidth();
    if (m_opts.mockMedia) {
        m_media = m_mediaService.GetSnapshot();
        m_weather = m_weatherService.GetSnapshot();
        m_initialMediaSynced = true;
        RequestLyricsIfNeeded();
    }

    m_animator.Init(m_metrics, m_state, HasCollapsedActivity(), m_activePage, m_config.showIdleClock);
    m_animator.InitPlayState(m_media.isPlaying);
    m_animator.SetMediaLayoutMorph(m_media.hasSession ? 1.0f : 0.0f, true);
    SyncAmbientGlow();
    UpdateLyricsTimeline(0.0f, true, true);
    m_animator.SnapAll();

    TrayIcon::Callbacks trayCbs{};
    trayCbs.isExpanded = [this]() { return m_state == NotchState::Expanded; };
    trayCbs.onToggleExpand = [this]() {
        if (m_state == NotchState::Expanded) {
            TransitionTo(NotchState::Collapsed);
        } else {
            TransitionTo(NotchState::Expanded);
        }
    };
    trayCbs.onOpenSettings = [this]() {
        OpenSettingsWindow();
    };
    trayCbs.onAutoStartChanged = [this](bool enabled) {
        m_autoStart = enabled;
        m_settingsWindow.NotifyDynamicDataChanged(
            m_zorder.IsInHigherBand(),
            m_activeReminderCount,
            m_activeScheduledCount,
            m_completedHistoryCount
        );
        m_dirty = true;
    };
    trayCbs.onRestart = [this]() {
        m_restartRequested = true;
        if (m_window.Hwnd()) {
            DestroyWindow(m_window.Hwnd());
        }
    };
    trayCbs.onExit = [this]() {
        if (m_window.Hwnd()) {
            DestroyWindow(m_window.Hwnd());
        }
    };
    m_tray.Initialize(hInst, std::move(trayCbs));

    ShowWindow(m_window.Hwnd(), SW_SHOWNOACTIVATE);

    m_zorder.SetMonitorRect(m_window.Monitor(), m_window.MonitorRect());
    m_zorder.SetFullscreenCallback([this](bool fs) { ApplyFullscreenState(fs); });
    m_zorder.SetTopOcclusionCallback([this](bool, bool) { EvaluateMaximizedDockState(true); });
    m_zorder.Initialize(m_window.Hwnd(), m_config.zorderGuard, m_config.hideInFullscreen);
    EvaluateMaximizedDockState(true);

    if (m_config.zorderGuard) {
        const UINT safetyMs = static_cast<UINT>(
            m_zorder.IsInHigherBand() ? std::min(m_config.safetyIntervalMs, 750) : m_config.safetyIntervalMs
        );
        SetTimer(m_window.Hwnd(), kTimerZOrderSafety, safetyMs, nullptr);
    }
    ScheduleMinuteClockTimer();

    if (m_opts.stressSeconds > 0) {
        m_stressEndTickMs = GetTickCount64() + static_cast<uint64_t>(m_opts.stressSeconds) * 1000ull;
        SetTimer(m_window.Hwnd(), kTimerStress, 700, nullptr);
        Log::Info(L"Stress mode enabled for %d seconds", m_opts.stressSeconds);
    }

    UpdateGuardRect();
    UpdateDynamicTimers();

    if (m_useDropBridge) {
        m_dropBridgeLaunchRetries = 0;
        LaunchDropHelperViaDesktopShell();
        if (m_window.Hwnd()) {
            SetTimer(m_window.Hwnd(), kTimerDropBridgeRetry, 2000, nullptr);
        }
    }

    if (m_state == NotchState::Collapsed && m_window.Hwnd()) {
        SetTimer(m_window.Hwnd(), kTimerTrimMemory, 30000, nullptr);
        m_trimTimerActive = true;
    }

    m_dirty = true;

    // Present initial frame immediately so window appears without waiting
    Frame();
    return true;
}

void App::Shutdown() {
    m_settingsWindow.Close();
    EndReminderEdit(false);
    if (m_hudDragging) {
        m_hudDragging = false;
        ReleaseCapture();
    }
    if (m_dropHelperHwnd && IsWindow(m_dropHelperHwnd) && m_wmDropBridge != 0) {
        PostMessageW(m_dropHelperHwnd, m_wmDropBridge, kBridgeShutdown, 0);
        m_dropHelperHwnd = nullptr;
    }
    m_notifService.Stop();
    m_drawerService.Stop();
    m_hudService.Stop();
    m_weatherService.Stop();
    m_lyricsService.Stop();
    m_mediaService.Stop();
    m_lyricsRenderer.ClearCache();
    m_zorder.Shutdown();
    m_tray.Shutdown();
    m_drawerBitmaps.clear();
    m_drawerCardAnims.clear();
    m_clipCardAnims.clear();
    m_notifIconBitmap.Reset();
    m_coverBitmap.Reset();
    m_renderer.Shutdown();
    m_window.Destroy();
}

bool App::HasCollapsedActivity() const {
    return m_media.hasSession || !m_drawer.files.empty();
}

int App::DefaultExpandPage() const {
    return (m_config.drawerAutoOpenPage && !m_drawer.files.empty()) ? 3 : 0;
}

bool App::NeedsFrame() const {
    if (m_settingsWindow.NeedsFrame()) {
        return true;
    }
    if (m_windowHiddenForFullscreen) {
        return false;
    }
    const bool settledDocked = (m_edgeDocked && m_animator.DockedMix() >= 0.995f && !m_animator.IsAnimating());
    return m_dirty || m_animator.IsAnimating() || m_drawerHoverAnimating ||
           (!m_zorder.IsHiddenForFullscreen() && !settledDocked && m_lyricsRenderer.HasActiveFocusTransition());
}

void App::TransitionTo(NotchState nextState) {
    if (m_state == nextState) {
        return;
    }
    const NotchState prevState = m_state;
    m_state = nextState;
    if (m_state == NotchState::Expanded && m_edgeDocked) {
        SetEdgeDocked(false, false);
    }
    if (m_state == NotchState::Expanded && prevState != NotchState::Expanded) {
        // Auto-open File Drawer (Page 3) when staged files exist (unless timer orb, media showcase, or OLE drag overrides)
        const bool toTimer = m_expandToTimerPending;
        m_expandToTimerPending = false;
        if (toTimer) {
            CloseReminderInfo(true);
            CloseScheduleExpand(true);
            m_selectedCalendarDay = 0;
            m_activePage = 2;
            m_animator.SnapPage(2, m_metrics);
            SyncRemindersCache();
        } else if (!m_opts.forcedState.has_value() && !m_autoShowcaseExpanded && !m_oleDragActive) {
            const int targetPage = DefaultExpandPage();
            if (m_activePage != targetPage) {
                CloseReminderInfo(true);
                CloseScheduleExpand(true);
                m_selectedCalendarDay = 0;
                m_activePage = targetPage;
            }
            if (m_activePage == 3) {
                SyncDrawerLayoutWidth();
            }
            if (m_animator.ContentAlpha() <= 0.05f) {
                m_animator.SnapPage(targetPage, m_metrics);
            } else {
                m_animator.SetPage(targetPage, m_metrics);
            }
        }
        // Snap expanded lyrics scroll directly to the current line on open
        m_snapNextLyricScroll = true;
        if (m_activePage == 0) {
            m_hudService.RefreshBatteryDevices();
        }
        if (m_hudDragging) {
            m_hudDragging = false;
            ReleaseCapture();
        }
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerHudDismiss);
            KillTimer(m_window.Hwnd(), kTimerNotifDismiss);
        }
        m_hudActive = false;
        m_notifActive = false;
        if (m_timerFinishedActive) {
            m_timerFinishedActive = false;
            m_timerService.DismissFinished();
        }
        m_transient = TransientMode::None;
        m_animator.SetTransientMode(m_metrics, TransientMode::None);
    }
    if (m_state != NotchState::Expanded) {
        if (m_timerWheelDragCol >= 0) {
            const int col = m_timerWheelDragCol;
            m_timerWheelDragCol = -1;
            ReleaseCapture();
            const float snapped = std::round(m_animator.TimerWheelTarget(col));
            m_animator.SetTimerWheelTarget(col, snapped, false);
            m_timerService.SetSetupValue(col, static_cast<int>(std::lround(snapped)));
            NormalizeTimerWheelValue(col);
        }
        if (m_editingReminder) {
            EndReminderEdit(true);
        }
        CloseReminderInfo(false);
        CloseScheduleExpand(false);
        m_drawerConfirmClearArmed = false;
        m_clipConfirmClearArmed = false;
        m_dragCandidateActive = false;
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerMediaAutoCollapse);
            KillTimer(m_window.Hwnd(), kTimerMediaMorphLead);
            KillTimer(m_window.Hwnd(), kTimerDrawerClearConfirm);
            KillTimer(m_window.Hwnd(), kTimerClipClearConfirm);
        }
        m_autoShowcaseExpanded = false;
        CloseAudioPicker(false);
        m_hoveredHit = HitId::None;
        m_pressedHit = HitId::None;
        m_hoveredHitPayload = -1;
        m_pressedHitPayload = -1;
        m_animator.SetAirPlayButtonState(false, false);
        m_animator.SetBatteryRingHovered(-1);
        for (int i = 0; i < 3; ++i) {
            m_animator.SetButtonHovered(i, false);
            m_animator.SetButtonPressed(i, false, false);
        }
    }

    m_animator.SetState(m_metrics, m_state, HasCollapsedActivity());
    SyncTimerVisualFlags();
    SyncAmbientGlow();
    m_dirty = true;
    UpdateGuardRect();
    UpdateDynamicTimers();

    if (m_state == NotchState::Collapsed && m_window.Hwnd()) {
        SetTimer(m_window.Hwnd(), kTimerTrimMemory, 30000, nullptr);
        m_trimTimerActive = true;
    } else if (m_trimTimerActive && m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerTrimMemory);
        m_trimTimerActive = false;
    }
    if (m_state == NotchState::Collapsed && !m_isMouseInside) {
        EvaluateMaximizedDockState(false);
    }
}

void App::SwitchPage(int page) {
    page = std::clamp(page, 0, 3);
    if (page == m_activePage) {
        return;
    }
    if (m_editingReminder) {
        EndReminderEdit(true);
    }
    if (m_activePage == 2 && page != 2) {
        CloseReminderInfo(true);
    }
    if (m_activePage == 1 && page != 1) {
        CloseScheduleExpand(true);
    }
    if (m_activePage == 0 && page != 0) {
        m_animator.SetBatteryRingHovered(-1);
        CloseAudioPicker(true);
    }
    m_activePage = page;
    if (m_activePage == 0) {
        m_hudService.RefreshBatteryDevices();
    } else if (m_activePage == 2) {
        SyncRemindersCache();
    } else if (m_activePage == 3) {
        SyncDrawerLayoutWidth();
    }
    m_animator.SetPage(m_activePage, m_metrics);
    UpdateGuardRect();
    m_dirty = true;
    UpdateDynamicTimers();
}

void App::RefreshBatteryDevices() {
    m_batteryDevices = m_hudService.GetBatteryDevices();
    if (m_state == NotchState::Expanded && m_activePage == 0) {
        m_dirty = true;
    }
}

void App::ClearDrawerBitmapCacheIfNeeded() {
    const uint64_t devGen = m_renderer.DeviceGeneration();
    if (m_drawerBitmapDeviceGen != devGen) {
        m_drawerBitmaps.clear();
        m_drawerBitmapDeviceGen = devGen;
    }
}

ID2D1Bitmap1* App::ResolveDrawerBitmap(uint64_t key, const uint8_t* pixels, uint32_t w, uint32_t h) {
    if (!pixels || w == 0 || h == 0) return nullptr;
    ClearDrawerBitmapCacheIfNeeded();
    auto it = m_drawerBitmaps.find(key);
    if (it != m_drawerBitmaps.end() && it->second) {
        return it->second.Get();
    }
    auto bmp = m_renderer.CreateBitmapFromPBGRA(pixels, w, h, w * 4u);
    if (!bmp) return nullptr;
    ID2D1Bitmap1* raw = bmp.Get();
    m_drawerBitmaps[key] = std::move(bmp);
    return raw;
}

float App::GetDrawerCardHover(uint64_t id) const {
    auto it = m_drawerCardAnims.find(id);
    return (it != m_drawerCardAnims.end()) ? std::clamp(it->second.hover.value, -0.05f, 1.16f) : 0.0f;
}

ClipCardVisualAnim App::GetClipCardAnim(uint64_t contentKey, bool isPinned) const {
    ClipCardVisualAnim out{};
    auto it = m_clipCardAnims.find(contentKey);
    if (it != m_clipCardAnims.end() && it->second.initialized) {
        out.rawPinMix = it->second.pinMix.value;
        out.settleY = it->second.settleY.value;
        out.pinBtnScale = std::max(0.5f, it->second.pinBtnScale.value);
        out.hoverMix = std::clamp(it->second.hover.value, -0.04f, 1.12f);
        out.offsetY = it->second.offsetY.value;
        out.floatLift = std::clamp(it->second.floatLift.value, 0.0f, 1.18f);
    } else {
        out.rawPinMix = isPinned ? 1.0f : 0.0f;
        out.settleY = isPinned ? 0.0f : -1.0f;
        out.pinBtnScale = 1.0f;
        out.hoverMix = 0.0f;
    }
    return out;
}

void App::SyncDrawerLayoutWidth() {
    const float desiredDrawerW = ComputeDrawerDesiredExpandedWidth(m_drawer, m_metrics);
    if (std::fabs(desiredDrawerW - m_metrics.drawerExpandedWidth) > 0.5f) {
        m_metrics.drawerExpandedWidth = desiredDrawerW;
        if (m_activePage == 3) {
            m_animator.UpdateExpandedPageWidth(m_metrics);
        }
    }
    const float collapsedW = m_media.hasSession
        ? MeasureCollapsedWidthForText(m_collapsedCurrText)
        : (m_drawer.files.empty() ? m_baseActivityWidth : 196.0f);
    if (std::fabs(collapsedW - m_metrics.activityWidth) > 0.5f) {
        m_metrics.activityWidth = collapsedW;
        m_animator.SetActivityWidth(m_metrics);
    }
}

void App::RefreshDrawerState() {
    const bool prevActivity = HasCollapsedActivity();
    m_drawer = m_drawerService.GetSnapshot();
    const bool nowActivity = HasCollapsedActivity();

    // Evict stale file bitmaps; prune only absent drawer/clip spring entries so active animations stay continuous
    m_drawerBitmaps.clear();
    if (m_drawer.files.empty()) {
        m_drawerCardAnims.clear();
        m_drawerConfirmClearArmed = false;
        m_drawerScrollTarget = 0.0f;
        m_animator.SetDrawerScrollX(0.0f, true);
    } else {
        for (auto it = m_drawerCardAnims.begin(); it != m_drawerCardAnims.end(); ) {
            bool alive = false;
            for (const auto& f : m_drawer.files) {
                if (f.id == it->first) { alive = true; break; }
            }
            if (!alive) it = m_drawerCardAnims.erase(it);
            else ++it;
        }
    }
    auto hasUnpinnedHistory = [&]() -> bool {
        for (const auto& h : m_drawer.historyClips) {
            if (h.kind == ClipContentKind::None) continue;
            bool pinned = false;
            for (const auto& p : m_drawer.pinnedClips) {
                if (p.kind == h.kind && p.contentKey != 0 && p.contentKey == h.contentKey &&
                    (h.kind != ClipContentKind::Text || p.text == h.text)) {
                    pinned = true;
                    break;
                }
            }
            if (!pinned) return true;
        }
        return false;
    };
    if (!hasUnpinnedHistory()) {
        m_clipConfirmClearArmed = false;
        if (m_window.Hwnd()) KillTimer(m_window.Hwnd(), kTimerClipClearConfirm);
    }
    if (m_drawer.historyClips.empty() && m_drawer.pinnedClips.empty()) {
        m_clipboardScrollTarget = 0.0f;
        m_animator.SetClipboardScrollY(0.0f, true);
    }
    if (m_clipCardAnims.size() > 96) {
        for (auto it = m_clipCardAnims.begin(); it != m_clipCardAnims.end(); ) {
            bool alive = false;
            for (const auto& h : m_drawer.historyClips) {
                if (h.kind != ClipContentKind::None && h.contentKey == it->first) { alive = true; break; }
            }
            if (!alive) {
                for (const auto& p : m_drawer.pinnedClips) {
                    if (p.contentKey == it->first) { alive = true; break; }
                }
            }
            if (!alive) it = m_clipCardAnims.erase(it);
            else ++it;
        }
    }
    const float stageW = std::max(120.0f, m_metrics.ExpandedWidthForPage(3) - 36.0f - 12.0f - 156.0f);
    const float maxSX = ComputeDrawerMaxScrollX(m_drawer, stageW);
    m_drawerScrollTarget = std::clamp(m_drawerScrollTarget, 0.0f, maxSX);
    m_animator.SetDrawerScrollX(m_drawerScrollTarget, false);

    const float maxSY = ComputeClipboardMaxScrollY(m_drawer, m_metrics.PageContentHeight() - 24.0f);
    m_clipboardScrollTarget = std::clamp(m_clipboardScrollTarget, 0.0f, maxSY);
    m_animator.SetClipboardScrollY(m_clipboardScrollTarget, false);

    SyncDrawerLayoutWidth();
    if (prevActivity != nowActivity && m_state != NotchState::Expanded) {
        m_animator.SetState(m_metrics, m_state, nowActivity);
    }
    SyncTimerVisualFlags();
    m_settingsWindow.NotifyDrawerCountsChanged(
        static_cast<int>(m_drawer.files.size()),
        static_cast<int>(m_drawer.pinnedClips.size())
    );
    m_dirty = true;
}

void App::OnClipboardUpdate() {
    if (!m_config.enableClipboardSync) {
        return;
    }
    if (!m_drawerService.SyncSystemClipboard(m_window.Hwnd())) {
        if (m_clipRetryCount < 3 && m_window.Hwnd()) {
            ++m_clipRetryCount;
            SetTimer(m_window.Hwnd(), kTimerClipboardRetry, 40, nullptr);
        }
        return;
    }
    m_clipRetryCount = 0;
    RefreshDrawerState();
}

void App::RefreshAudioDevices() {
    m_audioDevices = m_hudService.GetAudioOutputs();
    if (m_audioPickerOpen) {
        const float listViewportH = m_media.hasSession
            ? std::max(1.0f, m_metrics.PageContentHeight() - 26.0f)
            : (116.0f - 7.0f - 28.0f);
        const float maxScroll = ComputeAudioPickerMaxScrollY(m_audioDevices.size(), listViewportH);
        m_audioPickerScrollTarget = std::clamp(m_audioPickerScrollTarget, 0.0f, maxScroll);
        m_animator.SetAudioPickerScrollTarget(m_audioPickerScrollTarget, false);
    }
    if (m_state == NotchState::Expanded && m_activePage == 0) {
        m_dirty = true;
    }
}

void App::CloseAudioPicker(bool snap) {
    if (!m_audioPickerOpen) {
        return;
    }
    m_audioPickerOpen = false;
    m_audioPickerScrollTarget = 0.0f;
    m_animator.SetAudioPickerScrollTarget(0.0f, snap);
    m_animator.SetAudioPickerOpen(false, snap);
    m_dirty = true;
}

void App::SyncRemindersCache() {
    m_activeReminders = m_reminderService.GetActiveItems();
    m_scheduledReminders = m_reminderService.GetScheduledItems();
    m_activeReminderCount = m_reminderService.ActiveCount();
    m_completedHistoryCount = m_reminderService.CompletedHistoryCount();
    int actSched = 0;
    for (const auto& r : m_scheduledReminders) {
        if (!r.completed && !r.completing) {
            ++actSched;
        }
    }
    m_activeScheduledCount = actSched;
    const float viewportH = 112.0f;
    const float maxScroll = ComputeRemindersMaxScrollY(m_activeReminders.size(), viewportH);
    m_remindersScrollTarget = std::clamp(m_remindersScrollTarget, 0.0f, maxScroll);
    m_animator.SetRemindersScrollTarget(m_remindersScrollTarget, false);
    m_settingsWindow.NotifyDynamicDataChanged(
        m_zorder.IsInHigherBand(),
        m_activeReminderCount,
        m_activeScheduledCount,
        m_completedHistoryCount
    );
}

void App::CloseScheduleExpand(bool snap) {
    if (m_expandedScheduleIso.empty() && !snap) {
        return;
    }
    m_expandedScheduleIso.clear();
    if (snap) {
        m_lastExpandedScheduleIso.clear();
        m_scheduleScrollTarget = 0.0f;
        m_animator.SetScheduleScrollTarget(0.0f, true);
    }
    m_animator.SetScheduleExpandOpen(false, snap);
    m_dirty = true;
}

void App::CloseReminderInfo(bool snap) {
    if (m_infoReminderId == 0 && !snap) {
        return;
    }
    m_infoReminderId = 0;
    if (snap) {
        m_lastInfoReminderId = 0;
    }
    m_animator.SetReminderInfoOpen(false, snap);
    m_dirty = true;
}

void App::BeginReminderEdit() {
    CloseReminderInfo(false);
    m_editingReminder = true;
    m_reminderEditBuf.clear();
    m_reminderImeComp.clear();
    m_caretVisible = true;
    const float viewportH = 112.0f;
    const float maxScroll = ComputeRemindersMaxScrollY(m_activeReminders.size(), viewportH);
    if (maxScroll > 0.5f) {
        m_remindersScrollTarget = maxScroll;
        m_animator.SetRemindersScrollTarget(m_remindersScrollTarget, false);
    }
    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerCollapseDelay);
        SetTimer(m_window.Hwnd(), kTimerCaretBlink, 530, nullptr);
    }
    const float scale = m_window.Scale();
    POINT caretPx{
        static_cast<LONG>(std::lround(m_reminderCaretDip.x * scale)),
        static_cast<LONG>(std::lround(m_reminderCaretDip.y * scale))
    };
    m_window.SetTextInputMode(true, caretPx);
    m_dirty = true;
}

void App::EndReminderEdit(bool commit) {
    if (!m_editingReminder) {
        return;
    }
    const std::wstring pending = m_reminderEditBuf;
    m_editingReminder = false;
    m_reminderEditBuf.clear();
    m_reminderImeComp.clear();
    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerCaretBlink);
    }
    m_window.SetTextInputMode(false);

    if (commit) {
        if (m_reminderService.Add(pending, ReminderService::FormatIsoDateOffset(0)) != 0) {
            SyncRemindersCache();
            const float viewportH = 112.0f;
            const float maxScroll = ComputeRemindersMaxScrollY(m_activeReminders.size(), viewportH);
            m_remindersScrollTarget = maxScroll;
            m_animator.SetRemindersScrollTarget(m_remindersScrollTarget, false);
        }
    }

    if (!m_isMouseInside && !m_opts.forcedState.has_value() && m_state == NotchState::Expanded && m_window.Hwnd()) {
        SetTimer(m_window.Hwnd(), kTimerCollapseDelay, static_cast<UINT>(m_config.collapseDelayMs), nullptr);
    }
    m_dirty = true;
}

void App::RefreshMediaState() {
    if (m_settingsWindow.IsOpen()) {
        m_settingsWindow.NotifyMediaSourcesChanged(m_mediaService.GetKnownSources());
    }

    const uint64_t prevVersion = m_media.version;
    MediaSnapshot nextSnap = m_mediaService.GetSnapshot();
    if (m_initialMediaSynced && nextSnap.version == prevVersion) {
        return;
    }

    const bool prevActivity = HasCollapsedActivity();
    const bool prevSession = m_media.hasSession;
    const bool prevPlaying = m_media.isPlaying;
    m_media = std::move(nextSnap);
    const bool nowActivity = HasCollapsedActivity();
    const uint64_t nowMs = GetTickCount64();

    const bool isInitialBootSync = (!m_initialMediaSynced && (nowMs - m_bootTickMs) < 1500);
    m_initialMediaSynced = true;

    if (prevActivity != nowActivity && m_state != NotchState::Expanded) {
        m_animator.SetState(m_metrics, m_state, nowActivity);
    }

    if (!m_media.hasSession) {
        m_hasPendingPlayToggle = false;
        m_armPlayShowcase = false;
        m_autoShowcaseExpanded = false;
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerPlayReconcile);
            KillTimer(m_window.Hwnd(), kTimerMediaMorphLead);
            KillTimer(m_window.Hwnd(), kTimerMediaAutoCollapse);
        }
        m_animator.InitPlayState(false);
        m_animator.SetMediaLayoutMorph(0.0f, isInitialBootSync);
    } else if (!prevSession) {
        m_hasPendingPlayToggle = false;
        if (m_window.Hwnd()) KillTimer(m_window.Hwnd(), kTimerPlayReconcile);
        m_animator.InitPlayState(m_media.isPlaying);

        if (isInitialBootSync) {
            m_animator.SetMediaLayoutMorph(1.0f, true);
        } else if (!m_media.isPlaying) {
            // Session registered in paused state: arm showcase for when playback actually begins
            m_armPlayShowcase = true;
            m_armPlayShowcaseUntilMs = nowMs + 12000;
            if (m_state == NotchState::Expanded) {
                m_animator.SetMediaLayoutMorph(1.0f, false);
            } else {
                m_animator.SetMediaLayoutMorph(0.0f, true);
            }
        } else {
            // Fresh playback started directly from idle: auto-expand with linear scale/displacement morph
            m_armPlayShowcase = false;
            const bool suppressAutoPop = (m_config.maximizedHideMode == 2 && m_zorder.HasMaximizedWindow());
            if (!m_zorder.IsHiddenForFullscreen() && !m_opts.forcedState.has_value() && !suppressAutoPop) {
                if (m_edgeDocked) {
                    SetEdgeDocked(false, false);
                }
                if (m_audioPickerOpen) {
                    m_audioPickerOpen = false;
                    m_animator.SetAudioPickerOpen(false, false);
                }
                if (m_state != NotchState::Expanded) {
                    m_activePage = 0;
                    m_animator.SetPage(0, m_metrics);
                    m_animator.SetMediaLayoutMorph(0.0f, true);
                    m_autoShowcaseExpanded = true;
                    TransitionTo(NotchState::Expanded);
                    if (m_window.Hwnd()) {
                        // Let the expanded idle + 2x2 battery view settle clearly before the ~0.95s morph begins
                        SetTimer(m_window.Hwnd(), kTimerMediaMorphLead, 580, nullptr);
                        SetTimer(m_window.Hwnd(), kTimerMediaAutoCollapse, 4800, nullptr);
                    }
                } else {
                    m_animator.SetMediaLayoutMorph(1.0f, false);
                }
            } else {
                m_animator.SetMediaLayoutMorph(1.0f, false);
            }
        }
    } else {
        // Existing session transitioning paused -> playing shortly after idle registration
        const bool armedStart = m_armPlayShowcase && !prevPlaying && m_media.isPlaying && nowMs <= m_armPlayShowcaseUntilMs;
        if (m_hasPendingPlayToggle) {
            if (m_media.isPlaying == m_expectedIsPlaying) {
                // Player confirmed our optimistic toggle; clear guard without firing a duplicate bounce
                m_hasPendingPlayToggle = false;
                if (m_window.Hwnd()) KillTimer(m_window.Hwnd(), kTimerPlayReconcile);
            } else if (nowMs >= m_pendingPlayUntilMs) {
                // Guard expired and player still reports opposite state; reconcile cleanly
                m_hasPendingPlayToggle = false;
                if (m_window.Hwnd()) KillTimer(m_window.Hwnd(), kTimerPlayReconcile);
                m_animator.SetPlaying(m_media.isPlaying, false);
            }
            // Else: stale pre-command snapshot arrived in-flight; preserve optimistic morph smoothly
        } else {
            const bool allowPulse = (nowMs - m_lastUserPlayClickMs) > 900;
            m_animator.SetPlaying(m_media.isPlaying, allowPulse);
        }

        if (armedStart) {
            m_armPlayShowcase = false;
            const bool suppressAutoPop = (m_config.maximizedHideMode == 2 && m_zorder.HasMaximizedWindow());
            if (!m_zorder.IsHiddenForFullscreen() && !m_opts.forcedState.has_value() && !suppressAutoPop) {
                if (m_edgeDocked) {
                    SetEdgeDocked(false, false);
                }
                if (m_state != NotchState::Expanded) {
                    m_activePage = 0;
                    m_animator.SetPage(0, m_metrics);
                    m_animator.SetMediaLayoutMorph(0.0f, true);
                    m_autoShowcaseExpanded = true;
                    TransitionTo(NotchState::Expanded);
                    if (m_window.Hwnd()) {
                        // Let the expanded idle + 2x2 battery view settle clearly before the ~0.95s morph begins
                        SetTimer(m_window.Hwnd(), kTimerMediaMorphLead, 580, nullptr);
                        SetTimer(m_window.Hwnd(), kTimerMediaAutoCollapse, 4800, nullptr);
                    }
                } else {
                    m_animator.SetMediaLayoutMorph(1.0f, false);
                }
            } else {
                m_animator.SetMediaLayoutMorph(1.0f, false);
            }
        } else if (m_state == NotchState::Expanded || m_animator.MediaLayoutMorph() < 0.99f) {
            if (!m_autoShowcaseExpanded) {
                m_animator.SetMediaLayoutMorph(1.0f, false);
            }
        }
    }

    SyncAmbientGlow();
    SyncTimerVisualFlags();
    RequestLyricsIfNeeded();
    UpdateLyricsTimeline(0.0f, false, false);
    m_dirty = true;
    UpdateDynamicTimers();
}

void App::RefreshLyricsState() {
    m_lyrics = m_lyricsService.GetSnapshot();
    m_snapNextLyricScroll = true;
    UpdateLyricsTimeline(0.0f, true, false);
    m_dirty = true;
    UpdateDynamicTimers();
}

void App::RefreshWeatherState() {
    m_weather = m_weatherService.GetSnapshot();
    if (m_state == NotchState::Expanded && m_activePage == 1) {
        m_dirty = true;
    }
    m_settingsWindow.NotifyDynamicDataChanged(
        m_zorder.IsInHigherBand(),
        m_activeReminderCount,
        m_activeScheduledCount,
        m_completedHistoryCount
    );
}

void App::SyncAmbientGlow() {
    if (!m_config.coverGlow) {
        m_animator.SetGlow(false, D2D1::ColorF(0, 0, 0, 0));
        return;
    }
    // Keep TimerFinished alert pill pure OLED pitch black (1:1 Image 2 contrast)
    if (m_state != NotchState::Expanded &&
        m_transient == TransientMode::TimerFinished) {
        m_animator.SetGlow(false, D2D1::ColorF(0, 0, 0, 0));
        return;
    }
    if (m_state != NotchState::Expanded &&
        m_transient == TransientMode::Notification &&
        m_activeNotif.hasAccent) {
        m_animator.SetGlow(true, m_activeNotif.accentColor);
        return;
    }
    if (m_media.hasSession && m_media.hasAccent && m_media.coverPixels != nullptr) {
        m_animator.SetGlow(true, m_media.accentColor);
        return;
    }
    m_animator.SetGlow(false, D2D1::ColorF(0, 0, 0, 0));
}

void App::UpdateTransientMode() {
    TransientMode next = TransientMode::None;
    if (m_timerFinishedActive && !m_zorder.IsHiddenForFullscreen()) {
        next = TransientMode::TimerFinished;
    } else if (m_hudActive) {
        next = TransientMode::Hud;
    } else if (m_notifActive) {
        next = TransientMode::Notification;
    }
    const bool changed = (next != m_transient);
    m_transient = next;
    if (changed) {
        if (m_transient != TransientMode::None && m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerHoverDwell);
            if (m_state == NotchState::Hover) {
                m_state = NotchState::Collapsed;
            }
        }
        m_animator.SetTransientMode(m_metrics, m_transient);
        SyncTimerVisualFlags();
        SyncAmbientGlow();
        UpdateGuardRect();
        m_dirty = true;
    }
}

void App::RefreshHudState() {
    const HudSnapshot next = m_hudService.GetSnapshot();
    if (next.version == m_hud.version || next.kind == HudKind::None) {
        return;
    }
    const bool wasVisibleSameKind = (m_hudActive && m_transient == TransientMode::Hud && m_hud.kind == next.kind);
    m_hud = next;

    if (!m_config.enableSystemHud || m_zorder.IsHiddenForFullscreen()) {
        return;
    }

    // Keep values synced silently if user is actively working inside Expanded panel
    if (m_state == NotchState::Expanded) {
        m_animator.SetHudValue(m_hud.value, true);
        m_animator.SetHudMuted(m_hud.muted, true);
        return;
    }

    if (!m_hudDragging) {
        m_animator.SetHudValue(m_hud.value, !wasVisibleSameKind);
    }
    m_animator.SetHudMuted(m_hud.muted, !wasVisibleSameKind);
    SyncHudTrackHeight(!wasVisibleSameKind);
    if (m_hud.kind == HudKind::Volume && m_hud.muteChanged) {
        m_animator.TriggerHudMuteShake(m_hud.muted);
    }
    if (m_hud.edgePulse != 0) {
        m_animator.TriggerHudEdgeBounce(m_hud.edgePulse);
    }

    m_hudActive = true;
    if (m_edgeDocked) {
        SetEdgeDocked(false, false);
    }
    UpdateTransientMode();

    if (HWND hwnd = m_window.Hwnd()) {
        if (!m_hudDragging && !(m_isMouseInside && m_transient == TransientMode::Hud)) {
            SetTimer(hwnd, kTimerHudDismiss, 1600, nullptr);
        }
    }
    m_dirty = true;
}

void App::RefreshNotificationState() {
    NotificationItem latest{};
    int incomingCount = 0;
    while (m_notifService.PopNext(latest)) {
        ++incomingCount;
    }
    if (incomingCount == 0) {
        return;
    }
    if (!m_config.enableNotifications || m_zorder.IsHiddenForFullscreen() || m_state == NotchState::Expanded) {
        return;
    }
    if (m_config.maximizedHideMode == 2 && m_zorder.HasMaximizedWindow()) {
        return;
    }
    if (m_edgeDocked) {
        SetEdgeDocked(false, false);
    }

    const bool sameSource = m_notifActive &&
        (latest.brand != NotifyBrand::Generic
            ? (latest.brand == m_activeNotif.brand)
            : (!latest.appId.empty() && latest.appId == m_activeNotif.appId));

    if (sameSource) {
        m_notifBurstCount = std::min(99, m_notifBurstCount + incomingCount);
        m_animator.TriggerNotifSoftRefresh();
    } else {
        m_notifBurstCount = incomingCount;
        m_animator.TriggerNotifPop();
    }

    m_activeNotif = std::move(latest);
    m_notifActive = true;
    m_notifHoverStartMs = GetTickCount64();
    m_animator.SetNotifWidth(m_metrics, MeasureNotifBannerWidth(m_activeNotif));
    UpdateTransientMode();
    SyncAmbientGlow();
    UpdateDynamicTimers();

    if (HWND hwnd = m_window.Hwnd()) {
        if (!(m_isMouseInside && m_transient == TransientMode::Notification)) {
            SetTimer(hwnd, kTimerNotifDismiss, 4000, nullptr);
        }
    }
    m_dirty = true;
}

void App::DismissHud() {
    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerHudDismiss);
    }
    if (m_hudDragging) {
        m_hudDragging = false;
        ReleaseCapture();
    }
    if (m_hudActive) {
        m_hudActive = false;
        UpdateTransientMode();
        EvaluateMaximizedDockState(false);
    }
}

void App::DismissNotification() {
    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerNotifDismiss);
    }
    if (m_notifActive) {
        m_notifActive = false;
        UpdateTransientMode();
        UpdateDynamicTimers();
        EvaluateMaximizedDockState(false);
    }
}

void App::SyncTimerVisualFlags() {
    const bool active = m_timerService.IsActive();
    const bool hasAct = HasCollapsedActivity();
    const bool inIdle = (!hasAct && active);
    const bool showOrb = (hasAct && active &&
                          m_state != NotchState::Expanded &&
                          m_transient == TransientMode::None &&
                          !m_edgeDocked &&
                          !m_zorder.IsHiddenForFullscreen());
    if (!showOrb) {
        m_animator.SetTimerOrbHovered(false);
    }
    m_animator.SetTimerCollapsedFlags(m_metrics, inIdle, showOrb);
    UpdateDynamicTimers();
}

void App::DismissTimerFinished() {
    m_timerFinishedActive = false;
    m_timerService.DismissFinished();
    UpdateTransientMode();
    SyncTimerVisualFlags();
    EvaluateMaximizedDockState(false);
    m_dirty = true;
}

void App::ExpandToTimerPage() {
    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerHoverDwell);
    }
    if (m_edgeDocked) {
        SetEdgeDocked(false, false);
    }
    m_expandToTimerPending = true;
    m_activePage = 2;
    m_animator.SnapPage(2, m_metrics);
    TransitionTo(NotchState::Expanded);
    m_expandToTimerPending = false;
    m_dirty = true;
}

void App::NormalizeTimerWheelValue(int col) {
    if (col < 0 || col >= 3) {
        return;
    }
    const float maxVal = (col == 0) ? 24.0f : 60.0f;
    const float target = m_animator.TimerWheelTarget(col);
    if (std::fabs(target) > maxVal * 4.0f) {
        const float cycles = std::floor(target / maxVal);
        m_animator.ShiftTimerWheelValue(col, -cycles * maxVal);
    }
}

void App::SyncHudTrackHeight(bool snap) {
    const float h = m_hudDragging
        ? 6.6f
        : ((m_hud.kind == HudKind::Volume && m_hud.muted) ? 4.4f : 5.0f);
    m_animator.SetHudTrackHeight(h, snap);
}

float App::MeasureNotifBannerWidth(const NotificationItem& item) const {
    auto* dwrite = m_renderer.DWriteFactory();
    const auto& fonts = m_renderer.Fonts();
    if (!dwrite) {
        return 356.0f;
    }

    auto measureStr = [&](const std::wstring& text, IDWriteTextFormat* fmt) -> float {
        if (text.empty() || !fmt) return 0.0f;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, 2048.0f, 32.0f, &layout)) || !layout) {
            return 0.0f;
        }
        DWRITE_TEXT_METRICS tm{};
        return SUCCEEDED(layout->GetMetrics(&tm)) ? tm.widthIncludingTrailingWhitespace : 0.0f;
    };

    const std::wstring title = item.title.empty() ? item.appName : item.title;
    const std::wstring body = item.body.empty() ? L"收到一条新通知" : item.body;
    const float row1W = measureStr(title, fonts.notifTitle.Get()) +
                        measureStr(item.appName + L" · 刚刚", fonts.notifTag.Get()) + 18.0f;
    const float row2W = measureStr(body, fonts.notifBodyFull.Get());
    // 13 (left pad) + 36 (icon) + 11 (gap) + textW + 16 (right pad) = 76 + textW
    const float needed = 76.0f + std::ceil(std::max(row1W, row2W));
    const float maxW = std::min(404.0f, std::max(300.0f, m_metrics.expandedWidth - 28.0f));
    return std::clamp(needed, 318.0f, maxW);
}

void App::ApplyHudSliderAtX(float dipX) {
    const float w = m_hudSliderTrackRect.right - m_hudSliderTrackRect.left;
    if (w <= 2.0f) {
        return;
    }
    const float raw = (dipX - m_hudSliderTrackRect.left) / w;
    const float val = std::clamp(raw, 0.0f, 1.0f);
    m_animator.SetHudValue(val, false);
    if (m_hud.kind == HudKind::Volume) {
        if (m_hud.muted && val > 0.002f) {
            m_hud.muted = false;
            m_animator.SetHudMuted(false, false);
            SyncHudTrackHeight(false);
        }
        m_hud.value = val;
        m_hudService.SetVolume(val);
    } else if (m_hud.kind == HudKind::Brightness) {
        m_hud.value = val;
        m_hudService.SetBrightness(val);
    }
    m_dirty = true;
}

void App::EnsureNotifIconBitmap() {
    const uint64_t devGen = m_renderer.DeviceGeneration();
    if (m_uploadedNotifSeq == m_activeNotif.seq && m_uploadedNotifDeviceGen == devGen) {
        return;
    }
    m_notifIconBitmap.Reset();
    m_uploadedNotifSeq = m_activeNotif.seq;
    m_uploadedNotifDeviceGen = devGen;

    if (m_activeNotif.iconPixels && !m_activeNotif.iconPixels->empty() &&
        m_activeNotif.iconWidth > 0 && m_activeNotif.iconHeight > 0) {
        m_notifIconBitmap = m_renderer.CreateBitmapFromPBGRA(
            m_activeNotif.iconPixels->data(),
            m_activeNotif.iconWidth,
            m_activeNotif.iconHeight,
            m_activeNotif.iconWidth * 4
        );
    }
}

void App::RequestLyricsIfNeeded() {
    const std::wstring cleanTitle = TrimStr(m_media.title);
    if (!m_media.hasSession || cleanTitle.empty()) {
        if (!m_lastRequestedTrackKey.empty() || m_lyrics.status != LyricsStatus::Idle) {
            m_lastRequestedTrackKey.clear();
            m_lastRequestedDurationMs = 0;
            m_lyricsService.Clear();
            m_lyrics = m_lyricsService.GetSnapshot();
            m_lyricsRenderer.ClearCache();
            m_activeLyricIndex = -1;
            m_collapsedPrevText.clear();
            m_collapsedCurrText.clear();
            m_metrics.activityWidth = m_baseActivityWidth;
            m_animator.SetActivityWidth(m_metrics);
            m_snapNextLyricScroll = true;
        }
        return;
    }

    const std::wstring trackKey = MakeTrackKey(m_media.title, m_media.artist);
    if (trackKey != m_lastRequestedTrackKey) {
        m_lastRequestedTrackKey = trackKey;
        m_lastRequestedDurationMs = m_media.durationMs;
        m_lyricsService.RequestTrack(trackKey, m_media.title, m_media.artist, m_media.durationMs, m_media.appName);
        m_lyrics = m_lyricsService.GetSnapshot();
        m_lyricsRenderer.ClearCache();
        m_activeLyricIndex = -1;
        m_snapNextLyricScroll = true;
        UpdateLyricsTimeline(0.0f, true, true);
    } else if (m_lastRequestedDurationMs <= 0 && m_media.durationMs > 0 &&
               m_lyrics.status == LyricsStatus::Empty) {
        m_lastRequestedDurationMs = m_media.durationMs;
        m_lyricsService.RequestTrack(trackKey, m_media.title, m_media.artist, m_media.durationMs, m_media.appName);
        m_lyrics = m_lyricsService.GetSnapshot();
    }
}

float App::MeasureCollapsedWidthForText(const std::wstring& text) const {
    const float drawerExtra = m_drawer.files.empty() ? 0.0f : 50.0f;
    if (!m_media.hasSession) {
        return m_drawer.files.empty() ? m_baseActivityWidth : 196.0f;
    }
    auto* dwrite = m_renderer.DWriteFactory();
    const auto& fonts = m_renderer.Fonts();
    if (!dwrite || !fonts.activityLyric || text.empty()) {
        return m_baseActivityWidth + drawerExtra;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(
        text.c_str(),
        static_cast<UINT32>(text.size()),
        fonts.activityLyric.Get(),
        4096.0f,
        m_metrics.barHeight,
        &layout
    )) || !layout) {
        return m_baseActivityWidth + drawerExtra;
    }
    DWRITE_TEXT_METRICS tm{};
    if (FAILED(layout->GetMetrics(&tm))) {
        return m_baseActivityWidth + drawerExtra;
    }
    // 8.5 (left pad) + coverSize (~24) + 8.5 (gap) + textW + 12.0 (right pad) + 3.5 (safety) + optional drawer coexistence
    const float coverSize = std::clamp(m_metrics.barHeight - 8.0f, 22.5f, 25.0f);
    const float neededW = 32.5f + coverSize + std::ceil(tm.widthIncludingTrailingWhitespace) + drawerExtra;
    return std::clamp(neededW, m_baseActivityWidth + drawerExtra, m_maxActivityWidth + drawerExtra);
}

void App::UpdateLyricsTimeline(float dt, bool snapScroll, bool trackChanged) {
    if (!m_media.hasSession) {
        m_activeLyricIndex = -1;
        return;
    }

    const int64_t posMs = ComputeExtrapolatedPositionMs(m_media);
    const bool hasReady =
        (m_lyrics.status == LyricsStatus::Ready && m_lyrics.lines && !m_lyrics.lines->empty());

    int nextIdx = -1;
    if (hasReady) {
        nextIdx = LyricsRenderer::FindActiveLineIndex(*m_lyrics.lines, posMs);
    }
    m_activeLyricIndex = nextIdx;

    // Collapsed pill displayed text + dynamic notch width
    std::wstring desiredCollapsed;
    if (hasReady && nextIdx >= 0 && nextIdx < static_cast<int>(m_lyrics.lines->size())) {
        desiredCollapsed = (*m_lyrics.lines)[static_cast<size_t>(nextIdx)].text;
    } else {
        desiredCollapsed = m_media.title.empty() ? L"正在播放" : m_media.title;
    }

    if (trackChanged || desiredCollapsed != m_collapsedCurrText) {
        const bool hadPrevious = !m_collapsedCurrText.empty();
        m_collapsedPrevText = trackChanged ? L"" : m_collapsedCurrText;
        m_collapsedCurrText = desiredCollapsed;

        const float targetW = MeasureCollapsedWidthForText(m_collapsedCurrText);
        if (std::fabs(targetW - m_metrics.activityWidth) > 0.5f) {
            m_metrics.activityWidth = targetW;
            m_animator.SetActivityWidth(m_metrics);
        }
        if (!trackChanged && hadPrevious && m_state != NotchState::Expanded) {
            m_animator.TriggerCollapsedLineTransition();
        }
    }

    // Expanded right column cached layouts, scroll target, and smooth per-line focus
    if (hasReady) {
        const float rightColW = std::max(40.0f, (m_metrics.expandedWidth - 36.0f) * 0.5f - 14.0f);
        const float viewportH = std::max(40.0f, m_metrics.PageContentHeight());
        m_lyricsRenderer.EnsureLayouts(m_renderer, m_lyrics, rightColW, m_config.showTranslation);
        const float targetScrollY = m_lyricsRenderer.UpdateScrollAndFocus(nextIdx, viewportH, dt, snapScroll);
        m_animator.SetLyricScrollTarget(targetScrollY, snapScroll);
    } else {
        m_lyricsRenderer.ClearCache();
        m_animator.SetLyricScrollTarget(0.0f, true);
    }
}

void App::ApplyTypographyChange(bool forceReloadSystemFonts) {
    m_renderer.SetTypography(m_config.usePingFang, m_config.fontWeightTier, m_config.fontScalePercent, forceReloadSystemFonts);
    m_lyricsRenderer.ClearCache();
    if (!m_collapsedCurrText.empty()) {
        const float targetW = MeasureCollapsedWidthForText(m_collapsedCurrText);
        if (std::fabs(targetW - m_metrics.activityWidth) > 0.5f) {
            m_metrics.activityWidth = targetW;
            m_animator.SetActivityWidth(m_metrics);
        }
    }
    m_snapNextLyricScroll = true;
    m_dirty = true;
}

void App::OpenSettingsWindow() {
    SettingsContext ctx{};
    ctx.config = &m_config;
    ctx.weather = &m_weather;
    ctx.mediaSources = m_mediaService.GetKnownSources();
    ctx.hasPingFangFont = m_renderer.Fonts().hasPingFang;
    ctx.isHigherBand = m_zorder.IsInHigherBand();
    ctx.activeReminderCount = m_activeReminderCount;
    ctx.scheduledReminderCount = m_activeScheduledCount;
    ctx.completedHistoryCount = m_completedHistoryCount;
    ctx.drawerFileCount = static_cast<int>(m_drawer.files.size());
    ctx.pinnedClipCount = static_cast<int>(m_drawer.pinnedClips.size());
    ctx.onConfigChanged = [this]() {
        OnSettingsConfigChanged();
    };
    ctx.onClearDrawerFiles = [this]() {
        m_drawerService.ClearAllDrawerFiles();
        RefreshDrawerState();
    };
    ctx.onClearPinnedClips = [this]() {
        m_drawerService.ClearAllPinnedClips();
        RefreshDrawerState();
    };
    ctx.onDrawerFolderChanged = [this]() {
        m_drawerService.UpdateSettings(
            Config::EffectiveDrawerDirectory(m_config),
            Config::EffectiveClipboardPinDirectory(m_config),
            m_config.enableClipboardSync
        );
        RefreshDrawerState();
        Config::Save(m_config);
    };
    ctx.onFontInstalled = [this]() {
        ApplyTypographyChange(true);
        Config::Save(m_config);
        m_dirty = true;
    };
    ctx.onRequestRefreshMediaSources = [this]() {
        m_mediaService.RequestRefreshSessions();
    };
    ctx.onToggleMediaSourceAllowed = [this](const MediaSourceItem& item, bool allowed) {
        auto& list = m_config.blockedMediaApps;
        list.erase(
            std::remove_if(list.begin(), list.end(), [&](const BlockedMediaAppEntry& e) {
                return e.appKey == item.appKey;
            }),
            list.end()
        );
        if (!allowed) {
            list.push_back(BlockedMediaAppEntry{ item.appKey, item.displayName, item.rawAumid });
        }
        Config::Save(m_config);
        m_mediaService.SetBlockedApps(list);
    };
    ctx.onUnblockAllMediaSources = [this]() {
        if (!m_config.blockedMediaApps.empty()) {
            m_config.blockedMediaApps.clear();
            Config::Save(m_config);
            m_mediaService.SetBlockedApps(m_config.blockedMediaApps);
        }
    };
    ctx.onWeatherCityChanged = [this](const std::wstring& city) {
        m_weatherService.UpdateCityAndRefresh(city);
    };
    ctx.onRefreshWeather = [this]() {
        m_weatherService.ForceRefresh();
    };
    ctx.onClearReminderHistory = [this]() {
        if (m_reminderService.ClearCompletedHistory() > 0) {
            SyncRemindersCache();
            m_dirty = true;
        }
    };
    ctx.isAutoStartEnabled = [this]() {
        m_autoStart = Config::IsAutoStartEnabled();
        return m_autoStart;
    };
    ctx.setAutoStartEnabled = [this](bool enabled) {
        const bool ok = Config::SetAutoStartEnabled(enabled);
        if (ok) {
            m_autoStart = enabled;
        }
        return ok;
    };
    m_settingsWindow.Open(m_hInst, std::move(ctx));
}

void App::OnSettingsConfigChanged() {
    ApplyTypographyChange();
    m_animator.SetShowIdleClock(m_config.showIdleClock);
    m_zorder.SetHideInFullscreen(m_config.hideInFullscreen);
    if (!m_config.enableSystemHud && m_hudActive) {
        DismissHud();
    }
    if (!m_config.enableNotifications && m_notifActive) {
        DismissNotification();
    }
    SyncAmbientGlow();
    m_drawerService.UpdateSettings(
        Config::EffectiveDrawerDirectory(m_config),
        Config::EffectiveClipboardPinDirectory(m_config),
        m_config.enableClipboardSync
    );
    RefreshDrawerState();
    EvaluateMaximizedDockState(true);
    Config::Save(m_config);
    m_dirty = true;
}

void App::EnsureCoverBitmap() {
    const uint64_t devGen = m_renderer.DeviceGeneration();
    if (m_uploadedCoverVersion == m_media.coverVersion && m_uploadedDeviceGen == devGen) {
        return;
    }
    m_coverBitmap.Reset();
    m_uploadedCoverVersion = m_media.coverVersion;
    m_uploadedDeviceGen = devGen;

    if (m_media.coverPixels && !m_media.coverPixels->empty() &&
        m_media.coverWidth > 0 && m_media.coverHeight > 0) {
        m_coverBitmap = m_renderer.CreateBitmapFromPBGRA(
            m_media.coverPixels->data(),
            m_media.coverWidth,
            m_media.coverHeight,
            m_media.coverWidth * 4
        );
    }
}

void App::UpdateDynamicTimers() {
    HWND hwnd = m_window.Hwnd();
    if (!hwnd) {
        return;
    }

    const bool hasReadyLyrics =
        (m_lyrics.status == LyricsStatus::Ready && m_lyrics.lines && !m_lyrics.lines->empty());

    const bool settledDocked = (m_edgeDocked && m_animator.DockedMix() >= 0.995f && !m_animator.IsAnimating());

    const bool wantLyricTick =
        m_media.hasSession &&
        m_media.isPlaying &&
        !m_zorder.IsHiddenForFullscreen() &&
        !settledDocked &&
        hasReadyLyrics &&
        ((m_state == NotchState::Expanded && m_activePage == 0) || m_state != NotchState::Expanded);

    if (wantLyricTick && !m_activityTimerActive) {
        SetTimer(hwnd, kTimerActivityBar, 33, nullptr);
        m_activityTimerActive = true;
    } else if (!wantLyricTick && m_activityTimerActive) {
        KillTimer(hwnd, kTimerActivityBar);
        m_activityTimerActive = false;
    }

    const bool wantProgress = (m_state == NotchState::Expanded &&
                               m_activePage == 0 &&
                               m_media.hasSession &&
                               m_media.isPlaying &&
                               m_media.durationMs > 0 &&
                               !m_zorder.IsHiddenForFullscreen() &&
                               !settledDocked &&
                               !wantLyricTick);
    if (wantProgress && !m_progressTimerActive) {
        SetTimer(hwnd, kTimerProgress, 1000, nullptr);
        m_progressTimerActive = true;
    } else if (!wantProgress && m_progressTimerActive) {
        KillTimer(hwnd, kTimerProgress);
        m_progressTimerActive = false;
    }

    const bool wantNotifMarquee =
        m_notifActive &&
        m_transient == TransientMode::Notification &&
        m_state != NotchState::Expanded &&
        m_isMouseInside &&
        m_notifBodyOverflows &&
        !m_zorder.IsHiddenForFullscreen() &&
        !settledDocked;
    if (wantNotifMarquee && !m_notifMarqueeTimerActive) {
        SetTimer(hwnd, kTimerNotifMarquee, 33, nullptr);
        m_notifMarqueeTimerActive = true;
    } else if (!wantNotifMarquee && m_notifMarqueeTimerActive) {
        KillTimer(hwnd, kTimerNotifMarquee);
        m_notifMarqueeTimerActive = false;
    }

    if (!m_timerService.IsRunning()) {
        if (m_timerTickIntervalMs != 0) {
            KillTimer(hwnd, kTimerCountdown);
            m_timerTickIntervalMs = 0;
        }
    } else {
        const bool visibleOnTimer = (m_state == NotchState::Expanded && m_activePage == 2);
        const bool visibleCollapsed = (m_state != NotchState::Expanded &&
                                       m_transient == TransientMode::None &&
                                       !settledDocked);
        const bool timerVisible = !m_zorder.IsHiddenForFullscreen() && (visibleOnTimer || visibleCollapsed);
        UINT desiredMs = 250u;
        if (!timerVisible) {
            const uint64_t remMs = m_timerService.GetRemainingMs(GetTickCount64());
            desiredMs = static_cast<UINT>(std::clamp<uint64_t>(remMs + 20ull, 50ull, 60000ull));
        } else {
            const uint64_t totalMs = m_timerService.LastDurationMs();
            desiredMs = (totalMs <= 20000ull) ? 66u : ((totalMs <= 120000ull) ? 125u : 250u);
        }
        if (desiredMs != m_timerTickIntervalMs) {
            SetTimer(hwnd, kTimerCountdown, desiredMs, nullptr);
            m_timerTickIntervalMs = desiredMs;
        }
    }
}

void App::ScheduleMinuteClockTimer() {
    if (!m_window.Hwnd()) {
        return;
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    UINT delayMs = static_cast<UINT>((60 - st.wSecond) * 1000 - st.wMilliseconds + 50);
    delayMs = std::clamp(delayMs, 250u, 61000u);
    SetTimer(m_window.Hwnd(), kTimerClockMinute, delayMs, nullptr);
}

// Sensitivity index: 0 = 灵敏, 1 = 默认, 2 = 从容 (visual droplet dimensions never change)
static constexpr float kEdgeTrigW[3]       = { 152.0f, 104.0f, 64.0f };
static constexpr float kEdgeTrigH[3]       = { 8.0f,   5.5f,   3.2f  };
static constexpr UINT  kEdgeWakeDwellMs[3] = { 25u,    75u,    160u  };

int App::EffectiveEdgeSensitivity() const {
    return (m_config.maximizedHideMode == 0) ? std::clamp(m_config.edgeTriggerSensitivity, 0, 2) : 1;
}

NotchGeometryParams App::ComputeEffectiveShape(float centerX) const {
    const NotchGeometryParams rawShape = m_animator.CurrentShape(centerX);
    const float rawDock = m_animator.RawDockedMix();
    const float dock = std::clamp(rawDock, 0.0f, 1.0f);
    const float vis = m_animator.Visibility();

    NotchGeometryParams shape = rawShape;
    if (std::fabs(rawDock) > 0.0002f) {
        constexpr float kDropletBotW         = 24.0f;
        constexpr float kDropletTopExtraHalf = 20.0f;
        constexpr float kDropletH            = 4.6f;
        constexpr float kDropletBottomR      = 7.12f;
        constexpr float kDropletEarR         = 5.05f;

        if (rawDock > 0.0f) {
            shape.width         = rawShape.width + (kDropletBotW - rawShape.width) * dock;
            shape.topExtraHalfW = kDropletTopExtraHalf * dock;
            shape.height        = rawShape.height + (kDropletH - rawShape.height) * dock;
            shape.bottomRadius  = rawShape.bottomRadius + (kDropletBottomR - rawShape.bottomRadius) * dock;
            shape.earRadius     = rawShape.earRadius + (kDropletEarR - rawShape.earRadius) * dock;
            shape.crestMix      = dock;
        } else {
            const float bounce = std::min(-rawDock, 0.08f);
            shape.height = rawShape.height + (rawShape.height - kDropletH) * (bounce * 0.45f);
            shape.width  = rawShape.width  - (rawShape.width - kDropletBotW) * (bounce * 0.12f);
        }
    }

    // Fullscreen liquid top-edge absorption transform always overrides to 0px height
    if (vis < 0.999f) {
        const float melt = 1.0f - vis;
        shape.width = shape.width * (1.0f + 0.055f * melt);
        shape.height = shape.height * vis;
        shape.earRadius = shape.earRadius * (1.0f + 0.85f * melt);
        shape.bottomRadius = shape.bottomRadius * (0.65f + 0.35f * vis);
    }
    return shape;
}

void App::SetEdgeDocked(bool docked, bool snap) {
    if (m_opts.forcedState.has_value() && docked) {
        return;
    }
    if (m_edgeDocked == docked && !snap) {
        return;
    }
    m_edgeDocked = docked;
    HWND hwnd = m_window.Hwnd();
    if (docked) {
        if (hwnd) {
            KillTimer(hwnd, kTimerHoverDwell);
            KillTimer(hwnd, kTimerCollapseDelay);
            KillTimer(hwnd, kTimerMaxAutoDock);
            KillTimer(hwnd, kTimerEdgeWakeDwell);
        }
        m_edgeWakePending = false;
        if (m_editingReminder) {
            EndReminderEdit(true);
        }
        CloseAudioPicker(false);
        CloseReminderInfo(false);
        CloseScheduleExpand(false);
        if (m_state != NotchState::Collapsed) {
            m_state = NotchState::Collapsed;
            m_hoveredHit = HitId::None;
            m_pressedHit = HitId::None;
            m_animator.SetState(m_metrics, m_state, HasCollapsedActivity());
        }
        if (hwnd) {
            SetTimer(hwnd, kTimerTrimMemory, 30000, nullptr);
            m_trimTimerActive = true;
        }
    } else {
        if (hwnd) {
            KillTimer(hwnd, kTimerEdgeWakeDwell);
        }
        m_edgeWakePending = false;
        m_snapNextLyricScroll = true;
    }
    m_animator.SetEdgeDocked(docked, snap);
    SyncTimerVisualFlags();
    m_dirty = true;
}

void App::EvaluateMaximizedDockState(bool immediateForHideMode) {
    HWND hwnd = m_window.Hwnd();
    if (m_zorder.IsHiddenForFullscreen() || m_opts.forcedState.has_value()) {
        if (hwnd) KillTimer(hwnd, kTimerMaxAutoDock);
        return;
    }

    const int mode = std::clamp(m_config.maximizedHideMode, 0, 2);
    if (mode == 1) {
        if (hwnd) KillTimer(hwnd, kTimerMaxAutoDock);
        if (m_edgeDocked) SetEdgeDocked(false, false);
        return;
    }

    if (mode == 2) {
        const bool wantDock = m_zorder.HasMaximizedWindow();
        if (!wantDock) {
            if (hwnd) KillTimer(hwnd, kTimerMaxAutoDock);
            if (m_edgeDocked) SetEdgeDocked(false, false);
            return;
        }
        if (m_isMouseInside || m_state == NotchState::Expanded || m_editingReminder || m_hudActive) {
            if (hwnd) KillTimer(hwnd, kTimerMaxAutoDock);
            return;
        }
        if (!m_edgeDocked) {
            if (immediateForHideMode) {
                SetEdgeDocked(true, false);
            } else if (hwnd) {
                SetTimer(hwnd, kTimerMaxAutoDock, 260, nullptr);
            }
        }
        return;
    }

    // Mode 0 (默认): dock after short timeout when maximized or top-center is occluded; restore immediately on desktop
    const bool wantDock = m_zorder.HasMaximizedWindow() || m_zorder.HasTopOcclusion();
    if (!wantDock) {
        if (hwnd) KillTimer(hwnd, kTimerMaxAutoDock);
        if (m_edgeDocked) SetEdgeDocked(false, false);
        return;
    }
    if (m_isMouseInside || m_state == NotchState::Expanded || m_editingReminder ||
        m_transient != TransientMode::None || m_autoShowcaseExpanded) {
        if (hwnd) KillTimer(hwnd, kTimerMaxAutoDock);
        return;
    }
    if (!m_edgeDocked && hwnd) {
        const UINT delayMs = immediateForHideMode ? 2000u : 1350u;
        SetTimer(hwnd, kTimerMaxAutoDock, delayMs, nullptr);
    }
}

void App::UpdateGuardRect() {
    const float centerX = m_renderer.DipWidth() * 0.5f;
    const float scale = m_window.Scale();
    const NotchGeometryParams effShape = ComputeEffectiveShape(centerX);
    D2D1_RECT_F curBounds = GetNotchBounds(effShape);
    const float orbMix = m_animator.RawTimerOrbMix();
    if (orbMix > 0.05f) {
        const float orbBaseR = std::clamp(effShape.height * 0.45f, 12.0f, 14.8f);
        const float mainRight = effShape.centerX + effShape.width * 0.5f;
        const float detachedRight = mainRight + effShape.earRadius * 1.15f + 4.5f + orbBaseR * 2.0f + 4.0f;
        curBounds.right = std::max(curBounds.right, mainRight + (detachedRight - mainRight) * std::clamp(orbMix, 0.0f, 1.0f));
    }
    if (m_edgeDocked) {
        const int sens = EffectiveEdgeSensitivity();
        const float trigHalfW = kEdgeTrigW[sens] * 0.5f;
        curBounds.left = std::min(curBounds.left, centerX - trigHalfW);
        curBounds.right = std::max(curBounds.right, centerX + trigHalfW);
        curBounds.bottom = std::max(curBounds.bottom, kEdgeTrigH[sens]);
    }

    RECT winRect = m_window.WindowRect();
    RECT shapeScreen{};
    shapeScreen.left = winRect.left + static_cast<LONG>(std::floor(curBounds.left * scale));
    shapeScreen.top = winRect.top;
    shapeScreen.right = winRect.left + static_cast<LONG>(std::ceil(curBounds.right * scale));
    shapeScreen.bottom = winRect.top + static_cast<LONG>(std::ceil(curBounds.bottom * scale));
    m_currentShapeScreenRect = shapeScreen;
    m_zorder.SetShapeScreenRect(shapeScreen);
    m_window.UpdateActiveNotchScreenRect(shapeScreen);
    SyncDropHelperGeometry();
}

void App::HandleInboundDragEnter() {
    if (m_zorder.IsHiddenForFullscreen()) return;
    m_oleDragActive = true;
    if (m_edgeDocked) SetEdgeDocked(false, false);
    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerCollapseDelay);
        KillTimer(m_window.Hwnd(), kTimerMaxAutoDock);
    }
    m_activePage = 3;
    m_animator.SetPage(3, m_metrics);
    if (!m_opts.forcedState.has_value() && m_state != NotchState::Expanded) {
        TransitionTo(NotchState::Expanded);
    }
    m_animator.SetDropHighlight(true, false);
    m_dirty = true;
}

void App::LaunchDropHelperViaDesktopShell() {
    if (!m_useDropBridge || !m_window.Hwnd()) {
        return;
    }
    if (m_dropHelperHwnd && IsWindow(m_dropHelperHwnd)) {
        return;
    }
    wchar_t selfPathBuf[MAX_PATH]{};
    const DWORD selfLen = GetModuleFileNameW(nullptr, selfPathBuf, MAX_PATH);
    if (selfLen == 0 || selfLen >= MAX_PATH) {
        return;
    }
    std::wstring selfPath(selfPathBuf, selfLen);
    const size_t slashPos = selfPath.find_last_of(L"\\/");
    const std::wstring exeDir = (slashPos != std::wstring::npos) ? selfPath.substr(0, slashPos) : std::wstring();
    const std::wstring helperPath = exeDir + L"\\WacoveDropHelper.exe";
    if (GetFileAttributesW(helperPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log::Warn(L"DropBridge helper not found at '%s'", helperPath.c_str());
        return;
    }

    wchar_t argsBuf[128]{};
    _snwprintf_s(
        argsBuf, _TRUNCATE,
        L"--parent-pid %lu --notch-hwnd 0x%llX",
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(m_window.Hwnd()))
    );

    bool launched = false;
    Microsoft::WRL::ComPtr<IShellWindows> shellWindows;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&shellWindows))) && shellWindows) {
        VARIANT vEmpty{};
        VariantInit(&vEmpty);
        LONG hwndLong = 0;
        Microsoft::WRL::ComPtr<IDispatch> dispWin;
        if (SUCCEEDED(shellWindows->FindWindowSW(&vEmpty, &vEmpty, SWC_DESKTOP, &hwndLong, SWFO_NEEDDISPATCH, &dispWin)) && dispWin) {
            Microsoft::WRL::ComPtr<IServiceProvider> serviceProvider;
            if (SUCCEEDED(dispWin.As(&serviceProvider)) && serviceProvider) {
                Microsoft::WRL::ComPtr<IShellBrowser> shellBrowser;
                if (SUCCEEDED(serviceProvider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shellBrowser))) && shellBrowser) {
                    Microsoft::WRL::ComPtr<IShellView> shellView;
                    if (SUCCEEDED(shellBrowser->QueryActiveShellView(&shellView)) && shellView) {
                        Microsoft::WRL::ComPtr<IDispatch> dispBg;
                        if (SUCCEEDED(shellView->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&dispBg))) && dispBg) {
                            Microsoft::WRL::ComPtr<IShellFolderViewDual> folderView;
                            if (SUCCEEDED(dispBg.As(&folderView)) && folderView) {
                                Microsoft::WRL::ComPtr<IDispatch> dispApp;
                                if (SUCCEEDED(folderView->get_Application(&dispApp)) && dispApp) {
                                    Microsoft::WRL::ComPtr<IShellDispatch2> shellDispatch;
                                    if (SUCCEEDED(dispApp.As(&shellDispatch)) && shellDispatch) {
                                        BSTR bstrFile = SysAllocString(helperPath.c_str());
                                        VARIANT vArgs{};
                                        VARIANT vDir{};
                                        VARIANT vOp{};
                                        VARIANT vShow{};
                                        VariantInit(&vArgs);
                                        VariantInit(&vDir);
                                        VariantInit(&vOp);
                                        VariantInit(&vShow);
                                        vArgs.vt = VT_BSTR;
                                        vArgs.bstrVal = SysAllocString(argsBuf);
                                        vDir.vt = VT_BSTR;
                                        vDir.bstrVal = SysAllocString(exeDir.c_str());
                                        vOp.vt = VT_BSTR;
                                        vOp.bstrVal = SysAllocString(L"open");
                                        vShow.vt = VT_I4;
                                        vShow.lVal = SW_SHOWNORMAL;

                                        if (bstrFile && vArgs.bstrVal && vDir.bstrVal && vOp.bstrVal) {
                                            if (SUCCEEDED(shellDispatch->ShellExecute(bstrFile, vArgs, vDir, vOp, vShow))) {
                                                launched = true;
                                            }
                                        }
                                        if (bstrFile) SysFreeString(bstrFile);
                                        VariantClear(&vArgs);
                                        VariantClear(&vDir);
                                        VariantClear(&vOp);
                                        VariantClear(&vShow);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        VariantClear(&vEmpty);
    }

    if (!launched) {
        BOOL isElevated = FALSE;
        HANDLE hToken = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken) && hToken) {
            TOKEN_ELEVATION elev{};
            DWORD retLen = 0;
            if (GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &retLen)) {
                isElevated = (elev.TokenIsElevated != 0);
            }
            CloseHandle(hToken);
        }
        if (!isElevated && GetProcessIntegrityRid(GetCurrentProcess()) <= SECURITY_MANDATORY_MEDIUM_RID) {
            HINSTANCE res = ShellExecuteW(
                nullptr, L"open", helperPath.c_str(), argsBuf,
                exeDir.empty() ? nullptr : exeDir.c_str(), SW_SHOWNORMAL
            );
            launched = (reinterpret_cast<INT_PTR>(res) > 32);
        }
    }

    if (!launched) {
        Log::Warn(L"DropBridge: desktop shell launch failed for '%s'", helperPath.c_str());
    }
}

void App::SetExternalDragPassThrough(bool enabled, int droppedCount) {
    HWND hwnd = m_window.Hwnd();
    if (enabled) {
        if (!hwnd || m_zorder.IsHiddenForFullscreen()) {
            return;
        }
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_TRANSPARENT) == 0) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
        }
        m_externalDragPassThrough = true;
        m_externalDragIdleTicks = 0;
        SetTimer(hwnd, kTimerExternalDragSafety, 60, nullptr);
    } else {
        if (hwnd) {
            KillTimer(hwnd, kTimerExternalDragSafety);
        }
        if (!m_externalDragPassThrough) {
            return;
        }
        m_externalDragPassThrough = false;
        m_externalDragIdleTicks = 0;
        if (hwnd && !m_zorder.IsHiddenForFullscreen()) {
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if ((ex & WS_EX_TRANSPARENT) != 0) {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
            }
        }
        POINT pt{};
        if (GetCursorPos(&pt) && PtInRect(&m_currentShapeScreenRect, pt)) {
            m_isMouseInside = true;
            m_window.EnsureMouseLeaveTracking();
        } else {
            m_isMouseInside = false;
            if (m_state == NotchState::Expanded && !m_editingReminder &&
                !m_opts.forcedState.has_value() && hwnd) {
                SetTimer(
                    hwnd, kTimerCollapseDelay,
                    droppedCount > 0 ? 1500u : static_cast<UINT>(m_config.collapseDelayMs),
                    nullptr
                );
            }
        }
    }
}

void App::SyncDropHelperGeometry() {
    if (!m_useDropBridge || !m_dropHelperHwnd || !IsWindow(m_dropHelperHwnd) || m_wmDropBridge == 0) {
        return;
    }
    const int allowed = m_zorder.IsHiddenForFullscreen() ? 0 : 1;
    if (allowed != m_lastSentAllowed) {
        m_lastSentAllowed = allowed;
        PostMessageW(m_dropHelperHwnd, m_wmDropBridge, kBridgeSetAllowed, static_cast<LPARAM>(allowed));
    }

    const float scale = m_window.Scale();
    const RECT winRect = m_window.WindowRect();
    const LONG winCx = (winRect.left + winRect.right) / 2;

    RECT triggerRect{};
    if (m_state == NotchState::Expanded) {
        triggerRect = m_currentShapeScreenRect;
    } else if (m_edgeDocked) {
        const LONG shapeW = m_currentShapeScreenRect.right - m_currentShapeScreenRect.left;
        const LONG trigW = std::max<LONG>(static_cast<LONG>(std::lround(180.0f * scale)), shapeW);
        const LONG trigH = static_cast<LONG>(std::lround(28.0f * scale));
        triggerRect = RECT{ winCx - trigW / 2, winRect.top, winCx + trigW / 2, winRect.top + trigH };
    } else {
        const LONG padX = static_cast<LONG>(std::lround(8.0f * scale));
        const LONG padB = static_cast<LONG>(std::lround(6.0f * scale));
        triggerRect = RECT{
            m_currentShapeScreenRect.left - padX,
            winRect.top,
            m_currentShapeScreenRect.right + padX,
            m_currentShapeScreenRect.bottom + padB
        };
    }

    const LONG expW = static_cast<LONG>(std::lround(m_metrics.ExpandedWidthForPage(3) * scale));
    const LONG expH = static_cast<LONG>(std::lround((m_metrics.expandedHeight + 6.0f) * scale));
    const RECT expandedRect{ winCx - expW / 2, winRect.top, winCx - expW / 2 + expW, winRect.top + expH };

    if (triggerRect.left != m_lastSentTriggerRect.left || triggerRect.top != m_lastSentTriggerRect.top) {
        PostMessageW(m_dropHelperHwnd, m_wmDropBridge, kBridgeSetTriggerPos, MAKELPARAM(triggerRect.left, triggerRect.top));
    }
    const LONG tw = std::max<LONG>(1, triggerRect.right - triggerRect.left);
    const LONG th = std::max<LONG>(1, triggerRect.bottom - triggerRect.top);
    const LONG oldTw = m_lastSentTriggerRect.right - m_lastSentTriggerRect.left;
    const LONG oldTh = m_lastSentTriggerRect.bottom - m_lastSentTriggerRect.top;
    if (tw != oldTw || th != oldTh) {
        PostMessageW(m_dropHelperHwnd, m_wmDropBridge, kBridgeSetTriggerSize, MAKELPARAM(tw, th));
    }
    m_lastSentTriggerRect = RECT{ triggerRect.left, triggerRect.top, triggerRect.left + tw, triggerRect.top + th };

    if (expandedRect.left != m_lastSentExpandedRect.left || expandedRect.top != m_lastSentExpandedRect.top) {
        PostMessageW(m_dropHelperHwnd, m_wmDropBridge, kBridgeSetExpandedPos, MAKELPARAM(expandedRect.left, expandedRect.top));
    }
    const LONG ew = std::max<LONG>(1, expandedRect.right - expandedRect.left);
    const LONG eh = std::max<LONG>(1, expandedRect.bottom - expandedRect.top);
    const LONG oldEw = m_lastSentExpandedRect.right - m_lastSentExpandedRect.left;
    const LONG oldEh = m_lastSentExpandedRect.bottom - m_lastSentExpandedRect.top;
    if (ew != oldEw || eh != oldEh) {
        PostMessageW(m_dropHelperHwnd, m_wmDropBridge, kBridgeSetExpandedSize, MAKELPARAM(ew, eh));
    }
    m_lastSentExpandedRect = RECT{ expandedRect.left, expandedRect.top, expandedRect.left + ew, expandedRect.top + eh };
}

void App::OnDropBridgeMessage(WPARAM wp, LPARAM lp) {
    switch (wp) {
    case kBridgeHello: {
        m_dropHelperHwnd = reinterpret_cast<HWND>(lp);
        m_dropBridgeLaunchRetries = 0;
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerDropBridgeRetry);
        }
        m_lastSentAllowed = -1;
        m_lastSentTriggerRect = RECT{};
        m_lastSentExpandedRect = RECT{};
        DWORD pid = 0;
        GetWindowThreadProcessId(m_dropHelperHwnd, &pid);
        DWORD il = 0;
        if (HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
            il = GetProcessIntegrityRid(hProc);
            CloseHandle(hProc);
        }
        Log::Info(L"DropBridge connected: hwnd=0x%p pid=%lu il=0x%04lX",
                  m_dropHelperHwnd, static_cast<unsigned long>(pid), static_cast<unsigned long>(il));
        SyncDropHelperGeometry();
        break;
    }

    case kBridgeExternalDragBegin:
        if (!m_zorder.IsHiddenForFullscreen() && !m_drawerService.IsSelfDragActive()) {
            SetExternalDragPassThrough(true);
        }
        break;

    case kBridgeDragEnter:
        HandleInboundDragEnter();
        break;

    case kBridgeDragOver:
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerCollapseDelay);
        }
        break;

    case kBridgeDragLeave:
        m_oleDragActive = false;
        m_animator.SetDropHighlight(false, false);
        m_dirty = true;
        if (!m_isMouseInside && !m_opts.forcedState.has_value() &&
            m_state == NotchState::Expanded && !m_editingReminder && m_window.Hwnd()) {
            SetTimer(m_window.Hwnd(), kTimerCollapseDelay, static_cast<UINT>(m_config.collapseDelayMs), nullptr);
        }
        break;

    case kBridgeDropCompleted: {
        const int added = static_cast<int>(lp);
        Log::Info(L"DropBridge: drop completed (added=%d)", added);
        m_oleDragActive = false;
        m_animator.SetDropHighlight(false, false);
        if (added > 0) {
            m_drawerService.RefreshDirectories();
            RefreshDrawerState();
            m_animator.TriggerDrawerDropPulse();
        }
        SetExternalDragPassThrough(false, added);
        m_dirty = true;
        break;
    }

    case kBridgeExternalDragEnd:
        if (m_oleDragActive) {
            m_oleDragActive = false;
            m_animator.SetDropHighlight(false, false);
            m_dirty = true;
        }
        SetExternalDragPassThrough(false, 0);
        break;

    default:
        break;
    }
}

void App::ApplyFullscreenState(bool fullscreen) {
    HWND hwnd = m_window.Hwnd();
    if (fullscreen) {
        if (m_editingReminder) {
            EndReminderEdit(false);
        }
        CloseReminderInfo(true);
        CloseScheduleExpand(true);
        m_externalDragPassThrough = false;
        m_externalDragIdleTicks = 0;
        if (hwnd) {
            KillTimer(hwnd, kTimerHoverDwell);
            KillTimer(hwnd, kTimerCollapseDelay);
            KillTimer(hwnd, kTimerHudDismiss);
            KillTimer(hwnd, kTimerNotifDismiss);
            KillTimer(hwnd, kTimerExternalDragSafety);
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if ((ex & WS_EX_TRANSPARENT) == 0) {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
            }
        }
        if (m_hudDragging) {
            m_hudDragging = false;
            ReleaseCapture();
        }
        m_hudActive = false;
        m_notifActive = false;
        if (m_transient != TransientMode::None) {
            m_transient = TransientMode::None;
            m_animator.SetTransientMode(m_metrics, TransientMode::None);
        }
        m_isMouseInside = false;
        if (!m_opts.forcedState.has_value() && m_state != NotchState::Collapsed) {
            m_state = NotchState::Collapsed;
            m_hoveredHit = HitId::None;
            m_pressedHit = HitId::None;
            m_animator.SetBatteryRingHovered(-1);
            for (int i = 0; i < 3; ++i) {
                m_animator.SetButtonHovered(i, false);
                m_animator.SetButtonPressed(i, false, false);
            }
            m_animator.SetState(m_metrics, m_state, HasCollapsedActivity());
        }
        m_animator.SetFullscreenHidden(true);
        SyncTimerVisualFlags();
        SyncDropHelperGeometry();
        UpdateDynamicTimers();
        m_dirty = true;
    } else {
        if (hwnd) {
            if (!m_externalDragPassThrough) {
                LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                if ((ex & WS_EX_TRANSPARENT) != 0) {
                    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
                }
            }
            if (m_windowHiddenForFullscreen || !IsWindowVisible(hwnd)) {
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                m_windowHiddenForFullscreen = false;
            }
        }
        m_zorder.ForceRaise(L"exit-fullscreen");
        m_animator.SetFullscreenHidden(false);
        if (m_config.maximizedHideMode == 2 && m_zorder.HasMaximizedWindow()) {
            SetEdgeDocked(true, true);
        } else {
            SetEdgeDocked(false, true);
            EvaluateMaximizedDockState(true);
        }
        if (m_timerFinishedActive) {
            UpdateTransientMode();
        }
        SyncTimerVisualFlags();
        m_snapNextLyricScroll = true;
        SyncDropHelperGeometry();
        UpdateDynamicTimers();
        m_dirty = true;
    }
}

void App::Frame() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const float rawDt = static_cast<float>(now.QuadPart - m_lastFrameQpc) / static_cast<float>(m_qpcFreq);
    m_lastFrameQpc = now.QuadPart;
    // Prevent a 33ms jump on the very first frame after waking up from idle sleep
    const float dt = (rawDt > 0.05f) ? (1.0f / 120.0f) : std::clamp(rawDt, 0.0f, 1.0f / 30.0f);

    if (m_settingsWindow.NeedsFrame()) {
        m_settingsWindow.Frame(dt);
    }

    if (m_windowHiddenForFullscreen) {
        m_wasAnimating = false;
        m_dirty = false;
        return;
    }
    if (!m_dirty && !m_animator.IsAnimating() && !m_drawerHoverAnimating && !m_lyricsRenderer.HasActiveFocusTransition()) {
        return;
    }

    UpdateLyricsTimeline(dt, m_snapNextLyricScroll, false);
    m_snapNextLyricScroll = false;

    if (m_animator.IsAnimating()) {
        m_animator.Step(dt);
    }

    // Second-order spring animations for File Drawer 3D cards & stacked Clipboard bubbles on Page 3
    m_drawerHoverAnimating = false;
    const uint64_t hoveredDrawerFileId =
        (m_state == NotchState::Expanded && m_activePage == 3 &&
         (m_hoveredHit == HitId::DrawerFileCard || m_hoveredHit == HitId::DrawerRemoveFile) &&
         m_hoveredHitPayload >= 0 && m_hoveredHitPayload < static_cast<int>(m_drawer.files.size()))
            ? m_drawer.files[static_cast<size_t>(m_hoveredHitPayload)].id
            : 0;
    for (const auto& f : m_drawer.files) {
        const bool wantHover = (f.id == hoveredDrawerFileId);
        auto& anim = m_drawerCardAnims[f.id];
        if (anim.hover.startSpan <= 0.0f && anim.hover.epsilon != 0.002f) {
            anim.hover.epsilon = 0.002f;
            anim.hover.Snap(0.0f);
        }
        if (wantHover != anim.targetHovered) {
            anim.targetHovered = wantHover;
            anim.hover.SetTarget(wantHover ? 1.0f : 0.0f, wantHover ? 0.27f : 0.31f, wantHover ? 0.62f : 0.78f);
        }
        anim.hover.Step(dt);
        if (!anim.hover.IsSettled()) {
            m_drawerHoverAnimating = true;
        }
    }

    uint64_t hoveredClipKey = 0;
    if (m_state == NotchState::Expanded && m_activePage == 3) {
        if ((m_hoveredHit == HitId::ClipboardLiveCard || m_hoveredHit == HitId::ClipboardLivePin) &&
            m_hoveredHitPayload >= 0 && m_hoveredHitPayload < static_cast<int>(m_drawer.historyClips.size())) {
            hoveredClipKey = m_drawer.historyClips[static_cast<size_t>(m_hoveredHitPayload)].contentKey;
        } else if ((m_hoveredHit == HitId::ClipboardPinnedCard || m_hoveredHit == HitId::ClipboardPinnedUnpin) &&
                   m_hoveredHitPayload >= 0 && m_hoveredHitPayload < static_cast<int>(m_drawer.pinnedClips.size())) {
            hoveredClipKey = m_drawer.pinnedClips[static_cast<size_t>(m_hoveredHitPayload)].contentKey;
        }
    }
    auto stepClipAnim = [&](uint64_t key, bool isPinned) {
        if (key == 0) return;
        const bool wantHover = (key == hoveredClipKey);
        auto& anim = m_clipCardAnims[key];
        if (!anim.initialized) {
            anim.initialized = true;
            anim.lastPinned = isPinned;
            anim.targetHovered = wantHover;
            anim.pinMix.epsilon = 0.002f;
            anim.pinMix.Snap(isPinned ? 1.0f : 0.0f);
            anim.settleY.epsilon = 0.01f;
            anim.settleY.Snap(isPinned ? 0.0f : -1.0f);
            anim.pinBtnScale.epsilon = 0.002f;
            anim.pinBtnScale.Snap(1.0f);
            anim.hover.epsilon = 0.002f;
            anim.hover.Snap(wantHover ? 1.0f : 0.0f);
            anim.offsetY.epsilon = 0.25f;
            anim.offsetY.tailCushion = 0.35f;
            anim.offsetY.Snap(0.0f);
            anim.floatLift.epsilon = 0.004f;
            anim.floatLift.Snap(0.0f);
        }
        if (isPinned != anim.lastPinned) {
            anim.lastPinned = isPinned;
            // Exact SettingsWindow thumbtack spring + circular elastic impulse
            anim.pinMix.SetTarget(isPinned ? 1.0f : 0.0f, 0.28f, 0.62f);
            anim.pinBtnScale.SetTarget(1.0f, 0.26f, isPinned ? 0.52f : 0.58f);
            anim.pinBtnScale.velocity += isPinned ? 2.6f : -1.8f;
            if (isPinned) {
                anim.settleY.SetTarget(0.0f, 0.28f, 0.58f);
                anim.settleY.velocity += 22.0f;
                if (anim.hasLastContentY) {
                    anim.pendingPinFlight = true;
                    anim.pinLiftLowering = false;
                    anim.pinLiftTimer = 0.0f;
                    anim.floatLift.Snap(0.18f);
                    anim.floatLift.SetTarget(1.0f, 0.16f, 0.72f);
                    // Scroll back to top smoothly so the user sees the pinned card land in 已固定
                    m_clipboardScrollTarget = 0.0f;
                    m_animator.SetClipboardScrollY(0.0f, false);
                }
            } else {
                anim.settleY.SetTarget(-1.0f, 0.32f, 0.72f);
                anim.settleY.velocity -= 9.0f;
                if (anim.hasLastContentY) {
                    anim.pendingPinFlight = true;
                    anim.pinLiftLowering = true;
                    anim.floatLift.SetTarget(0.0f, 0.20f, 0.80f);
                }
            }
        }
        if (!anim.pinLiftLowering && anim.floatLift.target > 0.5f) {
            anim.pinLiftTimer += dt;
            if (anim.pinLiftTimer >= 0.20f) {
                anim.pinLiftLowering = true;
                anim.floatLift.SetTarget(0.0f, 0.30f, 0.72f);
            }
            m_drawerHoverAnimating = true;
        }
        if (wantHover != anim.targetHovered) {
            anim.targetHovered = wantHover;
            anim.hover.SetTarget(wantHover ? 1.0f : 0.0f, wantHover ? 0.23f : 0.26f, wantHover ? 0.74f : 0.82f);
        }
        anim.pinMix.Step(dt);
        anim.settleY.Step(dt);
        anim.pinBtnScale.Step(dt);
        anim.hover.Step(dt);
        anim.offsetY.Step(dt);
        anim.floatLift.Step(dt);
        if (!anim.pinMix.IsSettled() || !anim.settleY.IsSettled() ||
            !anim.pinBtnScale.IsSettled() || !anim.hover.IsSettled() ||
            !anim.offsetY.IsSettled() || !anim.floatLift.IsSettled() ||
            anim.pendingPinFlight) {
            m_drawerHoverAnimating = true;
        }
    };
    for (const auto& h : m_drawer.historyClips) {
        if (h.kind == ClipContentKind::None || h.contentKey == 0) continue;
        bool isAlreadyPinned = false;
        for (const auto& p : m_drawer.pinnedClips) {
            if (p.kind == h.kind && p.contentKey == h.contentKey &&
                (h.kind != ClipContentKind::Text || p.text == h.text)) {
                isAlreadyPinned = true;
                break;
            }
        }
        if (!isAlreadyPinned) {
            stepClipAnim(h.contentKey, false);
        }
    }
    for (const auto& p : m_drawer.pinnedClips) {
        stepClipAnim(p.contentKey, true);
    }

    // Once collapsed fade-out completes, silently reset active page back to Page 0 (Media)
    if (m_state != NotchState::Expanded && !m_opts.forcedState.has_value() &&
        m_animator.ContentAlpha() <= 0.005f &&
        (m_activePage != 0 || m_selectedCalendarDay != 0 || !m_expandedScheduleIso.empty())) {
        CloseReminderInfo(true);
        CloseScheduleExpand(true);
        m_selectedCalendarDay = 0;
        m_activePage = 0;
        m_animator.SnapPage(0, m_metrics);
    }

    const bool nowAnimating = m_animator.IsAnimating();
    const bool justSettled = (m_wasAnimating && !nowAnimating);
    if (nowAnimating || m_wasAnimating || m_dirty) {
        UpdateGuardRect();
    }
    m_wasAnimating = nowAnimating;

    if (!m_renderer.BeginFrame()) {
        m_dirty = false;
        return;
    }

    EnsureCoverBitmap();
    EnsureNotifIconBitmap();

    auto* dc = m_renderer.DC();
    const float centerX = m_renderer.DipWidth() * 0.5f;
    const NotchGeometryParams rawShape = m_animator.CurrentShape(centerX);
    const float vis = m_animator.Visibility();
    const float rawDock = m_animator.RawDockedMix();
    const float dock = std::clamp(rawDock, 0.0f, 1.0f);
    const NotchGeometryParams shape = ComputeEffectiveShape(centerX);

    auto shapeGeo = CreateNotchGeometry(m_renderer.D2DFactory(), shape);

    const float surfaceAlpha = (vis < 0.07f) ? (vis / 0.07f) : 1.0f;
    const float fadeT = std::clamp((dock - 0.04f) / 0.42f, 0.0f, 1.0f);
    const float innerDockFade = 1.0f - fadeT * fadeT * (3.0f - 2.0f * fadeT);
    const float innerVisFade = std::clamp((vis - 0.24f) / 0.76f, 0.0f, 1.0f) * innerDockFade;
    const float retractOffsetY = -(1.0f - vis) * (rawShape.height * 0.48f) - rawDock * (rawShape.height * 0.52f);
    const float dockScaleX = 1.0f - 0.34f * dock;
    const float dockScaleY = 1.0f - 0.22f * dock;
    const bool hasInnerTransform = (std::fabs(retractOffsetY) > 0.04f || std::fabs(dockScaleX - 1.0f) > 0.002f);
    const D2D1_MATRIX_3X2_F innerTransform =
        D2D1::Matrix3x2F::Scale(dockScaleX, dockScaleY, D2D1::Point2F(centerX, 0.0f)) *
        D2D1::Matrix3x2F::Translation(0.0f, retractOffsetY);

    const float contentAlpha = m_animator.ContentAlpha() * innerVisFade;
    const float activityAlpha = m_animator.ActivityAlpha() * innerVisFade;
    const float idleClockAlpha = m_animator.IdleClockAlpha() * innerVisFade;
    const float hudAlpha = m_animator.HudAlpha() * innerVisFade;
    const float notifAlpha = m_animator.NotifAlpha() * innerVisFade;
    const float timerAlertAlpha = m_animator.TimerAlertAlpha() * innerVisFade;
    const float pageFactor = std::clamp(1.0f - std::fabs(m_animator.PageOffset()), 0.0f, 1.0f);
    const float mediaGlow = m_animator.ContentAlpha() * pageFactor;
    const float notifGlow = m_animator.NotifAlpha() * 0.78f;
    float glowAlpha = std::max(mediaGlow, notifGlow) * m_animator.Glow() * vis;
    if (shape.crestMix > 0.04f && m_config.coverGlow && m_media.hasSession && m_media.hasAccent) {
        const float dropGlow = shape.crestMix * m_animator.Glow() * vis;
        glowAlpha = std::max(glowAlpha, dropGlow);
    }

    auto bgBrush = m_renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, surfaceAlpha));
    DrawNotchBackground(dc, shapeGeo.Get(), shape, m_animator.GlowColor(), glowAlpha, surfaceAlpha, bgBrush.Get());

    // Ultra-thin 1/255-alpha top-bezel hit strip while docked so Edge tabs remain 100% clickable below the strip
    if (dock > 0.82f && vis > 0.9f) {
        const int sens = EffectiveEdgeSensitivity();
        const D2D1_RECT_F trigRc = D2D1::RectF(
            centerX - kEdgeTrigW[sens] * 0.5f,
            0.0f,
            centerX + kEdgeTrigW[sens] * 0.5f,
            kEdgeTrigH[sens]
        );
        dc->FillRectangle(trigRc, m_renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f / 255.0f)).Get());
    }

    m_hitTargets.clear();

    UiRenderState ui{};
    ui.metrics = &m_metrics;
    ui.media = &m_media;
    ui.coverBitmap = m_coverBitmap.Get();
    ui.activePage = m_activePage;
    ui.pageOffset = m_animator.PageOffset();
    ui.hoveredHit = m_hoveredHit;
    ui.hoveredHitPayload = m_hoveredHitPayload;
    ui.pressedHit = m_pressedHit;
    for (int i = 0; i < 3; ++i) {
        ui.btnScale[i] = m_animator.ButtonScale(i);
        ui.btnOffsetX[i] = m_animator.ButtonOffsetX(i);
    }
    ui.playMorph = m_animator.PlayMorph();
    ui.mediaLayoutMorph = m_animator.MediaLayoutMorph();
    ui.audioPickerMix = m_animator.AudioPickerMix();
    ui.audioPickerScrollY = m_animator.AudioPickerScrollY();
    ui.airPlayBtnScale = m_animator.AirPlayBtnScale();
    ui.audioDevices = &m_audioDevices;
    ui.hoveredAudioDeviceIndex = (m_hoveredHit == HitId::AudioDeviceItem) ? m_hoveredHitPayload : -1;
    ui.batteryDevices = &m_batteryDevices;
    ui.hoveredBatteryIndex = (m_hoveredHit == HitId::BatteryRingItem) ? m_hoveredHitPayload : -1;
    for (int i = 0; i < 4; ++i) {
        ui.batteryHoverMix[i] = m_animator.BatteryHoverMix(i);
    }

    ui.lyrics = &m_lyrics;
    ui.weather = &m_weather;
    ui.lyricsRenderer = &m_lyricsRenderer;
    ui.playbackPosMs = ComputeExtrapolatedPositionMs(m_media);
    ui.activeLyricIndex = m_activeLyricIndex;
    ui.lyricScrollY = m_animator.LyricScrollY();
    ui.collapsedLineSlide = m_animator.CollapsedLineSlide();
    ui.collapsedPrevText = m_collapsedPrevText;
    ui.collapsedCurrText = m_collapsedCurrText;
    if (m_lyrics.status == LyricsStatus::Ready && m_lyrics.lines &&
        m_activeLyricIndex >= 0 && m_activeLyricIndex < static_cast<int>(m_lyrics.lines->size())) {
        ui.collapsedActiveLine = &(*m_lyrics.lines)[static_cast<size_t>(m_activeLyricIndex)];
    }

    ui.caretVisible = m_caretVisible;
    ui.activeReminders = &m_activeReminders;
    ui.scheduledReminders = m_config.showCalendarSchedule ? &m_scheduledReminders : nullptr;
    ui.activeReminderCount = m_activeReminderCount;
    ui.remindersScrollY = m_animator.RemindersScrollY();
    ui.hoveredReminderIndex =
        (m_hoveredHit == HitId::ReminderCheck || m_hoveredHit == HitId::ReminderInfo)
            ? m_hoveredHitPayload
            : -1;
    ui.editingReminder = m_editingReminder;
    ui.reminderEditText = m_reminderEditBuf;
    ui.reminderImeComp = m_reminderImeComp;
    ui.frameTickMs = GetTickCount64();
    if (m_infoReminderId == 0 && m_animator.ReminderInfoMix() <= 0.004f) {
        m_lastInfoReminderId = 0;
    }
    ui.infoReminderId = (m_infoReminderId != 0) ? m_infoReminderId : m_lastInfoReminderId;
    ui.reminderInfoMix = m_animator.ReminderInfoMix();
    ui.selectedCalendarDay = m_selectedCalendarDay;
    ui.hoveredCalendarDay = (m_hoveredHit == HitId::CalendarDay) ? m_hoveredHitPayload : 0;
    if (m_expandedScheduleIso.empty() && m_animator.ScheduleExpandMix() <= 0.003f) {
        m_lastExpandedScheduleIso.clear();
    }
    ui.expandedScheduleIso = !m_expandedScheduleIso.empty() ? m_expandedScheduleIso : m_lastExpandedScheduleIso;
    ui.scheduleExpandMix = m_animator.ScheduleExpandMix();
    ui.scheduleScrollY = m_animator.ScheduleScrollY();
    ui.showTranslation = m_config.showTranslation;

    ui.hudKind = m_hud.kind;
    ui.hudValue = m_animator.HudValue();
    ui.hudMuteMix = m_animator.HudMuteMix();
    ui.hudIconShake = m_animator.HudIconShake();
    ui.hudIconScale = m_animator.HudIconScale();
    ui.hudTrackH = m_animator.HudTrackH();
    ui.hudEdgeBounce = m_animator.HudEdgeBounce();
    ui.notification = m_activeNotif.seq > 0 ? &m_activeNotif : nullptr;
    ui.notifIconBitmap = m_notifIconBitmap.Get();
    ui.notifPop = m_animator.NotifPop();
    ui.notifBurstCount = m_notifBurstCount;
    ui.notifHovered = (m_isMouseInside && m_transient == TransientMode::Notification && m_state != NotchState::Expanded);
    ui.notifHoverSec = ui.notifHovered
        ? (static_cast<float>(GetTickCount64() - m_notifHoverStartMs) / 1000.0f)
        : 0.0f;
    ui.drawer = &m_drawer;
    ui.resolveDrawerBitmap = [this](uint64_t key, const uint8_t* px, uint32_t w, uint32_t h) {
        return ResolveDrawerBitmap(key, px, w, h);
    };
    ui.getDrawerCardHover = [this](uint64_t id) {
        return GetDrawerCardHover(id);
    };
    ui.onClipCardLayout = [this](uint64_t contentKey, float contentY) {
        if (contentKey == 0) return;
        auto& anim = m_clipCardAnims[contentKey];
        if (anim.pendingPinFlight && anim.hasLastContentY) {
            const float deltaY = std::clamp(anim.lastContentY - contentY, -400.0f, 400.0f);
            if (std::fabs(deltaY) > 1.0f) {
                anim.offsetY.Snap(deltaY);
                anim.offsetY.SetTarget(0.0f, anim.pinLiftLowering ? 0.34f : 0.44f, anim.pinLiftLowering ? 0.82f : 0.76f);
                m_drawerHoverAnimating = true;
                m_dirty = true;
            }
            anim.pendingPinFlight = false;
        }
        anim.lastContentY = contentY;
        anim.hasLastContentY = true;
    };
    ui.getClipCardAnim = [this](uint64_t contentKey, bool isPinned) {
        return GetClipCardAnim(contentKey, isPinned);
    };
    ui.dropHighlightMix = m_animator.DropHighlightMix();
    ui.drawerDropPulse = m_animator.DrawerDropPulse();
    ui.drawerScrollX = m_animator.DrawerScrollX();
    ui.clipboardScrollY = m_animator.ClipboardScrollY();
    ui.clipboardSyncEnabled = m_config.enableClipboardSync;
    ui.drawerConfirmClearArmed = m_drawerConfirmClearArmed;
    ui.clipConfirmClearArmed = m_clipConfirmClearArmed;
    ui.copiedClipFeedbackId = m_copiedClipFeedbackId;

    const uint64_t timerNowMs = ui.frameTickMs;
    ui.timerState = m_timerService.State();
    ui.timerRemainingMs = m_timerService.GetRemainingMs(timerNowMs);
    ui.timerSetupTotalMs = m_timerService.SetupTotalMs();
    ui.timerRemainingFrac = m_timerService.GetRemainingFraction(timerNowMs);
    for (int c = 0; c < 3; ++c) {
        ui.timerWheelPos[c] = m_animator.TimerWheelPos(c);
    }
    ui.showIdleClock = m_config.showIdleClock;
    ui.timerOrbHover = m_animator.TimerOrbHover();

    const D2D1_RECT_F shapeBodyRect = D2D1::RectF(
        rawShape.centerX - rawShape.width * 0.5f,
        0.0f,
        rawShape.centerX + rawShape.width * 0.5f,
        rawShape.height
    );

    // Draw idle collapsed iOS clock (when no media or drawer activity is active)
    if (idleClockAlpha > 0.005f && shapeGeo) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            D2D1::InfiniteRect(),
            shapeGeo.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(),
            1.0f,
            nullptr,
            D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
        if (hasInnerTransform) {
            dc->SetTransform(innerTransform);
        }
        DrawCollapsedIdleClock(m_renderer, shapeBodyRect, ui, idleClockAlpha, m_hitTargets);
        if (hasInnerTransform) {
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
        dc->PopLayer();
    }

    // Draw collapsed activity
    if (activityAlpha > 0.005f && shapeGeo) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            D2D1::InfiniteRect(),
            shapeGeo.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(),
            1.0f,
            nullptr,
            D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
        if (hasInnerTransform) {
            dc->SetTransform(innerTransform);
        }
        DrawCollapsedActivity(m_renderer, shapeBodyRect, ui, activityAlpha);
        if (hasInnerTransform) {
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
        dc->PopLayer();
    }

    // Draw transient Notification banner (Priority 2)
    if (notifAlpha > 0.005f && shapeGeo) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            D2D1::InfiniteRect(),
            shapeGeo.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(),
            1.0f,
            nullptr,
            D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
        if (hasInnerTransform) {
            dc->SetTransform(innerTransform);
        }
        bool bodyOverflows = false;
        DrawNotificationBanner(m_renderer, shapeBodyRect, ui, notifAlpha, m_hitTargets, bodyOverflows);
        if (bodyOverflows != m_notifBodyOverflows) {
            m_notifBodyOverflows = bodyOverflows;
            UpdateDynamicTimers();
        }
        if (hasInnerTransform) {
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
        dc->PopLayer();
    }

    // Draw transient Volume / Brightness HUD pill (Priority 1)
    if (hudAlpha > 0.005f && shapeGeo) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            D2D1::InfiniteRect(),
            shapeGeo.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(),
            1.0f,
            nullptr,
            D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
        if (hasInnerTransform) {
            dc->SetTransform(innerTransform);
        }
        DrawHudOverlay(m_renderer, shapeBodyRect, ui, hudAlpha, m_hitTargets, m_hudSliderTrackRect);
        if (hasInnerTransform) {
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
        dc->PopLayer();
    }

    // Draw Timer-finished alert banner (Priority 0)
    if (timerAlertAlpha > 0.005f && shapeGeo) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            D2D1::InfiniteRect(),
            shapeGeo.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(),
            1.0f,
            nullptr,
            D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
        if (hasInnerTransform) {
            dc->SetTransform(innerTransform);
        }
        DrawTimerAlertBanner(m_renderer, shapeBodyRect, ui, timerAlertAlpha, m_hitTargets);
        if (hasInnerTransform) {
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
        dc->PopLayer();
    }

    // Draw detached black satellite timer orb outside the main notch clip so it separates cleanly
    if (m_animator.RawTimerOrbMix() > 0.01f && innerVisFade > 0.005f) {
        if (hasInnerTransform) {
            dc->SetTransform(innerTransform);
        }
        DrawTimerSatelliteOrb(m_renderer, shape, m_animator.RawTimerOrbMix(), ui, innerVisFade, m_hitTargets);
        if (hasInnerTransform) {
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
    }

    // Draw expanded header and horizontally sliding pages
    if (contentAlpha > 0.005f && shapeGeo) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            D2D1::InfiniteRect(),
            shapeGeo.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(),
            contentAlpha,
            nullptr,
            D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
        if (hasInnerTransform) {
            dc->SetTransform(innerTransform);
        }

        // Dynamic per-page carousel sizing (Page 1 expands smoothly to hold paired Calendar + Schedule)
        const float expLeft = centerX - rawShape.width * 0.5f;
        const float expRight = centerX + rawShape.width * 0.5f;
        const D2D1_RECT_F expRect = D2D1::RectF(expLeft, 0.0f, expRight, m_metrics.expandedHeight);

        const float pageStride = m_metrics.MaxExpandedWidth() + 24.0f;

        std::vector<HitTarget> dummyHits;
        for (int p = 0; p < 4; ++p) {
            const float pageW = m_metrics.ExpandedWidthForPage(p);
            const float pageCx = centerX + (static_cast<float>(p) - ui.pageOffset) * pageStride;
            if (std::fabs(pageCx - centerX) >= (rawShape.width * 0.5f + pageW * 0.5f + 8.0f)) {
                continue;
            }
            D2D1_RECT_F pageRect = D2D1::RectF(
                pageCx - pageW * 0.5f + LayoutMetrics::kPagePadX,
                LayoutMetrics::kPagePadTop,
                pageCx + pageW * 0.5f - LayoutMetrics::kPagePadX,
                m_metrics.expandedHeight - LayoutMetrics::kPagePadBottom
            );
            auto& hitsTarget = (p == m_activePage) ? m_hitTargets : dummyHits;
            switch (p) {
            case 0:
                DrawMediaPage(m_renderer, pageRect, ui, hitsTarget);
                break;
            case 1:
                DrawClockPage(m_renderer, pageRect, ui, hitsTarget,
                              (p == m_activePage) ? &m_expandedScheduleItemCount : nullptr);
                break;
            case 2:
                DrawRemindersPage(m_renderer, pageRect, ui, hitsTarget, (p == m_activePage) ? &m_reminderCaretDip : nullptr);
                if (p == m_activePage && m_editingReminder) {
                    const float scale = m_window.Scale();
                    POINT caretPx{
                        static_cast<LONG>(std::lround(m_reminderCaretDip.x * scale)),
                        static_cast<LONG>(std::lround(m_reminderCaretDip.y * scale))
                    };
                    m_window.UpdateTextInputCaret(caretPx);
                }
                break;
            case 3:
                DrawDrawerPage(m_renderer, pageRect, ui, hitsTarget);
                break;
            default:
                break;
            }
        }

        // Top-left representative iOS page logos (no text labels, dynamic highlight + scale morph)
        DrawTopPageTabs(m_renderer, expRect, ui, m_hitTargets);

        if (hasInnerTransform) {
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
        dc->PopLayer();
    }

    if (!m_renderer.EndFrame()) {
        // Device lost occurred; redraw next tick
        m_dirty = true;
    } else {
        m_dirty = false;
        if (justSettled && m_edgeDocked) {
            UpdateDynamicTimers();
        }
        // Zero-residue privacy wipe: immediately clear notification strings & avatar bitmap once fade-out completes
        if (!m_notifActive && m_animator.NotifAlpha() <= 0.003f &&
            (m_activeNotif.seq != 0 || m_notifIconBitmap)) {
            m_activeNotif = {};
            m_notifIconBitmap.Reset();
            m_uploadedNotifSeq = 0;
            m_notifBurstCount = 1;
            m_notifBodyOverflows = false;
            UpdateDynamicTimers();
        }
        if (m_animator.IsFullscreenHiddenTarget() && vis <= 0.003f &&
            !m_animator.IsAnimating() && !m_windowHiddenForFullscreen) {
            if (m_window.Hwnd()) {
                ShowWindow(m_window.Hwnd(), SW_HIDE);
            }
            m_windowHiddenForFullscreen = true;
            m_wasAnimating = false;
        }
    }
}

HitId App::HitTest(float dipX, float dipY, int* outPayload) const {
    if (outPayload) {
        *outPayload = -1;
    }
    // Iterate in reverse draw order so topmost overlapping targets (e.g. AirPlay over picker) win.
    for (auto it = m_hitTargets.rbegin(); it != m_hitTargets.rend(); ++it) {
        const auto& t = *it;
        if (t.isCircle) {
            float cx = (t.rect.left + t.rect.right) * 0.5f;
            float cy = (t.rect.top + t.rect.bottom) * 0.5f;
            float r = (t.rect.right - t.rect.left) * 0.5f;
            float dx = dipX - cx;
            float dy = dipY - cy;
            if (dx * dx + dy * dy <= r * r) {
                if (outPayload) *outPayload = t.payload;
                return t.id;
            }
        } else {
            if (dipX >= t.rect.left && dipX <= t.rect.right &&
                dipY >= t.rect.top && dipY <= t.rect.bottom) {
                if (outPayload) *outPayload = t.payload;
                return t.id;
            }
        }
    }
    return HitId::None;
}

void App::OnMouseMove(float dipX, float dipY) {
    if (m_zorder.IsHiddenForFullscreen()) {
        return;
    }
    const bool wasOutside = !m_isMouseInside;
    m_isMouseInside = true;

    if (m_hudDragging) {
        ApplyHudSliderAtX(dipX);
        return;
    }

    if (m_timerWheelDragCol >= 0) {
        const int col = m_timerWheelDragCol;
        if (std::fabs(dipY - m_timerWheelDragStartY) >= 2.5f) {
            m_timerWheelDragged = true;
        }
        const float deltaRows = (m_timerWheelDragStartY - dipY) / 18.0f;
        const float nextTarget = m_timerWheelDragStartVal + deltaRows;
        m_animator.SetTimerWheelTarget(col, nextTarget, false, true);
        m_timerService.SetSetupValue(col, static_cast<int>(std::lround(nextTarget)));
        m_dirty = true;
        return;
    }

    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerCollapseDelay);
        KillTimer(m_window.Hwnd(), kTimerMaxAutoDock);
        if (m_edgeDocked) {
            const float centerX = m_renderer.DipWidth() * 0.5f;
            const int sens = EffectiveEdgeSensitivity();
            const bool inTrigZone =
                (std::fabs(dipX - centerX) <= kEdgeTrigW[sens] * 0.5f) &&
                (dipY <= kEdgeTrigH[sens]);
            if (!inTrigZone) {
                if (m_edgeWakePending) {
                    KillTimer(m_window.Hwnd(), kTimerEdgeWakeDwell);
                    m_edgeWakePending = false;
                }
                return;
            }
            if (!m_edgeWakePending) {
                m_edgeWakePending = true;
                SetTimer(m_window.Hwnd(), kTimerEdgeWakeDwell, kEdgeWakeDwellMs[sens], nullptr);
            }
            return;
        }
        if (m_state != NotchState::Expanded && m_transient == TransientMode::TimerFinished) {
            int hitPayload = -1;
            const HitId hit = HitTest(dipX, dipY, &hitPayload);
            if (hit != m_hoveredHit) {
                m_hoveredHit = hit;
                m_hoveredHitPayload = hitPayload;
                m_dirty = true;
            }
            return;
        }
        if (m_state != NotchState::Expanded && m_transient == TransientMode::Hud) {
            KillTimer(m_window.Hwnd(), kTimerHudDismiss);
            return;
        }
        if (m_state != NotchState::Expanded && m_transient == TransientMode::Notification) {
            KillTimer(m_window.Hwnd(), kTimerNotifDismiss);
            if (wasOutside) {
                m_notifHoverStartMs = GetTickCount64();
                UpdateDynamicTimers();
                m_dirty = true;
            }
            return;
        }
    }

    if (m_state != NotchState::Expanded && m_transient == TransientMode::None && m_animator.RawTimerOrbMix() > 0.35f) {
        const HitId hit = HitTest(dipX, dipY);
        const bool overOrb = (hit == HitId::TimerOrb);
        m_animator.SetTimerOrbHovered(overOrb);
        if (overOrb) {
            if (m_window.Hwnd()) {
                KillTimer(m_window.Hwnd(), kTimerHoverDwell);
            }
            if (m_state == NotchState::Hover) {
                TransitionTo(NotchState::Collapsed);
            }
            m_dirty = true;
            return;
        }
    }

    if (!m_opts.forcedState.has_value() && m_state == NotchState::Collapsed && m_transient == TransientMode::None) {
        TransitionTo(NotchState::Hover);
        if (m_config.hoverExpand && m_window.Hwnd()) {
            SetTimer(m_window.Hwnd(), kTimerHoverDwell, static_cast<UINT>(m_config.hoverDelayMs), nullptr);
        }
    }

    if (m_state == NotchState::Expanded) {
        if (m_dragCandidateActive && std::hypot(dipX - m_dragStartDip.x, dipY - m_dragStartDip.y) >= 5.5f) {
            const HitId dragHit = m_dragCandidateHit;
            const int dragPayload = m_dragCandidatePayload;
            m_dragCandidateActive = false;
            m_pressedHit = HitId::None;
            m_pressedHitPayload = -1;
            if (dragHit == HitId::DrawerFileCard && dragPayload >= 0 &&
                dragPayload < static_cast<int>(m_drawer.files.size())) {
                m_drawerService.StartFileDragOut({ m_drawer.files[static_cast<size_t>(dragPayload)].path });
            } else if (dragHit == HitId::ClipboardLiveCard && dragPayload >= 0 &&
                       dragPayload < static_cast<int>(m_drawer.historyClips.size())) {
                m_drawerService.StartClipDragOut(m_drawer.historyClips[static_cast<size_t>(dragPayload)].id);
            } else if (dragHit == HitId::ClipboardPinnedCard && dragPayload >= 0 &&
                       dragPayload < static_cast<int>(m_drawer.pinnedClips.size())) {
                m_drawerService.StartClipDragOut(m_drawer.pinnedClips[static_cast<size_t>(dragPayload)].id);
            }
            m_dirty = true;
            return;
        }
        if (m_autoShowcaseExpanded) {
            m_autoShowcaseExpanded = false;
            if (m_window.Hwnd()) {
                KillTimer(m_window.Hwnd(), kTimerMediaAutoCollapse);
            }
        }
        int hitPayload = -1;
        HitId hit = HitTest(dipX, dipY, &hitPayload);
        if (hit != m_hoveredHit || hitPayload != m_hoveredHitPayload) {
            int oldIdx = ButtonScaleIndex(m_hoveredHit);
            int newIdx = ButtonScaleIndex(hit);
            if (oldIdx >= 0) {
                m_animator.SetButtonHovered(oldIdx, false);
            }
            if (newIdx >= 0) {
                m_animator.SetButtonHovered(newIdx, true);
            }
            if (m_hoveredHit == HitId::MediaAirPlay || hit == HitId::MediaAirPlay) {
                m_animator.SetAirPlayButtonState(hit == HitId::MediaAirPlay, m_pressedHit == HitId::MediaAirPlay);
            }
            m_animator.SetBatteryRingHovered(hit == HitId::BatteryRingItem ? hitPayload : -1);
            m_hoveredHit = hit;
            m_hoveredHitPayload = hitPayload;
            m_dirty = true;
        }
    }
}

void App::OnMouseLeave() {
    m_isMouseInside = false;
    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerHoverDwell);
        if (m_edgeWakePending) {
            KillTimer(m_window.Hwnd(), kTimerEdgeWakeDwell);
            m_edgeWakePending = false;
        }
    }
    if (m_edgeDocked) {
        return;
    }

    if (m_hoveredHit != HitId::None) {
        int oldIdx = ButtonScaleIndex(m_hoveredHit);
        if (oldIdx >= 0) {
            m_animator.SetButtonHovered(oldIdx, false);
        }
        if (m_hoveredHit == HitId::MediaAirPlay) {
            m_animator.SetAirPlayButtonState(false, false);
        }
        m_hoveredHit = HitId::None;
        m_hoveredHitPayload = -1;
        m_dirty = true;
    }
    m_animator.SetBatteryRingHovered(-1);
    m_animator.SetTimerOrbHovered(false);
    if (m_pressedHit != HitId::None) {
        int idx = ButtonScaleIndex(m_pressedHit);
        if (idx >= 0) {
            m_animator.SetButtonPressed(idx, false, false);
        }
        if (m_pressedHit == HitId::MediaAirPlay) {
            m_animator.SetAirPlayButtonState(false, false);
        }
        m_pressedHit = HitId::None;
        m_pressedHitPayload = -1;
        m_dirty = true;
    }

    if (m_opts.forcedState.has_value()) {
        return;
    }

    if (m_state != NotchState::Expanded && m_transient == TransientMode::Hud) {
        if (!m_hudDragging && m_window.Hwnd()) {
            SetTimer(m_window.Hwnd(), kTimerHudDismiss, 1400, nullptr);
        }
        return;
    }
    if (m_state != NotchState::Expanded && m_transient == TransientMode::Notification) {
        UpdateDynamicTimers();
        m_dirty = true;
        if (m_window.Hwnd()) {
            SetTimer(m_window.Hwnd(), kTimerNotifDismiss, 1800, nullptr);
        }
        return;
    }

    if (m_state == NotchState::Hover) {
        TransitionTo(NotchState::Collapsed);
    } else if (m_state == NotchState::Expanded && !m_editingReminder && m_window.Hwnd()) {
        SetTimer(m_window.Hwnd(), kTimerCollapseDelay, static_cast<UINT>(m_config.collapseDelayMs), nullptr);
    } else if (m_state == NotchState::Collapsed) {
        EvaluateMaximizedDockState(false);
    }
}

void App::OnLButtonDown(float dipX, float dipY) {
    if (m_zorder.IsHiddenForFullscreen()) {
        return;
    }
    if (m_edgeDocked) {
        const float centerX = m_renderer.DipWidth() * 0.5f;
        const int sens = EffectiveEdgeSensitivity();
        const bool inClickZone =
            (std::fabs(dipX - centerX) <= std::max(46.0f, kEdgeTrigW[sens] * 0.5f)) &&
            (dipY <= std::max(10.0f, kEdgeTrigH[sens]));
        if (!inClickZone) {
            return;
        }
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerEdgeWakeDwell);
        }
        m_edgeWakePending = false;
        SetEdgeDocked(false, false);
        if (!m_opts.forcedState.has_value()) {
            TransitionTo(NotchState::Expanded);
        }
        return;
    }
    if (m_state != NotchState::Expanded) {
        if (m_transient == TransientMode::TimerFinished) {
            int hitPayload = -1;
            const HitId hit = HitTest(dipX, dipY, &hitPayload);
            if (hit == HitId::TimerAlertRestart || hit == HitId::TimerAlertClose) {
                m_pressedHit = hit;
                m_pressedHitPayload = hitPayload;
                m_dirty = true;
            }
            return;
        }
        if (m_transient == TransientMode::Hud) {
            const HitId hit = HitTest(dipX, dipY);
            if (hit == HitId::HudIcon && m_hud.kind == HudKind::Volume) {
                m_hudService.ToggleMute();
                m_dirty = true;
            } else {
                m_hudDragging = true;
                SyncHudTrackHeight(false);
                if (m_window.Hwnd()) {
                    KillTimer(m_window.Hwnd(), kTimerHudDismiss);
                    SetCapture(m_window.Hwnd());
                }
                ApplyHudSliderAtX(dipX);
            }
            return;
        }
        if (m_transient == TransientMode::Notification) {
            const NotificationItem target = m_activeNotif;
            DismissNotification();
            NotificationService::ActivateSourceApp(target);
            return;
        }
        if (m_transient == TransientMode::None) {
            const HitId hit = HitTest(dipX, dipY);
            if (hit == HitId::TimerOrb || hit == HitId::TimerIdleRing) {
                ExpandToTimerPage();
                return;
            }
        }
        if (!m_opts.forcedState.has_value()) {
            if (m_window.Hwnd()) {
                KillTimer(m_window.Hwnd(), kTimerHoverDwell);
            }
            TransitionTo(NotchState::Expanded);
        }
        return;
    }

    if (m_autoShowcaseExpanded) {
        m_autoShowcaseExpanded = false;
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerMediaAutoCollapse);
        }
    }
    int hitPayload = -1;
    HitId hit = HitTest(dipX, dipY, &hitPayload);
    if (m_editingReminder && hit != HitId::ReminderNewRow) {
        EndReminderEdit(true);
    }
    if (m_activePage == 0 && m_audioPickerOpen &&
        (hit == HitId::None || hit == HitId::BatteryRingItem)) {
        CloseAudioPicker(false);
    }
    if (m_activePage == 1 && !m_expandedScheduleIso.empty() && hit == HitId::None) {
        CloseScheduleExpand(false);
    }
    if (m_activePage == 2 && m_infoReminderId != 0 &&
        (hit == HitId::None || hit == HitId::ReminderNewRow)) {
        CloseReminderInfo(false);
    }
    if (m_activePage == 2 && m_infoReminderId == 0 && !m_timerService.IsActive() &&
        (hit == HitId::TimerWheelHour || hit == HitId::TimerWheelMin || hit == HitId::TimerWheelSec) &&
        hitPayload >= 0 && hitPayload < 3) {
        m_timerWheelDragCol = hitPayload;
        m_timerWheelDragStartY = dipY;
        m_timerWheelDragStartVal = m_animator.TimerWheelTarget(hitPayload);
        m_timerWheelDragged = false;
        m_pressedHit = hit;
        m_pressedHitPayload = hitPayload;
        if (m_window.Hwnd()) {
            SetCapture(m_window.Hwnd());
        }
        m_dirty = true;
        return;
    }
    m_pressedHit = hit;
    m_pressedHitPayload = hitPayload;
    if (hit == HitId::DrawerFileCard || hit == HitId::ClipboardLiveCard || hit == HitId::ClipboardPinnedCard) {
        m_dragCandidateActive = true;
        m_dragCandidateHit = hit;
        m_dragCandidatePayload = hitPayload;
        m_dragStartDip = D2D1::Point2F(dipX, dipY);
    } else {
        m_dragCandidateActive = false;
    }
    int idx = ButtonScaleIndex(hit);
    if (idx >= 0) {
        m_animator.SetButtonPressed(idx, true);
        m_dirty = true;
    }
    if (hit == HitId::MediaAirPlay) {
        m_animator.SetAirPlayButtonState(true, true);
        m_dirty = true;
    }
}

void App::OnLButtonUp(float dipX, float dipY) {
    if (m_zorder.IsHiddenForFullscreen()) {
        return;
    }
    if (m_hudDragging) {
        m_hudDragging = false;
        SyncHudTrackHeight(false);
        ReleaseCapture();
        if (!m_isMouseInside && m_window.Hwnd() && m_hudActive) {
            SetTimer(m_window.Hwnd(), kTimerHudDismiss, 1400, nullptr);
        }
        m_dirty = true;
        return;
    }
    if (m_timerWheelDragCol >= 0) {
        const int col = m_timerWheelDragCol;
        const bool dragged = m_timerWheelDragged;
        m_timerWheelDragCol = -1;
        m_timerWheelDragged = false;
        m_pressedHit = HitId::None;
        m_pressedHitPayload = -1;
        ReleaseCapture();
        float nextTarget = std::round(m_animator.TimerWheelTarget(col));
        if (!dragged) {
            const float pageTop = LayoutMetrics::kPagePadTop;
            const float contentH = m_metrics.PageContentHeight();
            const float y = pageTop + std::max(0.0f, (contentH - 116.0f) * 0.5f);
            const float wheelCy = 0.5f * ((y + 2.0f) + (y + 114.0f - kTimerWheelBottomInset));
            if (dipY < wheelCy - 12.0f) {
                nextTarget -= 1.0f;
            } else if (dipY > wheelCy + 12.0f) {
                nextTarget += 1.0f;
            }
        }
        m_animator.SetTimerWheelTarget(col, nextTarget, false);
        m_timerService.SetSetupValue(col, static_cast<int>(std::lround(nextTarget)));
        NormalizeTimerWheelValue(col);
        m_dirty = true;
        return;
    }
    if (m_state != NotchState::Expanded) {
        if (m_transient == TransientMode::TimerFinished) {
            int hitPayload = -1;
            const HitId hit = HitTest(dipX, dipY, &hitPayload);
            const HitId pressed = m_pressedHit;
            m_pressedHit = HitId::None;
            m_pressedHitPayload = -1;
            if (hit == pressed) {
                if (hit == HitId::TimerAlertRestart) {
                    m_timerService.Restart(GetTickCount64());
                    m_timerFinishedActive = false;
                    UpdateTransientMode();
                    SyncTimerVisualFlags();
                    SyncAmbientGlow();
                    m_dirty = true;
                } else if (hit == HitId::TimerAlertClose) {
                    DismissTimerFinished();
                }
            } else {
                m_dirty = true;
            }
        }
        return;
    }

    int hitPayload = -1;
    HitId hit = HitTest(dipX, dipY, &hitPayload);
    HitId pressed = m_pressedHit;
    int pressedPayload = m_pressedHitPayload;
    m_dragCandidateActive = false;
    m_pressedHit = HitId::None;
    m_pressedHitPayload = -1;

    const bool confirmedClick = (hit != HitId::None && hit == pressed && hitPayload == pressedPayload);
    int prevIdx = ButtonScaleIndex(pressed);
    if (prevIdx >= 0) {
        m_animator.SetButtonPressed(prevIdx, false, confirmedClick);
        m_dirty = true;
    }
    if (pressed == HitId::MediaAirPlay) {
        m_animator.SetAirPlayButtonState(hit == HitId::MediaAirPlay, false);
        m_dirty = true;
    }

    if (!confirmedClick) {
        return;
    }

    switch (hit) {
    case HitId::Tab0: SwitchPage(0); break;
    case HitId::Tab1: SwitchPage(1); break;
    case HitId::Tab2: SwitchPage(2); break;
    case HitId::Tab3: SwitchPage(3); break;
    case HitId::MediaPrev:
        m_animator.TriggerButtonNudge(0, -1.0f);
        m_mediaService.Send(MediaCommand::Previous);
        break;
    case HitId::MediaPlayPause: {
        // Optimistically start liquid morph immediately from current target with stale-event guard
        const bool nextPlaying = !m_animator.IsPlayingTarget();
        const uint64_t nowMs = GetTickCount64();
        m_hasPendingPlayToggle = true;
        m_expectedIsPlaying = nextPlaying;
        m_pendingPlayUntilMs = nowMs + 1200;
        m_lastUserPlayClickMs = nowMs;
        if (m_window.Hwnd()) {
            SetTimer(m_window.Hwnd(), kTimerPlayReconcile, 1250, nullptr);
        }
        m_animator.SetPlaying(nextPlaying, false);
        m_dirty = true;
        m_mediaService.Send(MediaCommand::TogglePlayPause);
        break;
    }
    case HitId::MediaNext:
        m_animator.TriggerButtonNudge(2, 1.0f);
        m_mediaService.Send(MediaCommand::Next);
        break;
    case HitId::MediaAirPlay:
        if (m_audioPickerOpen) {
            CloseAudioPicker(false);
        } else {
            m_audioPickerOpen = true;
            m_audioPickerScrollTarget = 0.0f;
            m_animator.SetAudioPickerScrollTarget(0.0f, true);
            m_animator.SetAudioPickerOpen(true, false);
            m_animator.SetBatteryRingHovered(-1);
            m_hudService.RefreshAudioOutputs();
            m_dirty = true;
        }
        break;
    case HitId::MediaToggleTrans:
        m_config.showTranslation = !m_config.showTranslation;
        m_lyricsRenderer.ClearCache();
        UpdateLyricsTimeline(0.0f, true, false);
        Config::Save(m_config);
        m_settingsWindow.NotifyConfigChangedExternally();
        m_dirty = true;
        break;
    case HitId::ReminderNewRow:
        if (!m_editingReminder) {
            BeginReminderEdit();
        }
        break;
    case HitId::ReminderCheck:
        if (hitPayload >= 0 && hitPayload < static_cast<int>(m_activeReminders.size())) {
            const uint64_t id = m_activeReminders[static_cast<size_t>(hitPayload)].id;
            if (id == m_infoReminderId) {
                CloseReminderInfo(false);
            }
            if (m_reminderService.ToggleCompleting(id, GetTickCount64())) {
                SyncRemindersCache();
                if (m_reminderService.HasCompleting() && m_window.Hwnd() && !m_reminderCommitTimerActive) {
                    SetTimer(m_window.Hwnd(), kTimerReminderCommit, 33, nullptr);
                    m_reminderCommitTimerActive = true;
                }
                m_dirty = true;
            }
        }
        break;
    case HitId::ReminderInfo:
        if (hitPayload >= 0 && hitPayload < static_cast<int>(m_activeReminders.size())) {
            const uint64_t id = m_activeReminders[static_cast<size_t>(hitPayload)].id;
            if (m_infoReminderId == id) {
                CloseReminderInfo(false);
            } else {
                const bool wasOpen = (m_infoReminderId != 0);
                m_infoReminderId = id;
                m_lastInfoReminderId = id;
                if (wasOpen) {
                    m_animator.PulseReminderInfoSwitch();
                } else {
                    m_animator.SetReminderInfoOpen(true, false);
                }
                m_dirty = true;
            }
        }
        break;
    case HitId::ReminderDateToday:
        if (m_infoReminderId != 0 && m_reminderService.SetDueDate(m_infoReminderId, ReminderService::FormatIsoDateOffset(0))) {
            SyncRemindersCache();
            m_dirty = true;
        }
        break;
    case HitId::ReminderDateTomorrow:
        if (m_infoReminderId != 0 && m_reminderService.SetDueDate(m_infoReminderId, ReminderService::FormatIsoDateOffset(1))) {
            SyncRemindersCache();
            m_dirty = true;
        }
        break;
    case HitId::ReminderDateDayAfter:
        if (m_infoReminderId != 0 && m_reminderService.SetDueDate(m_infoReminderId, ReminderService::FormatIsoDateOffset(2))) {
            SyncRemindersCache();
            m_dirty = true;
        }
        break;
    case HitId::ReminderDatePrev:
    case HitId::ReminderDateNext:
        if (m_infoReminderId != 0) {
            std::wstring curDue;
            for (const auto& r : m_activeReminders) {
                if (r.id == m_infoReminderId) {
                    curDue = r.dueDate;
                    break;
                }
            }
            const int delta = (hit == HitId::ReminderDatePrev) ? -1 : 1;
            if (m_reminderService.SetDueDate(m_infoReminderId, ReminderService::ShiftIsoDate(curDue, delta))) {
                SyncRemindersCache();
                m_dirty = true;
            }
        }
        break;
    case HitId::ReminderDateClear:
        if (m_infoReminderId != 0 && m_reminderService.SetDueDate(m_infoReminderId, L"")) {
            SyncRemindersCache();
            m_dirty = true;
        }
        break;
    case HitId::ReminderDelete:
        if (m_infoReminderId != 0 && m_reminderService.Delete(m_infoReminderId)) {
            CloseReminderInfo(false);
            SyncRemindersCache();
            m_dirty = true;
        }
        break;
    case HitId::TimerCancel:
        if (m_timerService.IsActive()) {
            m_timerService.Cancel();
            for (int c = 0; c < 3; ++c) {
                m_animator.SetTimerWheelTarget(c, static_cast<float>(m_timerService.SetupValue(c)), true);
            }
        } else {
            m_timerService.ResetSetupToZero();
            const float maxVals[3] = { 24.0f, 60.0f, 60.0f };
            for (int c = 0; c < 3; ++c) {
                const float cur = m_animator.TimerWheelTarget(c);
                const float nearestZero = std::round(cur / maxVals[c]) * maxVals[c];
                m_animator.SetTimerWheelTarget(c, nearestZero, false);
            }
        }
        SyncTimerVisualFlags();
        m_dirty = true;
        break;
    case HitId::TimerStartPause: {
        const uint64_t nowMs = GetTickCount64();
        const TimerState ts = m_timerService.State();
        if (ts == TimerState::Idle || ts == TimerState::Finished) {
            m_timerService.Start(nowMs);
        } else if (ts == TimerState::Running) {
            m_timerService.Pause(nowMs);
        } else if (ts == TimerState::Paused) {
            m_timerService.Resume(nowMs);
        }
        m_timerFinishedActive = false;
        UpdateTransientMode();
        SyncTimerVisualFlags();
        m_dirty = true;
        break;
    }
    case HitId::CalendarDay: {
        SYSTEMTIME stNow{};
        GetLocalTime(&stNow);
        const int clickedDay = hitPayload;
        if (clickedDay >= 1 && clickedDay <= 31) {
            if (clickedDay == static_cast<int>(stNow.wDay) || clickedDay == m_selectedCalendarDay) {
                m_selectedCalendarDay = 0; // Return to Today
            } else {
                m_selectedCalendarDay = clickedDay;
            }
            CloseScheduleExpand(false);
            m_dirty = true;
        }
        break;
    }
    case HitId::ScheduleGroupExpand:
        if (hitPayload > 0) {
            const int yy = hitPayload / 10000;
            const int mm = (hitPayload / 100) % 100;
            const int dd = hitPayload % 100;
            wchar_t isoBuf[16]{};
            _snwprintf_s(isoBuf, _TRUNCATE, L"%04d-%02d-%02d", yy, mm, dd);
            m_expandedScheduleIso = isoBuf;
            m_lastExpandedScheduleIso = m_expandedScheduleIso;
            m_scheduleScrollTarget = 0.0f;
            m_animator.SetScheduleScrollTarget(0.0f, true);
            m_animator.SetScheduleExpandOpen(true, false);
            m_dirty = true;
        }
        break;
    case HitId::ScheduleGroupCollapse:
        CloseScheduleExpand(false);
        break;
    case HitId::AudioDeviceItem:
        if (hitPayload >= 0 && hitPayload < static_cast<int>(m_audioDevices.size())) {
            const std::wstring targetId = m_audioDevices[static_cast<size_t>(hitPayload)].id;
            for (size_t i = 0; i < m_audioDevices.size(); ++i) {
                m_audioDevices[i].isDefault = (static_cast<int>(i) == hitPayload);
            }
            m_hudService.SetDefaultAudioOutput(targetId);
            m_dirty = true;
        }
        break;
    case HitId::DrawerFileCard:
        if (hitPayload >= 0 && hitPayload < static_cast<int>(m_drawer.files.size())) {
            ShellExecuteW(nullptr, L"open", m_drawer.files[static_cast<size_t>(hitPayload)].path.c_str(),
                          nullptr, nullptr, SW_SHOWNORMAL);
        }
        break;
    case HitId::DrawerRemoveFile:
        if (hitPayload >= 0 && hitPayload < static_cast<int>(m_drawer.files.size())) {
            m_drawerService.RemoveDrawerFile(m_drawer.files[static_cast<size_t>(hitPayload)].id);
            RefreshDrawerState();
        }
        break;
    case HitId::DrawerOpenFolder:
        if (!m_drawer.drawerDir.empty()) {
            ShellExecuteW(nullptr, L"open", m_drawer.drawerDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        break;
    case HitId::DrawerClearAll:
        if (!m_drawer.files.empty()) {
            if (!m_drawerConfirmClearArmed) {
                m_drawerConfirmClearArmed = true;
                if (m_window.Hwnd()) SetTimer(m_window.Hwnd(), kTimerDrawerClearConfirm, 3500, nullptr);
                m_dirty = true;
            } else {
                m_drawerConfirmClearArmed = false;
                if (m_window.Hwnd()) KillTimer(m_window.Hwnd(), kTimerDrawerClearConfirm);
                m_drawerService.ClearAllDrawerFiles();
                RefreshDrawerState();
            }
        }
        break;
    case HitId::ClipboardClearAll: {
        bool hasUnpinned = false;
        for (const auto& h : m_drawer.historyClips) {
            if (h.kind == ClipContentKind::None) continue;
            bool pinned = false;
            for (const auto& p : m_drawer.pinnedClips) {
                if (p.kind == h.kind && p.contentKey != 0 && p.contentKey == h.contentKey &&
                    (h.kind != ClipContentKind::Text || p.text == h.text)) {
                    pinned = true;
                    break;
                }
            }
            if (!pinned) { hasUnpinned = true; break; }
        }
        if (hasUnpinned) {
            if (!m_clipConfirmClearArmed) {
                m_clipConfirmClearArmed = true;
                if (m_window.Hwnd()) SetTimer(m_window.Hwnd(), kTimerClipClearConfirm, 3500, nullptr);
                m_dirty = true;
            } else {
                m_clipConfirmClearArmed = false;
                if (m_window.Hwnd()) KillTimer(m_window.Hwnd(), kTimerClipClearConfirm);
                if ((m_copiedClipFeedbackId & 0x4000000000000000ull) != 0) {
                    m_copiedClipFeedbackId = 0;
                }
                m_drawerService.ClearAllClipboard();
                RefreshDrawerState();
            }
        }
        break;
    }
    case HitId::ClipboardLiveCard:
        if (hitPayload >= 0 && hitPayload < static_cast<int>(m_drawer.historyClips.size())) {
            const uint64_t cid = m_drawer.historyClips[static_cast<size_t>(hitPayload)].id;
            if (m_drawerService.CopyClipboardItemToSystem(m_window.Hwnd(), cid)) {
                m_copiedClipFeedbackId = cid;
                if (m_window.Hwnd()) SetTimer(m_window.Hwnd(), kTimerClipCopiedClear, 1100, nullptr);
                RefreshDrawerState();
            }
        }
        break;
    case HitId::ClipboardLivePin:
        if (hitPayload >= 0 && hitPayload < static_cast<int>(m_drawer.historyClips.size())) {
            const uint64_t cid = m_drawer.historyClips[static_cast<size_t>(hitPayload)].id;
            if (m_drawerService.PinClipboardItem(cid)) {
                RefreshDrawerState();
            }
        }
        break;
    case HitId::ClipboardPinnedCard:
        if (hitPayload >= 0 && hitPayload < static_cast<int>(m_drawer.pinnedClips.size())) {
            const uint64_t cid = m_drawer.pinnedClips[static_cast<size_t>(hitPayload)].id;
            if (m_drawerService.CopyClipboardItemToSystem(m_window.Hwnd(), cid)) {
                m_copiedClipFeedbackId = cid;
                if (m_window.Hwnd()) SetTimer(m_window.Hwnd(), kTimerClipCopiedClear, 1100, nullptr);
                m_dirty = true;
            }
        }
        break;
    case HitId::ClipboardPinnedUnpin:
        if (hitPayload >= 0 && hitPayload < static_cast<int>(m_drawer.pinnedClips.size())) {
            m_drawerService.UnpinClipboardItem(m_drawer.pinnedClips[static_cast<size_t>(hitPayload)].id);
            RefreshDrawerState();
        }
        break;
    default:
        break;
    }
}

void App::OnCancelMode() {
    if (m_hudDragging) {
        m_hudDragging = false;
        SyncHudTrackHeight(false);
        if (!m_isMouseInside && m_window.Hwnd() && m_hudActive) {
            SetTimer(m_window.Hwnd(), kTimerHudDismiss, 1400, nullptr);
        }
        m_dirty = true;
    }
    if (m_timerWheelDragCol >= 0) {
        const int col = m_timerWheelDragCol;
        m_timerWheelDragCol = -1;
        m_timerWheelDragged = false;
        const float snapped = std::round(m_animator.TimerWheelTarget(col));
        m_animator.SetTimerWheelTarget(col, snapped, false);
        m_timerService.SetSetupValue(col, static_cast<int>(std::lround(snapped)));
        NormalizeTimerWheelValue(col);
        m_dirty = true;
    }
    if (m_pressedHit != HitId::None) {
        int idx = ButtonScaleIndex(m_pressedHit);
        if (idx >= 0) {
            m_animator.SetButtonPressed(idx, false, false);
        }
        if (m_pressedHit == HitId::MediaAirPlay) {
            m_animator.SetAirPlayButtonState(m_hoveredHit == HitId::MediaAirPlay, false);
        }
        m_pressedHit = HitId::None;
        m_pressedHitPayload = -1;
        m_dirty = true;
    }
}

void App::OnRButtonUp(POINT screenPt) {
    (void)screenPt;
    if (m_zorder.IsHiddenForFullscreen()) {
        return;
    }
    if (m_state != NotchState::Expanded && m_transient == TransientMode::Notification) {
        DismissNotification();
        return;
    }
    if (m_state != NotchState::Expanded && m_transient == TransientMode::Hud) {
        DismissHud();
        return;
    }
}

void App::OnMouseWheel(int delta, bool isHorizontal, float dipX, float dipY) {
    if (m_zorder.IsHiddenForFullscreen()) {
        return;
    }
    if (m_state != NotchState::Expanded && m_transient == TransientMode::Hud) {
        const float notches = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
        const float step = (m_hud.kind == HudKind::Volume) ? 0.04f : 0.05f;
        const float rawNext = m_hud.value + notches * step;
        const float clamped = std::clamp(rawNext, 0.0f, 1.0f);
        if (rawNext > 1.001f) {
            m_animator.TriggerHudEdgeBounce(1);
        } else if (rawNext < -0.001f) {
            m_animator.TriggerHudEdgeBounce(-1);
        }
        m_animator.SetHudValue(clamped, false);
        if (m_hud.kind == HudKind::Volume) {
            if (m_hud.muted && clamped > 0.002f) {
                m_hud.muted = false;
                m_animator.SetHudMuted(false, false);
                SyncHudTrackHeight(false);
            }
            m_hud.value = clamped;
            m_hudService.SetVolume(clamped);
        } else if (m_hud.kind == HudKind::Brightness) {
            m_hud.value = clamped;
            m_hudService.SetBrightness(clamped);
        }
        if (m_window.Hwnd() && !m_isMouseInside) {
            SetTimer(m_window.Hwnd(), kTimerHudDismiss, 1600, nullptr);
        }
        m_dirty = true;
        return;
    }
    if (m_state != NotchState::Expanded) {
        return;
    }

    // Smart wheel routing: vertical wheel inside Settings card area scrolls settings smoothly;
    // horizontal wheel / Shift+wheel / cursor over top-left icon nav strip switches horizontal pages.
    const bool inTopNavStrip = (dipY <= LayoutMetrics::kPagePadTop - 2.0f);
    if (m_activePage == 0 && m_audioPickerOpen && !isHorizontal && !inTopNavStrip) {
        const float listViewportH = m_media.hasSession
            ? std::max(1.0f, m_metrics.PageContentHeight() - 26.0f)
            : (116.0f - 7.0f - 28.0f);
        const float maxScroll = ComputeAudioPickerMaxScrollY(m_audioDevices.size(), listViewportH);
        if (maxScroll > 0.5f) {
            const float notches = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
            m_audioPickerScrollTarget = std::clamp(m_audioPickerScrollTarget - notches * 32.0f, 0.0f, maxScroll);
            m_animator.SetAudioPickerScrollTarget(m_audioPickerScrollTarget, false);
            m_dirty = true;
            return;
        }
    }
    if (m_activePage == 1 && !m_expandedScheduleIso.empty() && !isHorizontal && !inTopNavStrip) {
        const float maxScroll = ComputeScheduleExpandedMaxScrollY(
            static_cast<size_t>(std::max(0, m_expandedScheduleItemCount)), 100.0f);
        const float centerX = m_renderer.DipWidth() * 0.5f;
        const float pageRight = centerX + m_metrics.ExpandedWidthForPage(1) * 0.5f - LayoutMetrics::kPagePadX;
        if (maxScroll > 0.5f && dipX >= pageRight - 135.0f && dipX <= pageRight) {
            const float notches = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
            m_scheduleScrollTarget = std::clamp(m_scheduleScrollTarget - notches * 24.5f, 0.0f, maxScroll);
            m_animator.SetScheduleScrollTarget(m_scheduleScrollTarget, false);
            m_dirty = true;
            return;
        }
    }
    if (m_activePage == 2 && !isHorizontal && !inTopNavStrip) {
        const float viewportH = 112.0f;
        const float maxScroll = ComputeRemindersMaxScrollY(m_activeReminders.size(), viewportH);
        const float centerX = m_renderer.DipWidth() * 0.5f;
        const float pageW = m_metrics.ExpandedWidthForPage(2);
        const float pageLeft = centerX - pageW * 0.5f + LayoutMetrics::kPagePadX;
        const float pageRight = centerX + pageW * 0.5f - LayoutMetrics::kPagePadX;
        const float tL = pageLeft + kTimerModuleLeftOffset;
        const float tR = pageRight - 2.0f;
        if (m_infoReminderId == 0 && !m_timerService.IsActive() && dipX >= tL && dipX <= tR) {
            const float w = tR - tL;
            const float c0W = w * kTimerCol0Frac;
            const float c1W = w * kTimerCol1Frac;
            int col = 2;
            if (dipX < tL + c0W) col = 0;
            else if (dipX < tL + c0W + c1W) col = 1;
            const float rawNotches = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
            const float step = (std::fabs(rawNotches) >= 1.0f) ? std::round(rawNotches) : ((delta > 0) ? 1.0f : -1.0f);
            const float nextTarget = std::round(m_animator.TimerWheelTarget(col)) - step;
            m_animator.SetTimerWheelTarget(col, nextTarget, false);
            m_timerService.SetSetupValue(col, static_cast<int>(std::lround(nextTarget)));
            NormalizeTimerWheelValue(col);
            m_dirty = true;
            return;
        }
        const bool inChecklist = (dipX >= pageLeft + 88.0f && dipX <= pageLeft + 296.0f);
        if (maxScroll > 0.5f && inChecklist) {
            const float notches = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
            m_remindersScrollTarget = std::clamp(m_remindersScrollTarget - notches * 28.0f, 0.0f, maxScroll);
            m_animator.SetRemindersScrollTarget(m_remindersScrollTarget, false);
            m_dirty = true;
            return;
        }
    }

    if (m_activePage == 3 && !isHorizontal && !inTopNavStrip) {
        const float centerX = m_renderer.DipWidth() * 0.5f;
        const float pageW = m_metrics.ExpandedWidthForPage(3);
        const float pageRight = centerX + pageW * 0.5f - LayoutMetrics::kPagePadX;
        const float notches = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
        if (dipX >= pageRight - 165.0f) {
            const float maxSY = ComputeClipboardMaxScrollY(m_drawer, m_metrics.PageContentHeight() - 24.0f);
            if (maxSY > 0.5f) {
                m_clipboardScrollTarget = std::clamp(m_clipboardScrollTarget - notches * 32.0f, 0.0f, maxSY);
                m_animator.SetClipboardScrollY(m_clipboardScrollTarget, false);
                m_dirty = true;
                return;
            }
        } else {
            const float stageW = std::max(120.0f, pageW - 36.0f - 12.0f - 156.0f);
            const float maxSX = ComputeDrawerMaxScrollX(m_drawer, stageW);
            if (maxSX > 0.5f) {
                m_drawerScrollTarget = std::clamp(m_drawerScrollTarget - notches * 52.0f, 0.0f, maxSX);
                m_animator.SetDrawerScrollX(m_drawerScrollTarget, false);
                m_dirty = true;
                return;
            }
        }
    }

    m_wheelAccum += delta;
    if (std::abs(m_wheelAccum) < WHEEL_DELTA) {
        return;
    }

    const uint64_t nowMs = GetTickCount64();
    if (nowMs - m_lastPageSwitchMs < 250) {
        m_wheelAccum = 0;
        return;
    }

    int dir = (m_wheelAccum > 0) ? -1 : 1;
    m_wheelAccum = 0;
    m_lastPageSwitchMs = nowMs;
    SwitchPage(m_activePage + dir);
}

void App::OnChar(wchar_t ch) {
    if (m_editingReminder) {
        if (ch >= 0x20 && ch != 0x7F && m_reminderEditBuf.size() < 120) {
            m_reminderEditBuf.push_back(ch);
            m_caretVisible = true;
            m_dirty = true;
        }
    }
}

void App::OnKeyDown(UINT vk) {
    if (!m_editingReminder) {
        return;
    }
    switch (vk) {
    case VK_RETURN:
        EndReminderEdit(true);
        break;
    case VK_ESCAPE:
        EndReminderEdit(false);
        break;
    case VK_BACK:
    case VK_DELETE:
        if (!m_reminderEditBuf.empty()) {
            m_reminderEditBuf.pop_back();
            m_caretVisible = true;
            m_dirty = true;
        }
        break;
    default:
        break;
    }
}

void App::OnImeComposition(const std::wstring& comp) {
    if (!m_editingReminder) {
        return;
    }
    if (m_reminderImeComp != comp) {
        m_reminderImeComp = comp;
        m_caretVisible = true;
        m_dirty = true;
    }
}

void App::OnPasteText(const std::wstring& text) {
    if (!m_editingReminder || text.empty()) {
        return;
    }
    const size_t avail = (m_reminderEditBuf.size() < 120) ? (120 - m_reminderEditBuf.size()) : 0;
    if (avail > 0) {
        m_reminderEditBuf.append(text, 0, std::min(avail, text.size()));
        m_caretVisible = true;
        m_dirty = true;
    }
}

void App::OnOutsideClick() {
    if (m_editingReminder) {
        EndReminderEdit(true);
    }
}

void App::OnTimer(UINT_PTR timerId) {
    HWND hwnd = m_window.Hwnd();
    switch (timerId) {
    case kTimerHoverDwell:
        if (hwnd) KillTimer(hwnd, kTimerHoverDwell);
        if (!m_opts.forcedState.has_value() && m_isMouseInside && !m_edgeDocked &&
            m_transient == TransientMode::None && m_state == NotchState::Hover) {
            TransitionTo(NotchState::Expanded);
        }
        break;

    case kTimerCollapseDelay:
        if (hwnd) KillTimer(hwnd, kTimerCollapseDelay);
        if (!m_opts.forcedState.has_value() && !m_isMouseInside && !m_oleDragActive && m_state == NotchState::Expanded) {
            TransitionTo(NotchState::Collapsed);
        }
        break;

    case kTimerZOrderSafety:
        if (m_zorder.CheckAndEnforce()) {
            m_dirty = true;
        }
        UpdateDynamicTimers();
        break;

    case kTimerClockMinute:
        ScheduleMinuteClockTimer();
        {
            const bool showingExpandedClock = (m_state == NotchState::Expanded && m_activePage == 1);
            const bool showingIdleClock = (m_config.showIdleClock &&
                                           m_state != NotchState::Expanded &&
                                           m_transient == TransientMode::None &&
                                           !HasCollapsedActivity() &&
                                           !m_zorder.IsHiddenForFullscreen() &&
                                           !(m_edgeDocked && m_animator.DockedMix() >= 0.995f));
            if (showingExpandedClock || showingIdleClock) {
                m_dirty = true;
            }
        }
        break;

    case kTimerProgress:
    case kTimerActivityBar:
        m_dirty = true;
        break;

    case kTimerCountdown: {
        const bool justFinished = m_timerService.Tick(GetTickCount64());
        if (justFinished) {
            m_timerFinishedActive = true;
            if (m_edgeDocked) {
                SetEdgeDocked(false, false);
            }
            if (!m_zorder.IsHiddenForFullscreen() && m_state == NotchState::Expanded &&
                !m_editingReminder && !m_oleDragActive) {
                TransitionTo(NotchState::Collapsed);
            }
            UpdateTransientMode();
            SyncTimerVisualFlags();
            SyncAmbientGlow();
            m_dirty = true;
        } else if (m_timerService.IsRunning()) {
            const bool visibleOnTimer = (m_state == NotchState::Expanded && m_activePage == 2);
            const bool visibleCollapsed = (m_state != NotchState::Expanded && m_transient == TransientMode::None &&
                                           !(m_edgeDocked && m_animator.DockedMix() >= 0.995f));
            if (!m_zorder.IsHiddenForFullscreen() && (visibleOnTimer || visibleCollapsed)) {
                m_dirty = true;
            } else {
                // Re-arm one-shot sleep until exact expiry if timer is currently hidden
                UpdateDynamicTimers();
            }
        }
        break;
    }

    case kTimerTrimMemory:
        if (hwnd) KillTimer(hwnd, kTimerTrimMemory);
        m_trimTimerActive = false;
        if (m_state == NotchState::Collapsed && !m_animator.IsAnimating()) {
            SetProcessWorkingSetSizeEx(
                GetCurrentProcess(),
                static_cast<SIZE_T>(-1),
                static_cast<SIZE_T>(-1),
                0
            );
            Log::Verbose(L"Working set trimmed while idle");
        }
        break;

    case kTimerStress:
        OnStressTick();
        break;

    case kTimerPlayReconcile:
        if (hwnd) KillTimer(hwnd, kTimerPlayReconcile);
        if (m_hasPendingPlayToggle) {
            m_hasPendingPlayToggle = false;
            if (m_media.hasSession && m_animator.IsPlayingTarget() != m_media.isPlaying) {
                m_animator.SetPlaying(m_media.isPlaying, false);
                m_dirty = true;
            }
        }
        break;

    case kTimerCaretBlink:
        if (m_editingReminder) {
            m_caretVisible = !m_caretVisible;
            m_dirty = true;
        }
        break;

    case kTimerReminderCommit: {
        const bool committed = m_reminderService.CommitExpiredCompletions(GetTickCount64(), 550);
        if (committed) {
            SyncRemindersCache();
        }
        if (!m_reminderService.HasCompleting()) {
            if (hwnd) KillTimer(hwnd, kTimerReminderCommit);
            m_reminderCommitTimerActive = false;
        }
        m_dirty = true;
        break;
    }

    case kTimerHudDismiss:
        if (hwnd) KillTimer(hwnd, kTimerHudDismiss);
        if (!m_hudDragging && !(m_isMouseInside && m_transient == TransientMode::Hud)) {
            DismissHud();
        }
        break;

    case kTimerNotifDismiss:
        if (hwnd) KillTimer(hwnd, kTimerNotifDismiss);
        if (!(m_isMouseInside && m_transient == TransientMode::Notification)) {
            DismissNotification();
        }
        break;

    case kTimerNotifMarquee:
        m_dirty = true;
        break;

    case kTimerMediaMorphLead:
        if (hwnd) KillTimer(hwnd, kTimerMediaMorphLead);
        if (m_media.hasSession) {
            m_animator.SetMediaLayoutMorph(1.0f, false);
            m_dirty = true;
        }
        break;

    case kTimerMediaAutoCollapse:
        if (hwnd) KillTimer(hwnd, kTimerMediaAutoCollapse);
        if (m_autoShowcaseExpanded && !m_isMouseInside && !m_audioPickerOpen &&
            !m_opts.forcedState.has_value() && m_state == NotchState::Expanded) {
            m_autoShowcaseExpanded = false;
            TransitionTo(NotchState::Collapsed);
        }
        break;

    case kTimerMaxAutoDock:
        if (hwnd) KillTimer(hwnd, kTimerMaxAutoDock);
        if (!m_zorder.IsHiddenForFullscreen() && !m_isMouseInside && !m_oleDragActive &&
            m_state == NotchState::Collapsed && !m_editingReminder &&
            m_transient == TransientMode::None && !m_autoShowcaseExpanded) {
            const int mode = std::clamp(m_config.maximizedHideMode, 0, 2);
            if ((mode == 0 && (m_zorder.HasMaximizedWindow() || m_zorder.HasTopOcclusion())) ||
                (mode == 2 && m_zorder.HasMaximizedWindow())) {
                SetEdgeDocked(true, false);
            }
        }
        break;

    case kTimerEdgeWakeDwell:
        if (hwnd) KillTimer(hwnd, kTimerEdgeWakeDwell);
        m_edgeWakePending = false;
        if (m_edgeDocked && m_isMouseInside && !m_zorder.IsHiddenForFullscreen()) {
            SetEdgeDocked(false, false);
            if (!m_opts.forcedState.has_value() && m_transient == TransientMode::None) {
                if (m_config.hoverExpand) {
                    m_animator.BeginBowDraw(0.85f);
                    TransitionTo(NotchState::Hover);
                    if (hwnd) {
                        SetTimer(hwnd, kTimerHoverDwell, 850, nullptr);
                    }
                } else if (m_state != NotchState::Collapsed) {
                    TransitionTo(NotchState::Collapsed);
                }
            }
        }
        break;

    case kTimerClipboardRetry:
        if (hwnd) KillTimer(hwnd, kTimerClipboardRetry);
        OnClipboardUpdate();
        break;

    case kTimerDrawerClearConfirm:
        if (hwnd) KillTimer(hwnd, kTimerDrawerClearConfirm);
        if (m_drawerConfirmClearArmed) {
            m_drawerConfirmClearArmed = false;
            m_dirty = true;
        }
        break;

    case kTimerClipClearConfirm:
        if (hwnd) KillTimer(hwnd, kTimerClipClearConfirm);
        if (m_clipConfirmClearArmed) {
            m_clipConfirmClearArmed = false;
            m_dirty = true;
        }
        break;

    case kTimerClipCopiedClear:
        if (hwnd) KillTimer(hwnd, kTimerClipCopiedClear);
        if (m_copiedClipFeedbackId != 0) {
            m_copiedClipFeedbackId = 0;
            m_dirty = true;
        }
        break;

    case kTimerDropBridgeRetry:
        if (!m_useDropBridge || (m_dropHelperHwnd && IsWindow(m_dropHelperHwnd))) {
            if (hwnd) KillTimer(hwnd, kTimerDropBridgeRetry);
            break;
        }
        if (m_dropBridgeLaunchRetries < 8) {
            ++m_dropBridgeLaunchRetries;
            LaunchDropHelperViaDesktopShell();
        } else if (hwnd) {
            KillTimer(hwnd, kTimerDropBridgeRetry);
        }
        break;

    case kTimerExternalDragSafety: {
        if (!m_externalDragPassThrough) {
            if (hwnd) KillTimer(hwnd, kTimerExternalDragSafety);
            break;
        }
        const bool lDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        const bool rDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        if (!lDown && !rDown) {
            ++m_externalDragIdleTicks;
            if (m_externalDragIdleTicks >= 6) {
                if (m_oleDragActive) {
                    m_oleDragActive = false;
                    m_animator.SetDropHighlight(false, false);
                    m_dirty = true;
                }
                SetExternalDragPassThrough(false, 0);
            }
        } else {
            m_externalDragIdleTicks = 0;
        }
        break;
    }

    default:
        break;
    }
}

void App::OnDisplayChanged(uint32_t pxW, uint32_t pxH, float dpi, HMONITOR mon, const RECT& monRect) {
    m_metrics.barHeight = DetectTopBarHeightDip(m_config.collapsedHeight, monRect, dpi / 96.0f);
    m_renderer.Resize(pxW, pxH, dpi);
    m_zorder.SetMonitorRect(mon, monRect);
    m_animator.SetState(m_metrics, m_state, HasCollapsedActivity());
    UpdateGuardRect();
    m_dirty = true;
    Log::Info(L"Display changed: %ux%u dpi=%.0f barH=%.1f", pxW, pxH, dpi, m_metrics.barHeight);
}

void App::OnTaskbarCreated() {
    m_tray.RebuildIcon();
    m_zorder.ForceRaise(L"TaskbarCreated");
    if (m_useDropBridge && (!m_dropHelperHwnd || !IsWindow(m_dropHelperHwnd))) {
        m_dropBridgeLaunchRetries = 0;
        LaunchDropHelperViaDesktopShell();
        if (m_window.Hwnd()) {
            SetTimer(m_window.Hwnd(), kTimerDropBridgeRetry, 2000, nullptr);
        }
    }
}

void App::OnStressTick() {
    if (GetTickCount64() >= m_stressEndTickMs) {
        Log::Info(L"Stress test completed cleanly");
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerStress);
            DestroyWindow(m_window.Hwnd());
        }
        return;
    }

    ++m_stressStep;
    switch (m_stressStep % 13) {
    case 0: DismissHud(); DismissNotification(); TransitionTo(NotchState::Collapsed); break;
    case 1: m_hudService.SetVolume(0.72f); break;
    case 2: m_hudService.ToggleMute(); break;
    case 3: m_hudService.SetBrightness(0.85f); break;
    case 4: DismissHud(); m_notifService.PushMockNotification(NotifyBrand::WeChat, L"测试好友", L"晚上一起吃饭吗？"); break;
    case 5: m_notifService.PushMockNotification(NotifyBrand::QQ, L"产品交流群", L"新版本已发布，欢迎体验"); break;
    case 6: DismissNotification(); TransitionTo(NotchState::Hover); break;
    case 7: TransitionTo(NotchState::Expanded); SwitchPage(0); m_animator.SetMediaLayoutMorph(0.0f, true); m_animator.SetMediaLayoutMorph(1.0f, false); break;
    case 8: m_audioPickerOpen = true; m_animator.SetAudioPickerOpen(true, false); m_dirty = true; break;
    case 9: CloseAudioPicker(false); break;
    case 10: SwitchPage(1); break;
    case 11: SwitchPage(2); break;
    case 12: SwitchPage(3); break;
    default: break;
    }
}

} // namespace yland
