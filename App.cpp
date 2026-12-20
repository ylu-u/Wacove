#include "App.h"
#include "Log.h"
#include "NotchShape.h"

#include <algorithm>
#include <cmath>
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
constexpr UINT_PTR kTimerSettingsScrollbarFade = 10;
constexpr UINT_PTR kTimerCaretBlink = 11;
constexpr UINT_PTR kTimerHudDismiss = 12;
constexpr UINT_PTR kTimerNotifDismiss = 13;
constexpr UINT_PTR kTimerNotifMarquee = 14;
constexpr UINT_PTR kTimerMediaAutoCollapse = 15;
constexpr UINT_PTR kTimerMediaMorphLead = 16;
constexpr UINT_PTR kTimerReminderCommit = 17;

int ButtonScaleIndex(HitId id) {
    switch (id) {
    case HitId::MediaPrev: return 0;
    case HitId::MediaPlayPause: return 1;
    case HitId::MediaNext: return 2;
    default: return -1;
    }
}

int SwitchIndexForHit(HitId id) {
    switch (id) {
    case HitId::SetToggleTranslation: return 0;
    case HitId::SetToggleAutoStart: return 1;
    case HitId::SetToggleHoverExpand: return 2;
    case HitId::SetToggleFullscreenHide: return 3;
    case HitId::SetToggleCoverGlow: return 4;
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
    m_metrics.expandedHeight = static_cast<float>(m_config.expandedHeight);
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

    m_activePage = std::clamp(m_opts.initialPage, 0, 4);
    m_state = m_opts.forcedState.value_or(NotchState::Collapsed);

    m_lyricsService.Start(m_window.Hwnd(), m_opts.mockMedia);
    m_mediaService.Start(m_window.Hwnd(), m_opts.mockMedia, m_opts.mockMono);
    m_weatherService.Start(m_window.Hwnd(), m_config.weatherCity, m_opts.mockMedia);
    m_hudService.Start(m_window.Hwnd(), m_opts.mockMedia);
    m_audioDevices = m_hudService.GetAudioOutputs();
    m_batteryDevices = m_hudService.GetBatteryDevices();
    m_notifService.Start(m_window.Hwnd(), m_opts.mockMedia);
    m_reminderService.Load();
    SyncRemindersCache();
    if (m_opts.mockMedia) {
        m_media = m_mediaService.GetSnapshot();
        m_weather = m_weatherService.GetSnapshot();
        m_initialMediaSynced = true;
        RequestLyricsIfNeeded();
    }

    m_animator.Init(m_metrics, m_state, HasCollapsedActivity(), m_activePage);
    m_animator.InitPlayState(m_media.isPlaying);
    m_animator.SetMediaLayoutMorph(m_media.hasSession ? 1.0f : 0.0f, true);
    m_animator.InitSwitchState(0, m_config.showTranslation);
    m_animator.InitSwitchState(1, m_autoStart);
    m_animator.InitSwitchState(2, m_config.hoverExpand);
    m_animator.InitSwitchState(3, m_config.hideInFullscreen);
    m_animator.InitSwitchState(4, m_config.coverGlow);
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
    trayCbs.onAutoStartChanged = [this](bool enabled) {
        m_autoStart = enabled;
        m_animator.SetSwitchState(1, m_autoStart);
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
    m_zorder.Initialize(m_window.Hwnd(), m_config.zorderGuard, m_config.hideInFullscreen);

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
    EndReminderEdit(false);
    EndFontScaleEdit(false);
    if (m_hudDragging) {
        m_hudDragging = false;
        ReleaseCapture();
    }
    m_notifService.Stop();
    m_hudService.Stop();
    m_weatherService.Stop();
    m_lyricsService.Stop();
    m_mediaService.Stop();
    m_lyricsRenderer.ClearCache();
    m_zorder.Shutdown();
    m_tray.Shutdown();
    m_notifIconBitmap.Reset();
    m_coverBitmap.Reset();
    m_renderer.Shutdown();
    m_window.Destroy();
}

bool App::HasCollapsedActivity() const {
    return m_media.hasSession;
}

bool App::NeedsFrame() const {
    if (m_windowHiddenForFullscreen) {
        return false;
    }
    return m_dirty || m_animator.IsAnimating() ||
           (!m_zorder.IsHiddenForFullscreen() && m_lyricsRenderer.HasActiveFocusTransition());
}

void App::TransitionTo(NotchState nextState) {
    if (m_state == nextState) {
        return;
    }
    const NotchState prevState = m_state;
    m_state = nextState;
    if (m_state == NotchState::Expanded && prevState != NotchState::Expanded) {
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
        m_transient = TransientMode::None;
        m_animator.SetTransientMode(m_metrics, TransientMode::None);
    }
    if (m_state != NotchState::Expanded) {
        if (m_editingFontScale) {
            EndFontScaleEdit(true);
        }
        if (m_editingReminder) {
            EndReminderEdit(true);
        }
        CloseReminderInfo(false);
        if (m_window.Hwnd()) {
            KillTimer(m_window.Hwnd(), kTimerMediaAutoCollapse);
            KillTimer(m_window.Hwnd(), kTimerMediaMorphLead);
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
        for (int i = 0; i < 5; ++i) {
            m_animator.SetSwitchPressed(i, false);
        }
    }

    m_animator.SetState(m_metrics, m_state, HasCollapsedActivity());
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
}

void App::SwitchPage(int page) {
    page = std::clamp(page, 0, 4);
    if (page == m_activePage) {
        return;
    }
    if (m_editingFontScale) {
        EndFontScaleEdit(true);
    }
    if (m_editingReminder) {
        EndReminderEdit(true);
    }
    if (m_activePage == 3 && page != 3) {
        CloseReminderInfo(true);
    }
    if (m_activePage == 0 && page != 0) {
        m_animator.SetBatteryRingHovered(-1);
        CloseAudioPicker(true);
    }
    m_activePage = page;
    if (m_activePage == 0) {
        m_hudService.RefreshBatteryDevices();
    } else if (m_activePage == 3) {
        SyncRemindersCache();
    } else if (m_activePage == 4) {
        const bool realAutoStart = Config::IsAutoStartEnabled();
        if (realAutoStart != m_autoStart) {
            m_autoStart = realAutoStart;
            m_animator.InitSwitchState(1, m_autoStart);
        }
        FlashSettingsScrollbar();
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

void App::RefreshAudioDevices() {
    m_audioDevices = m_hudService.GetAudioOutputs();
    if (m_audioPickerOpen) {
        const float listViewportH = m_media.hasSession
            ? std::max(1.0f, (m_metrics.expandedHeight - 28.0f) - 26.0f)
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
    const float viewportH = 112.0f;
    const float maxScroll = ComputeRemindersMaxScrollY(m_activeReminders.size(), viewportH);
    m_remindersScrollTarget = std::clamp(m_remindersScrollTarget, 0.0f, maxScroll);
    m_animator.SetRemindersScrollTarget(m_remindersScrollTarget, false);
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
    if (m_editingFontScale) {
        EndFontScaleEdit(true);
    }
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
        if (m_reminderService.Add(pending) != 0) {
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
    const bool prevActivity = HasCollapsedActivity();
    const bool prevSession = m_media.hasSession;
    const bool prevPlaying = m_media.isPlaying;
    m_media = m_mediaService.GetSnapshot();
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
            if (!m_zorder.IsHiddenForFullscreen() && !m_opts.forcedState.has_value()) {
                if (m_audioPickerOpen) {
                    m_audioPickerOpen = false;
                    m_animator.SetAudioPickerOpen(false, false);
                }
                if (m_state != NotchState::Expanded) {
                    m_activePage = 0;
                    m_animator.SetPage(0, m_metrics);
                    m_animator.SetMediaLayoutMorph(0.0f, true);
                    TransitionTo(NotchState::Expanded);
                    m_autoShowcaseExpanded = true;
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
            if (!m_zorder.IsHiddenForFullscreen() && !m_opts.forcedState.has_value()) {
                if (m_state != NotchState::Expanded) {
                    m_activePage = 0;
                    m_animator.SetPage(0, m_metrics);
                    m_animator.SetMediaLayoutMorph(0.0f, true);
                    TransitionTo(NotchState::Expanded);
                    m_autoShowcaseExpanded = true;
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
}

void App::SyncAmbientGlow() {
    if (!m_config.coverGlow) {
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
    if (m_hudActive) {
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

    if (m_zorder.IsHiddenForFullscreen()) {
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
    if (m_zorder.IsHiddenForFullscreen() || m_state == NotchState::Expanded) {
        return;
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
        m_lyricsService.RequestTrack(trackKey, m_media.title, m_media.artist, m_media.durationMs);
        m_lyrics = m_lyricsService.GetSnapshot();
        m_lyricsRenderer.ClearCache();
        m_activeLyricIndex = -1;
        m_snapNextLyricScroll = true;
        UpdateLyricsTimeline(0.0f, true, true);
    } else if (m_lastRequestedDurationMs <= 0 && m_media.durationMs > 0 &&
               m_lyrics.status == LyricsStatus::Empty) {
        m_lastRequestedDurationMs = m_media.durationMs;
        m_lyricsService.RequestTrack(trackKey, m_media.title, m_media.artist, m_media.durationMs);
        m_lyrics = m_lyricsService.GetSnapshot();
    }
}

float App::MeasureCollapsedWidthForText(const std::wstring& text) const {
    auto* dwrite = m_renderer.DWriteFactory();
    const auto& fonts = m_renderer.Fonts();
    if (!dwrite || !fonts.activityLyric || text.empty()) {
        return m_baseActivityWidth;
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
        return m_baseActivityWidth;
    }
    DWRITE_TEXT_METRICS tm{};
    if (FAILED(layout->GetMetrics(&tm))) {
        return m_baseActivityWidth;
    }
    // 8.5 (left pad) + coverSize (~24) + 8.5 (gap) + textW + 12.0 (right pad) + 3.5 (safety)
    const float coverSize = std::clamp(m_metrics.barHeight - 8.0f, 22.5f, 25.0f);
    const float neededW = 32.5f + coverSize + std::ceil(tm.widthIncludingTrailingWhitespace);
    return std::clamp(neededW, m_baseActivityWidth, m_maxActivityWidth);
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
        const float viewportH = std::max(40.0f, m_metrics.expandedHeight - 28.0f);
        m_lyricsRenderer.EnsureLayouts(m_renderer, m_lyrics, rightColW, m_config.showTranslation);
        const float targetScrollY = m_lyricsRenderer.UpdateScrollAndFocus(nextIdx, viewportH, dt, snapScroll);
        m_animator.SetLyricScrollTarget(targetScrollY, snapScroll);
    } else {
        m_lyricsRenderer.ClearCache();
        m_animator.SetLyricScrollTarget(0.0f, true);
    }
}

void App::ApplyTypographyChange() {
    m_renderer.SetTypography(m_config.usePingFang, m_config.fontWeightTier, m_config.fontScalePercent);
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

void App::BeginFontScaleEdit() {
    m_editingFontScale = true;
    m_fontScaleSelectAll = true;
    m_caretVisible = true;
    m_fontScaleEditBuf = std::to_wstring(m_config.fontScalePercent);
    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerCollapseDelay);
        SetTimer(m_window.Hwnd(), kTimerCaretBlink, 530, nullptr);
    }
    m_window.SetInlineInputCapture(true, m_currentShapeScreenRect);
    m_dirty = true;
}

void App::EndFontScaleEdit(bool commit) {
    if (!m_editingFontScale) {
        return;
    }
    m_editingFontScale = false;
    m_fontScaleSelectAll = false;
    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerCaretBlink);
    }
    m_window.SetInlineInputCapture(false, m_currentShapeScreenRect);

    if (commit && !m_fontScaleEditBuf.empty()) {
        const int val = std::clamp(_wtoi(m_fontScaleEditBuf.c_str()), 75, 135);
        if (val != m_config.fontScalePercent) {
            m_config.fontScalePercent = val;
            ApplyTypographyChange();
            Config::Save(m_config);
        }
    }

    if (!m_isMouseInside && !m_opts.forcedState.has_value() && m_state == NotchState::Expanded && m_window.Hwnd()) {
        SetTimer(m_window.Hwnd(), kTimerCollapseDelay, static_cast<UINT>(m_config.collapseDelayMs), nullptr);
    }
    m_dirty = true;
}

void App::FlashSettingsScrollbar() {
    const float viewportH = std::max(40.0f, m_metrics.expandedHeight - 28.0f);
    if (ComputeSettingsMaxScrollY(viewportH) <= 0.5f) {
        return;
    }
    m_animator.SetSettingsScrollbarVisible(true);
    if (m_window.Hwnd()) {
        SetTimer(m_window.Hwnd(), kTimerSettingsScrollbarFade, 850, nullptr);
    }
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

    const bool wantLyricTick =
        m_media.hasSession &&
        m_media.isPlaying &&
        !m_zorder.IsHiddenForFullscreen() &&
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
        !m_zorder.IsHiddenForFullscreen();
    if (wantNotifMarquee && !m_notifMarqueeTimerActive) {
        SetTimer(hwnd, kTimerNotifMarquee, 33, nullptr);
        m_notifMarqueeTimerActive = true;
    } else if (!wantNotifMarquee && m_notifMarqueeTimerActive) {
        KillTimer(hwnd, kTimerNotifMarquee);
        m_notifMarqueeTimerActive = false;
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

void App::UpdateGuardRect() {
    const float centerX = m_renderer.DipWidth() * 0.5f;
    const float scale = m_window.Scale();
    const D2D1_RECT_F curBounds = GetNotchBounds(m_animator.CurrentShape(centerX));

    RECT winRect = m_window.WindowRect();
    RECT shapeScreen{};
    shapeScreen.left = winRect.left + static_cast<LONG>(std::floor(curBounds.left * scale));
    shapeScreen.top = winRect.top;
    shapeScreen.right = winRect.left + static_cast<LONG>(std::ceil(curBounds.right * scale));
    shapeScreen.bottom = winRect.top + static_cast<LONG>(std::ceil(curBounds.bottom * scale));
    m_currentShapeScreenRect = shapeScreen;
    m_zorder.SetShapeScreenRect(shapeScreen);
    m_window.UpdateActiveNotchScreenRect(shapeScreen);
}

void App::ApplyFullscreenState(bool fullscreen) {
    HWND hwnd = m_window.Hwnd();
    if (fullscreen) {
        if (m_editingFontScale) {
            EndFontScaleEdit(false);
        }
        if (m_editingReminder) {
            EndReminderEdit(false);
        }
        CloseReminderInfo(true);
        if (hwnd) {
            KillTimer(hwnd, kTimerHoverDwell);
            KillTimer(hwnd, kTimerCollapseDelay);
            KillTimer(hwnd, kTimerHudDismiss);
            KillTimer(hwnd, kTimerNotifDismiss);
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
            for (int i = 0; i < 5; ++i) {
                m_animator.SetSwitchPressed(i, false);
            }
            m_animator.SetState(m_metrics, m_state, HasCollapsedActivity());
        }
        m_animator.SetFullscreenHidden(true);
        UpdateDynamicTimers();
        m_dirty = true;
    } else {
        if (hwnd) {
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if ((ex & WS_EX_TRANSPARENT) != 0) {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
            }
            if (m_windowHiddenForFullscreen || !IsWindowVisible(hwnd)) {
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                m_windowHiddenForFullscreen = false;
            }
        }
        m_zorder.ForceRaise(L"exit-fullscreen");
        m_animator.SetFullscreenHidden(false);
        m_snapNextLyricScroll = true;
        UpdateDynamicTimers();
        m_dirty = true;
    }
}

void App::Frame() {
    if (m_windowHiddenForFullscreen) {
        m_wasAnimating = false;
        m_dirty = false;
        return;
    }

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const float rawDt = static_cast<float>(now.QuadPart - m_lastFrameQpc) / static_cast<float>(m_qpcFreq);
    m_lastFrameQpc = now.QuadPart;
    // Prevent a 33ms jump on the very first frame after waking up from idle sleep
    const float dt = (rawDt > 0.05f) ? (1.0f / 120.0f) : std::clamp(rawDt, 0.0f, 1.0f / 30.0f);

    UpdateLyricsTimeline(dt, m_snapNextLyricScroll, false);
    m_snapNextLyricScroll = false;

    if (m_animator.IsAnimating()) {
        m_animator.Step(dt);
    }

    const bool nowAnimating = m_animator.IsAnimating();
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

    // Liquid top-edge absorption transform: height retracts to 0 while concave ears flare smoothly into a meniscus
    NotchGeometryParams shape = rawShape;
    if (vis < 0.999f) {
        const float melt = 1.0f - vis;
        shape.width = rawShape.width * (1.0f + 0.055f * melt);
        shape.height = rawShape.height * vis;
        shape.earRadius = rawShape.earRadius * (1.0f + 0.85f * melt);
        shape.bottomRadius = rawShape.bottomRadius * (0.65f + 0.35f * vis);
    }

    auto shapeGeo = CreateNotchGeometry(m_renderer.D2DFactory(), shape);

    const float surfaceAlpha = (vis < 0.07f) ? (vis / 0.07f) : 1.0f;
    const float innerVisFade = std::clamp((vis - 0.24f) / 0.76f, 0.0f, 1.0f);
    const float retractOffsetY = -(1.0f - vis) * (rawShape.height * 0.48f);

    const float contentAlpha = m_animator.ContentAlpha() * innerVisFade;
    const float activityAlpha = m_animator.ActivityAlpha() * innerVisFade;
    const float hudAlpha = m_animator.HudAlpha() * innerVisFade;
    const float notifAlpha = m_animator.NotifAlpha() * innerVisFade;
    const float pageFactor = std::clamp(1.0f - std::fabs(m_animator.PageOffset()), 0.0f, 1.0f);
    const float mediaGlow = m_animator.ContentAlpha() * pageFactor;
    const float notifGlow = m_animator.NotifAlpha() * 0.78f;
    const float glowAlpha = std::max(mediaGlow, notifGlow) * m_animator.Glow() * vis;

    auto bgBrush = m_renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, surfaceAlpha));
    DrawNotchBackground(dc, shapeGeo.Get(), shape, m_animator.GlowColor(), glowAlpha, surfaceAlpha, bgBrush.Get());

    m_hitTargets.clear();

    UiRenderState ui{};
    ui.metrics = &m_metrics;
    ui.media = &m_media;
    ui.coverBitmap = m_coverBitmap.Get();
    ui.activePage = m_activePage;
    ui.pageOffset = m_animator.PageOffset();
    ui.hoveredHit = m_hoveredHit;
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

    ui.usePingFang = m_config.usePingFang;
    ui.hasPingFangFont = m_renderer.Fonts().hasPingFang;
    ui.fontWeightTier = m_config.fontWeightTier;
    ui.fontScalePercent = m_config.fontScalePercent;
    ui.editingFontScale = m_editingFontScale;
    ui.fontScaleSelectAll = m_fontScaleSelectAll;
    ui.caretVisible = m_caretVisible;
    ui.fontScaleEditText = m_fontScaleEditBuf;
    ui.activeReminders = &m_activeReminders;
    ui.scheduledReminders = &m_scheduledReminders;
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
    ui.showTranslation = m_config.showTranslation;
    ui.settingsScrollY = m_animator.SettingsScrollY();
    ui.settingsScrollbarAlpha = m_animator.SettingsScrollbarAlpha();
    for (int i = 0; i < 5; ++i) {
        ui.switchPos[i] = m_animator.SwitchPos(i);
        ui.switchPress[i] = m_animator.SwitchPress(i);
    }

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

    const D2D1_RECT_F shapeBodyRect = D2D1::RectF(
        rawShape.centerX - rawShape.width * 0.5f,
        0.0f,
        rawShape.centerX + rawShape.width * 0.5f,
        rawShape.height
    );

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
        if (std::fabs(retractOffsetY) > 0.05f) {
            dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, retractOffsetY));
        }
        DrawCollapsedActivity(m_renderer, shapeBodyRect, ui, activityAlpha);
        if (std::fabs(retractOffsetY) > 0.05f) {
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
        if (std::fabs(retractOffsetY) > 0.05f) {
            dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, retractOffsetY));
        }
        bool bodyOverflows = false;
        DrawNotificationBanner(m_renderer, shapeBodyRect, ui, notifAlpha, m_hitTargets, bodyOverflows);
        if (bodyOverflows != m_notifBodyOverflows) {
            m_notifBodyOverflows = bodyOverflows;
            UpdateDynamicTimers();
        }
        if (std::fabs(retractOffsetY) > 0.05f) {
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
        if (std::fabs(retractOffsetY) > 0.05f) {
            dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, retractOffsetY));
        }
        DrawHudOverlay(m_renderer, shapeBodyRect, ui, hudAlpha, m_hitTargets, m_hudSliderTrackRect);
        if (std::fabs(retractOffsetY) > 0.05f) {
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
        dc->PopLayer();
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
        if (std::fabs(retractOffsetY) > 0.05f) {
            dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, retractOffsetY));
        }

        // Dynamic per-page carousel sizing (Page 1 expands smoothly to hold paired Calendar + Schedule)
        const float expLeft = centerX - rawShape.width * 0.5f;
        const float expRight = centerX + rawShape.width * 0.5f;
        const D2D1_RECT_F expRect = D2D1::RectF(expLeft, 0.0f, expRight, m_metrics.expandedHeight);

        const float pageStride = m_metrics.MaxExpandedWidth() + 24.0f;

        std::vector<HitTarget> dummyHits;
        for (int p = 0; p < 5; ++p) {
            const float pageW = m_metrics.ExpandedWidthForPage(p);
            const float pageCx = centerX + (static_cast<float>(p) - ui.pageOffset) * pageStride;
            if (std::fabs(pageCx - centerX) >= (rawShape.width * 0.5f + pageW * 0.5f + 8.0f)) {
                continue;
            }
            D2D1_RECT_F pageRect = D2D1::RectF(
                pageCx - pageW * 0.5f + 18.0f,
                11.0f,
                pageCx + pageW * 0.5f - 18.0f,
                m_metrics.expandedHeight - 17.0f
            );
            auto& hitsTarget = (p == m_activePage) ? m_hitTargets : dummyHits;
            switch (p) {
            case 0:
                DrawMediaPage(m_renderer, pageRect, ui, hitsTarget);
                break;
            case 1:
                DrawClockPage(m_renderer, pageRect, ui);
                break;
            case 2:
                DrawFilesPlaceholderPage(m_renderer, pageRect);
                break;
            case 3:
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
            case 4:
                DrawSettingsPage(m_renderer, pageRect, ui, hitsTarget);
                break;
            default:
                break;
            }
        }

        // Bottom floating scale-gradient page dots
        DrawPageIndicator(m_renderer, expRect, ui, m_hitTargets);

        if (std::fabs(retractOffsetY) > 0.05f) {
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
        dc->PopLayer();
    }

    if (!m_renderer.EndFrame()) {
        // Device lost occurred; redraw next tick
        m_dirty = true;
    } else {
        m_dirty = false;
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

    if (m_window.Hwnd()) {
        KillTimer(m_window.Hwnd(), kTimerCollapseDelay);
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

    if (!m_opts.forcedState.has_value() && m_state == NotchState::Collapsed && m_transient == TransientMode::None) {
        TransitionTo(NotchState::Hover);
        if (m_config.hoverExpand && m_window.Hwnd()) {
            SetTimer(m_window.Hwnd(), kTimerHoverDwell, static_cast<UINT>(m_config.hoverDelayMs), nullptr);
        }
    }

    if (m_state == NotchState::Expanded) {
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
    if (m_pressedHit != HitId::None) {
        int idx = ButtonScaleIndex(m_pressedHit);
        if (idx >= 0) {
            m_animator.SetButtonPressed(idx, false, false);
        }
        if (m_pressedHit == HitId::MediaAirPlay) {
            m_animator.SetAirPlayButtonState(false, false);
        }
        int swIdx = SwitchIndexForHit(m_pressedHit);
        if (swIdx >= 0) {
            m_animator.SetSwitchPressed(swIdx, false);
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
    } else if (m_state == NotchState::Expanded && !m_editingFontScale && !m_editingReminder && m_window.Hwnd()) {
        SetTimer(m_window.Hwnd(), kTimerCollapseDelay, static_cast<UINT>(m_config.collapseDelayMs), nullptr);
    }
}

void App::OnLButtonDown(float dipX, float dipY) {
    if (m_zorder.IsHiddenForFullscreen()) {
        return;
    }
    if (m_state != NotchState::Expanded) {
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
    if (m_editingFontScale && hit != HitId::SetFontSizeEdit) {
        EndFontScaleEdit(true);
    }
    if (m_editingReminder && hit != HitId::ReminderNewRow) {
        EndReminderEdit(true);
    }
    if (m_activePage == 0 && m_audioPickerOpen &&
        (hit == HitId::None || hit == HitId::BatteryRingItem)) {
        CloseAudioPicker(false);
    }
    if (m_activePage == 3 && m_infoReminderId != 0 &&
        (hit == HitId::None || hit == HitId::ReminderNewRow)) {
        CloseReminderInfo(false);
    }
    m_pressedHit = hit;
    m_pressedHitPayload = hitPayload;
    int idx = ButtonScaleIndex(hit);
    if (idx >= 0) {
        m_animator.SetButtonPressed(idx, true);
        m_dirty = true;
    }
    if (hit == HitId::MediaAirPlay) {
        m_animator.SetAirPlayButtonState(true, true);
        m_dirty = true;
    }
    int swIdx = SwitchIndexForHit(hit);
    if (swIdx >= 0) {
        m_animator.SetSwitchPressed(swIdx, true);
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
    if (m_state != NotchState::Expanded) {
        return;
    }

    int hitPayload = -1;
    HitId hit = HitTest(dipX, dipY, &hitPayload);
    HitId pressed = m_pressedHit;
    int pressedPayload = m_pressedHitPayload;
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
    int prevSwIdx = SwitchIndexForHit(pressed);
    if (prevSwIdx >= 0) {
        m_animator.SetSwitchPressed(prevSwIdx, false);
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
    case HitId::Tab4: SwitchPage(4); break;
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
    case HitId::SetFontPrev:
    case HitId::SetFontNext:
        if (m_renderer.Fonts().hasPingFang) {
            m_config.usePingFang = !m_config.usePingFang;
            ApplyTypographyChange();
            Config::Save(m_config);
        }
        break;
    case HitId::SetWeightPrev:
        if (m_config.fontWeightTier > 0) {
            --m_config.fontWeightTier;
            ApplyTypographyChange();
            Config::Save(m_config);
        }
        break;
    case HitId::SetWeightNext:
        if (m_config.fontWeightTier < 4) {
            ++m_config.fontWeightTier;
            ApplyTypographyChange();
            Config::Save(m_config);
        }
        break;
    case HitId::SetScalePrev: {
        const int next = std::clamp(((m_config.fontScalePercent - 1) / 5) * 5, 75, 135);
        if (next != m_config.fontScalePercent) {
            m_config.fontScalePercent = next;
            ApplyTypographyChange();
            Config::Save(m_config);
        }
        break;
    }
    case HitId::SetScaleNext: {
        const int next = std::clamp(((m_config.fontScalePercent / 5) + 1) * 5, 75, 135);
        if (next != m_config.fontScalePercent) {
            m_config.fontScalePercent = next;
            ApplyTypographyChange();
            Config::Save(m_config);
        }
        break;
    }
    case HitId::SetFontSizeEdit:
        if (!m_editingFontScale) {
            BeginFontScaleEdit();
        } else {
            m_fontScaleSelectAll = true;
            m_dirty = true;
        }
        break;
    case HitId::SetToggleTranslation:
        m_config.showTranslation = !m_config.showTranslation;
        m_animator.SetSwitchState(0, m_config.showTranslation);
        m_snapNextLyricScroll = true;
        Config::Save(m_config);
        m_dirty = true;
        break;
    case HitId::SetToggleAutoStart: {
        const bool next = !m_autoStart;
        if (Config::SetAutoStartEnabled(next)) {
            m_autoStart = next;
        }
        m_animator.SetSwitchState(1, m_autoStart);
        m_dirty = true;
        break;
    }
    case HitId::SetToggleHoverExpand:
        m_config.hoverExpand = !m_config.hoverExpand;
        m_animator.SetSwitchState(2, m_config.hoverExpand);
        Config::Save(m_config);
        m_dirty = true;
        break;
    case HitId::SetToggleFullscreenHide:
        m_config.hideInFullscreen = !m_config.hideInFullscreen;
        m_zorder.SetHideInFullscreen(m_config.hideInFullscreen);
        m_animator.SetSwitchState(3, m_config.hideInFullscreen);
        Config::Save(m_config);
        m_dirty = true;
        break;
    case HitId::SetToggleCoverGlow:
        m_config.coverGlow = !m_config.coverGlow;
        m_animator.SetSwitchState(4, m_config.coverGlow);
        SyncAmbientGlow();
        Config::Save(m_config);
        m_dirty = true;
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
    if (m_pressedHit != HitId::None) {
        int idx = ButtonScaleIndex(m_pressedHit);
        if (idx >= 0) {
            m_animator.SetButtonPressed(idx, false, false);
        }
        if (m_pressedHit == HitId::MediaAirPlay) {
            m_animator.SetAirPlayButtonState(m_hoveredHit == HitId::MediaAirPlay, false);
        }
        int swIdx = SwitchIndexForHit(m_pressedHit);
        if (swIdx >= 0) {
            m_animator.SetSwitchPressed(swIdx, false);
        }
        m_pressedHit = HitId::None;
        m_pressedHitPayload = -1;
        m_dirty = true;
    }
}

void App::OnRButtonUp(POINT screenPt) {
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
    m_tray.ShowContextMenu(screenPt);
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
    // horizontal wheel / Shift+wheel / cursor over bottom dot strip switches horizontal pages.
    const bool inBottomNavStrip = (dipY >= m_metrics.expandedHeight - 20.0f);
    if (m_activePage == 0 && m_audioPickerOpen && !isHorizontal && !inBottomNavStrip) {
        const float listViewportH = m_media.hasSession
            ? std::max(1.0f, (m_metrics.expandedHeight - 28.0f) - 26.0f)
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
    if (m_activePage == 3 && !isHorizontal && !inBottomNavStrip) {
        const float viewportH = 112.0f;
        const float maxScroll = ComputeRemindersMaxScrollY(m_activeReminders.size(), viewportH);
        const float centerX = m_renderer.DipWidth() * 0.5f;
        const float pageLeft = centerX - m_metrics.ExpandedWidthForPage(3) * 0.5f + 18.0f;
        const bool inChecklist = (dipX >= pageLeft + 88.0f && dipX <= pageLeft + 296.0f);
        if (maxScroll > 0.5f && inChecklist) {
            const float notches = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
            m_remindersScrollTarget = std::clamp(m_remindersScrollTarget - notches * 28.0f, 0.0f, maxScroll);
            m_animator.SetRemindersScrollTarget(m_remindersScrollTarget, false);
            m_dirty = true;
            return;
        }
    }
    if (m_activePage == 4 && !isHorizontal && !inBottomNavStrip) {
        if (m_editingFontScale) {
            EndFontScaleEdit(true);
        }
        const float viewportH = std::max(40.0f, m_metrics.expandedHeight - 28.0f);
        const float maxScroll = ComputeSettingsMaxScrollY(viewportH);
        if (maxScroll > 0.5f) {
            const float notches = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
            m_settingsScrollTarget = std::clamp(m_settingsScrollTarget - notches * 39.5f, 0.0f, maxScroll);
            m_animator.SetSettingsScrollTarget(m_settingsScrollTarget, false);
            FlashSettingsScrollbar();
            m_dirty = true;
        }
        return;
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
        return;
    }
    if (!m_editingFontScale) {
        return;
    }
    // Support full-width digits if user's keyboard produces them
    if (ch >= 0xFF10 && ch <= 0xFF19) {
        ch = static_cast<wchar_t>(L'0' + (ch - 0xFF10));
    }
    if (ch >= L'0' && ch <= L'9') {
        if (m_fontScaleSelectAll) {
            m_fontScaleEditBuf.clear();
            m_fontScaleSelectAll = false;
        }
        if (m_fontScaleEditBuf.size() < 3) {
            m_fontScaleEditBuf.push_back(ch);
            m_caretVisible = true;
            m_dirty = true;
        }
    }
}

void App::OnKeyDown(UINT vk) {
    if (m_editingReminder) {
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
        return;
    }
    if (!m_editingFontScale) {
        return;
    }
    switch (vk) {
    case VK_RETURN:
        EndFontScaleEdit(true);
        break;
    case VK_ESCAPE:
        EndFontScaleEdit(false);
        break;
    case VK_BACK:
    case VK_DELETE:
        if (m_fontScaleSelectAll) {
            m_fontScaleEditBuf.clear();
            m_fontScaleSelectAll = false;
        } else if (!m_fontScaleEditBuf.empty()) {
            m_fontScaleEditBuf.pop_back();
        }
        m_caretVisible = true;
        m_dirty = true;
        break;
    case VK_LEFT:
    case VK_RIGHT:
    case VK_END:
        if (m_fontScaleSelectAll) {
            m_fontScaleSelectAll = false;
            m_caretVisible = true;
            m_dirty = true;
        }
        break;
    case VK_UP:
    case VK_DOWN: {
        int cur = m_fontScaleEditBuf.empty() ? m_config.fontScalePercent : _wtoi(m_fontScaleEditBuf.c_str());
        cur = std::clamp(cur + (vk == VK_UP ? 1 : -1), 75, 135);
        m_fontScaleEditBuf = std::to_wstring(cur);
        m_fontScaleSelectAll = false;
        m_caretVisible = true;
        m_dirty = true;
        break;
    }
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
    if (m_editingFontScale) {
        EndFontScaleEdit(true);
    }
    if (m_editingReminder) {
        EndReminderEdit(true);
    }
}

void App::OnTimer(UINT_PTR timerId) {
    HWND hwnd = m_window.Hwnd();
    switch (timerId) {
    case kTimerHoverDwell:
        if (hwnd) KillTimer(hwnd, kTimerHoverDwell);
        if (!m_opts.forcedState.has_value() && m_isMouseInside && m_state == NotchState::Hover) {
            TransitionTo(NotchState::Expanded);
        }
        break;

    case kTimerCollapseDelay:
        if (hwnd) KillTimer(hwnd, kTimerCollapseDelay);
        if (!m_opts.forcedState.has_value() && !m_isMouseInside && m_state == NotchState::Expanded) {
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
        if (m_state == NotchState::Expanded && m_activePage == 1) {
            m_dirty = true;
        }
        break;

    case kTimerProgress:
    case kTimerActivityBar:
        m_dirty = true;
        break;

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

    case kTimerSettingsScrollbarFade:
        if (hwnd) KillTimer(hwnd, kTimerSettingsScrollbarFade);
        m_animator.SetSettingsScrollbarVisible(false);
        m_dirty = true;
        break;

    case kTimerCaretBlink:
        if ((m_editingFontScale && !m_fontScaleSelectAll) || m_editingReminder) {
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
    switch (m_stressStep % 14) {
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
    case 13: SwitchPage(4); break;
    default: break;
    }
}

} // namespace yland
