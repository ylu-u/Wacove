#pragma once

#include "Animator.h"
#include "Config.h"
#include "DrawerService.h"
#include "Layout.h"
#include "LyricsService.h"
#include "MediaService.h"
#include "NotificationService.h"
#include "NotchWindow.h"
#include "ReminderService.h"
#include "Renderer.h"
#include "SystemHudService.h"
#include "TimerService.h"
#include "TrayIcon.h"
#include "WeatherService.h"
#include "ZOrderGuard.h"
#include "ui/LyricsRenderer.h"
#include "ui/Pages.h"
#include "ui/SettingsWindow.h"

#include <windows.h>

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace yland {

struct LaunchOptions {
    std::optional<NotchState> forcedState;
    int initialPage = 0;
    bool mockMedia = false;
    bool mockMono = false;
    int stressSeconds = 0;
    bool verbose = false;
};

class App {
public:
    App() = default;
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    bool Initialize(HINSTANCE hInst, const LaunchOptions& opts);
    void Shutdown();

    bool NeedsFrame() const;
    void Frame();
    bool RestartRequested() const { return m_restartRequested; }

private:
    void TransitionTo(NotchState nextState);
    void SwitchPage(int page);
    void RefreshMediaState();
    void RefreshLyricsState();
    void RefreshWeatherState();
    void RefreshHudState();
    void RefreshNotificationState();
    void RefreshAudioDevices();
    void RefreshBatteryDevices();
    void RefreshDrawerState();
    void SyncDrawerLayoutWidth();
    void OnClipboardUpdate();
    void ClearDrawerBitmapCacheIfNeeded();
    ID2D1Bitmap1* ResolveDrawerBitmap(uint64_t key, const uint8_t* pixels, uint32_t w, uint32_t h);
    float GetDrawerCardHover(uint64_t id) const;
    ClipCardVisualAnim GetClipCardAnim(uint64_t contentKey, bool isPinned) const;
    int DefaultExpandPage() const;
    void UpdateTransientMode();
    void SyncAmbientGlow();
    void DismissHud();
    void DismissNotification();
    void SyncTimerVisualFlags();
    void DismissTimerFinished();
    void ExpandToTimerPage();
    void NormalizeTimerWheelValue(int col);
    void ApplyHudSliderAtX(float dipX);
    void SyncHudTrackHeight(bool snap);
    float MeasureNotifBannerWidth(const NotificationItem& item) const;
    void EnsureNotifIconBitmap();
    void RequestLyricsIfNeeded();
    void UpdateLyricsTimeline(float dt, bool snapScroll, bool trackChanged);
    float MeasureCollapsedWidthForText(const std::wstring& text) const;
    void ApplyTypographyChange(bool forceReloadSystemFonts = false);
    void OpenSettingsWindow();
    void OnSettingsConfigChanged();
    void CloseAudioPicker(bool snap);
    void SyncRemindersCache();
    void BeginReminderEdit();
    void EndReminderEdit(bool commit);
    void CloseReminderInfo(bool snap = false);
    void CloseScheduleExpand(bool snap = false);
    void EnsureCoverBitmap();
    void UpdateDynamicTimers();
    void ScheduleMinuteClockTimer();
    void UpdateGuardRect();
    void ApplyFullscreenState(bool fullscreen);
    void LaunchDropHelperViaDesktopShell();
    void SetExternalDragPassThrough(bool enabled, int droppedCount = 0);
    void SyncDropHelperGeometry();
    void HandleInboundDragEnter();
    void OnDropBridgeMessage(WPARAM wp, LPARAM lp);
    void SetEdgeDocked(bool docked, bool snap = false);
    void EvaluateMaximizedDockState(bool immediateForHideMode = false);
    int EffectiveEdgeSensitivity() const;
    NotchGeometryParams ComputeEffectiveShape(float centerX) const;

    HitId HitTest(float dipX, float dipY, int* outPayload = nullptr) const;
    void OnMouseMove(float dipX, float dipY);
    void OnMouseLeave();
    void OnLButtonDown(float dipX, float dipY);
    void OnLButtonUp(float dipX, float dipY);
    void OnCancelMode();
    void OnRButtonUp(POINT screenPt);
    void OnMouseWheel(int delta, bool isHorizontal, float dipX, float dipY);
    void OnChar(wchar_t ch);
    void OnKeyDown(UINT vk);
    void OnImeComposition(const std::wstring& comp);
    void OnPasteText(const std::wstring& text);
    void OnOutsideClick();
    void OnTimer(UINT_PTR timerId);
    void OnDisplayChanged(uint32_t pxW, uint32_t pxH, float dpi, HMONITOR mon, const RECT& monRect);
    void OnTaskbarCreated();
    void OnStressTick();

    bool HasCollapsedActivity() const;

    HINSTANCE m_hInst = nullptr;
    LaunchOptions m_opts;
    AppConfig m_config;
    LayoutMetrics m_metrics;

    NotchWindow m_window;
    Renderer m_renderer;
    ZOrderGuard m_zorder;
    TrayIcon m_tray;
    MediaService m_mediaService;
    LyricsService m_lyricsService;
    WeatherService m_weatherService;
    SystemHudService m_hudService;
    NotificationService m_notifService;
    ReminderService m_reminderService;
    DrawerService m_drawerService;
    TimerService m_timerService;
    Animator m_animator;
    LyricsRenderer m_lyricsRenderer;
    SettingsWindow m_settingsWindow;

    NotchState m_state = NotchState::Collapsed;
    int m_activePage = 0;
    bool m_autoStart = false;
    bool m_caretVisible = true;
    RECT m_currentShapeScreenRect{};
    bool m_dirty = true;
    bool m_isMouseInside = false;

    MediaSnapshot m_media;
    LyricsSnapshot m_lyrics;
    WeatherSnapshot m_weather;
    HudSnapshot m_hud;
    NotificationItem m_activeNotif;
    TransientMode m_transient = TransientMode::None;
    bool m_hudActive = false;
    bool m_hudDragging = false;
    D2D1_RECT_F m_hudSliderTrackRect{};
    bool m_notifActive = false;
    int m_notifBurstCount = 1;
    bool m_notifBodyOverflows = false;
    uint64_t m_notifHoverStartMs = 0;
    bool m_notifMarqueeTimerActive = false;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_notifIconBitmap;
    uint64_t m_uploadedNotifSeq = 0;
    uint64_t m_uploadedNotifDeviceGen = 0;
    std::wstring m_lastRequestedTrackKey;
    int64_t m_lastRequestedDurationMs = 0;
    int m_activeLyricIndex = -1;
    std::wstring m_collapsedPrevText;
    std::wstring m_collapsedCurrText;
    float m_baseActivityWidth = 210.0f;
    float m_maxActivityWidth = 320.0f;
    bool m_snapNextLyricScroll = true;

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_coverBitmap;
    uint64_t m_uploadedCoverVersion = 0;
    uint64_t m_uploadedDeviceGen = 0;

    std::vector<HitTarget> m_hitTargets;
    HitId m_hoveredHit = HitId::None;
    HitId m_pressedHit = HitId::None;
    int m_hoveredHitPayload = -1;
    int m_pressedHitPayload = -1;

    std::vector<AudioOutputDevice> m_audioDevices;
    std::vector<BatteryDeviceInfo> m_batteryDevices;
    bool m_audioPickerOpen = false;
    float m_audioPickerScrollTarget = 0.0f;

    std::vector<ReminderItem> m_activeReminders;
    std::vector<ReminderItem> m_scheduledReminders;
    DrawerSnapshot m_drawer;
    uint64_t m_drawerBitmapDeviceGen = 0;
    struct DrawerCardAnim {
        Spring hover;
        bool targetHovered = false;
    };
    struct ClipCardAnim {
        Spring pinMix;
        Spring settleY;
        Spring pinBtnScale;
        Spring hover;
        Spring offsetY;
        Spring floatLift;
        float lastContentY = 0.0f;
        bool hasLastContentY = false;
        bool pendingPinFlight = false;
        bool pinLiftLowering = false;
        float pinLiftTimer = 0.0f;
        bool initialized = false;
        bool lastPinned = false;
        bool targetHovered = false;
    };
    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<ID2D1Bitmap1>> m_drawerBitmaps;
    std::unordered_map<uint64_t, DrawerCardAnim> m_drawerCardAnims;
    std::unordered_map<uint64_t, ClipCardAnim> m_clipCardAnims;
    bool m_drawerHoverAnimating = false;
    bool m_oleDragActive = false;
    bool m_useDropBridge = false;
    HWND m_dropHelperHwnd = nullptr;
    UINT m_wmDropBridge = 0;
    bool m_externalDragPassThrough = false;
    int m_externalDragIdleTicks = 0;
    int m_dropBridgeLaunchRetries = 0;
    RECT m_lastSentTriggerRect{};
    RECT m_lastSentExpandedRect{};
    int m_lastSentAllowed = -1;
    bool m_drawerConfirmClearArmed = false;
    bool m_clipConfirmClearArmed = false;
    uint64_t m_copiedClipFeedbackId = 0;
    float m_drawerScrollTarget = 0.0f;
    float m_clipboardScrollTarget = 0.0f;
    int m_clipRetryCount = 0;
    bool m_dragCandidateActive = false;
    HitId m_dragCandidateHit = HitId::None;
    int m_dragCandidatePayload = -1;
    D2D1_POINT_2F m_dragStartDip{};
    int m_activeReminderCount = 0;
    int m_activeScheduledCount = 0;
    int m_completedHistoryCount = 0;
    float m_remindersScrollTarget = 0.0f;
    bool m_editingReminder = false;
    std::wstring m_reminderEditBuf;
    std::wstring m_reminderImeComp;
    D2D1_POINT_2F m_reminderCaretDip{};
    bool m_reminderCommitTimerActive = false;
    uint64_t m_infoReminderId = 0;
    uint64_t m_lastInfoReminderId = 0;

    int m_selectedCalendarDay = 0;
    std::wstring m_expandedScheduleIso;
    std::wstring m_lastExpandedScheduleIso;
    int m_expandedScheduleItemCount = 0;
    float m_scheduleScrollTarget = 0.0f;

    bool m_initialMediaSynced = false;
    uint64_t m_bootTickMs = 0;
    bool m_armPlayShowcase = false;
    uint64_t m_armPlayShowcaseUntilMs = 0;
    bool m_autoShowcaseExpanded = false;

    int m_wheelAccum = 0;
    uint64_t m_lastPageSwitchMs = 0;

    int64_t m_qpcFreq = 1;
    int64_t m_lastFrameQpc = 0;

    bool m_progressTimerActive = false;
    bool m_activityTimerActive = false;
    bool m_trimTimerActive = false;
    UINT m_timerTickIntervalMs = 0;
    bool m_timerFinishedActive = false;
    bool m_expandToTimerPending = false;
    int m_timerWheelDragCol = -1;
    float m_timerWheelDragStartY = 0.0f;
    float m_timerWheelDragStartVal = 0.0f;
    bool m_timerWheelDragged = false;
    bool m_wasAnimating = false;
    bool m_windowHiddenForFullscreen = false;
    bool m_edgeDocked = false;
    bool m_edgeWakePending = false;

    bool m_hasPendingPlayToggle = false;
    bool m_expectedIsPlaying = false;
    uint64_t m_pendingPlayUntilMs = 0;
    uint64_t m_lastUserPlayClickMs = 0;

    uint64_t m_stressEndTickMs = 0;
    int m_stressStep = 0;
    bool m_restartRequested = false;
};

} // namespace yland
