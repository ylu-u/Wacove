#pragma once

#include "Animator.h"
#include "DrawerService.h"
#include "Layout.h"
#include "LyricsService.h"
#include "MediaService.h"
#include "NotificationService.h"
#include "ReminderService.h"
#include "Renderer.h"
#include "SystemHudService.h"
#include "TimerService.h"
#include "WeatherService.h"
#include "ui/LyricsRenderer.h"

#include <d2d1_1.h>

#include <functional>
#include <string>
#include <vector>

namespace yland {

enum class HitId {
    None = 0,
    Tab0,
    Tab1,
    Tab2,
    Tab3,
    MediaPrev,
    MediaPlayPause,
    MediaNext,
    MediaAirPlay,
    MediaToggleTrans,
    AudioDeviceItem,
    BatteryRingItem,
    ReminderCheck,
    ReminderInfo,
    ReminderDateToday,
    ReminderDateTomorrow,
    ReminderDateDayAfter,
    ReminderDatePrev,
    ReminderDateNext,
    ReminderDateClear,
    ReminderDelete,
    ReminderNewRow,
    TimerWheelHour,
    TimerWheelMin,
    TimerWheelSec,
    TimerCancel,
    TimerStartPause,
    TimerAlertRestart,
    TimerAlertClose,
    TimerIdleRing,
    TimerOrb,
    CalendarDay,
    ScheduleGroupExpand,
    ScheduleGroupCollapse,
    HudIcon,
    HudSlider,
    NotificationBanner,
    DrawerFileCard,
    DrawerRemoveFile,
    DrawerOpenFolder,
    DrawerClearAll,
    ClipboardClearAll,
    ClipboardLiveCard,
    ClipboardLivePin,
    ClipboardPinnedCard,
    ClipboardPinnedUnpin
};

struct ClipCardVisualAnim {
    float rawPinMix = 0.0f;    // unclamped spring value (elastic thumbtack rotation overshoot)
    float settleY = 0.0f;      // -1.8f floating live -> +impulse -> 0.0f grounded
    float pinBtnScale = 1.0f;  // circular pin button elastic pop
    float hoverMix = 0.0f;     // stacked card pop-out spring
    float offsetY = 0.0f;      // FLIP vertical flight delta when pinning/unpinning across sections
    float floatLift = 0.0f;    // 0 -> 1 -> 0 elevated pop while flying up into Pinned section
};

struct HitTarget {
    HitId id = HitId::None;
    D2D1_RECT_F rect{};
    bool isCircle = false;
    int payload = -1;
};

struct UiRenderState {
    const LayoutMetrics* metrics = nullptr;
    const MediaSnapshot* media = nullptr;
    ID2D1Bitmap1* coverBitmap = nullptr;
    int activePage = 0;
    float pageOffset = 0.0f;
    HitId hoveredHit = HitId::None;
    int hoveredHitPayload = -1;
    HitId pressedHit = HitId::None;
    float btnScale[3] = { 1.0f, 1.0f, 1.0f };
    float btnOffsetX[3] = { 0.0f, 0.0f, 0.0f };
    float playMorph = 0.0f;
    float mediaLayoutMorph = 1.0f;
    float audioPickerMix = 0.0f;
    float audioPickerScrollY = 0.0f;
    float airPlayBtnScale = 1.0f;
    const std::vector<AudioOutputDevice>* audioDevices = nullptr;
    int hoveredAudioDeviceIndex = -1;
    const std::vector<BatteryDeviceInfo>* batteryDevices = nullptr;
    int hoveredBatteryIndex = -1;
    float batteryHoverMix[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

    const LyricsSnapshot* lyrics = nullptr;
    const WeatherSnapshot* weather = nullptr;
    LyricsRenderer* lyricsRenderer = nullptr;
    int64_t playbackPosMs = 0;
    int activeLyricIndex = -1;
    float lyricScrollY = 0.0f;
    float collapsedLineSlide = 1.0f;
    std::wstring collapsedPrevText;
    std::wstring collapsedCurrText;
    const LyricLine* collapsedActiveLine = nullptr;

    bool caretVisible = true;

    // Reminders & Page 1 Schedule state
    const std::vector<ReminderItem>* activeReminders = nullptr;
    const std::vector<ReminderItem>* scheduledReminders = nullptr;
    int activeReminderCount = 0;
    float remindersScrollY = 0.0f;
    int hoveredReminderIndex = -1;
    bool editingReminder = false;
    std::wstring reminderEditText;
    std::wstring reminderImeComp;
    uint64_t frameTickMs = 0;
    uint64_t infoReminderId = 0;
    float reminderInfoMix = 0.0f;
    int selectedCalendarDay = 0; // 0 = Today
    int hoveredCalendarDay = 0;
    std::wstring expandedScheduleIso;
    float scheduleExpandMix = 0.0f;
    float scheduleScrollY = 0.0f;
    bool showTranslation = true;

    // Transient HUD overlay (Volume / Brightness)
    HudKind hudKind = HudKind::None;
    float hudValue = 0.0f;
    float hudMuteMix = 0.0f;
    float hudIconShake = 0.0f;
    float hudIconScale = 1.0f;
    float hudTrackH = 5.0f;
    float hudEdgeBounce = 0.0f;

    // Transient Notification banner
    const NotificationItem* notification = nullptr;
    ID2D1Bitmap1* notifIconBitmap = nullptr;
    float notifPop = 1.0f;
    int notifBurstCount = 1;
    bool notifHovered = false;
    float notifHoverSec = 0.0f;

    // File Drawer & Clipboard state (Page 3 + Collapsed indicator)
    const DrawerSnapshot* drawer = nullptr;
    std::function<ID2D1Bitmap1*(uint64_t, const uint8_t*, uint32_t, uint32_t)> resolveDrawerBitmap;
    std::function<float(uint64_t)> getDrawerCardHover;
    std::function<void(uint64_t, float)> onClipCardLayout;
    std::function<struct ClipCardVisualAnim(uint64_t, bool)> getClipCardAnim;
    float dropHighlightMix = 0.0f;
    float drawerDropPulse = 1.0f;
    float drawerScrollX = 0.0f;
    float clipboardScrollY = 0.0f;
    bool clipboardSyncEnabled = true;
    bool drawerConfirmClearArmed = false;
    bool clipConfirmClearArmed = false;
    uint64_t copiedClipFeedbackId = 0;

    // Countdown Timer (Page 2 right module + collapsed ring/orb + alert banner)
    TimerState timerState = TimerState::Idle;
    uint64_t timerRemainingMs = 0;
    uint64_t timerSetupTotalMs = 0;
    float timerRemainingFrac = 0.0f;
    float timerWheelPos[3] = { 0.0f, 10.0f, 0.0f };
    bool showIdleClock = true;
    float timerOrbHover = 0.0f;
};

// Shared typography helper for drawing text with tabular figures when needed
void DrawTextWithTypography(
    ID2D1DeviceContext* dc,
    IDWriteFactory* dwrite,
    const std::wstring& text,
    IDWriteTextFormat* format,
    IDWriteTypography* typography,
    const D2D1_RECT_F& rect,
    ID2D1Brush* brush
);

void DrawTopPageTabs(
    Renderer& renderer,
    const D2D1_RECT_F& expRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
);

float ComputeAudioPickerMaxScrollY(size_t deviceCount, float viewportH);

void DrawMediaPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
);

float ComputeScheduleExpandedMaxScrollY(size_t itemCount, float viewportH);

void DrawClockPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits,
    int* outExpandedItemCount = nullptr
);

void DrawIosTrayIcon(
    ID2D1DeviceContext* dc,
    ID2D1Factory1* factory,
    const D2D1_RECT_F& rect,
    D2D1_COLOR_F color
);

float ComputeDrawerDesiredExpandedWidth(
    const DrawerSnapshot& drawer,
    const LayoutMetrics& metrics
);

float ComputeDrawerMaxScrollX(
    const DrawerSnapshot& drawer,
    float stageWidth
);

float ComputeClipboardMaxScrollY(
    const DrawerSnapshot& drawer,
    float listViewportH
);

void DrawDrawerPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
);

// Single source of truth for the compact right-side Timer module on Page 2
inline constexpr float kTimerModuleLeftOffset = 304.0f;
inline constexpr float kTimerWheelBottomInset = 35.5f;
inline constexpr float kTimerCol0Frac = 0.34f;
inline constexpr float kTimerCol1Frac = 0.39f;

float ComputeRemindersMaxScrollY(size_t activeItemCount, float viewportH);

void DrawRemindersPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits,
    D2D1_POINT_2F* outCaretDip = nullptr
);

void DrawIosTimerRing(
    Renderer& renderer,
    float cx,
    float cy,
    float radius,
    float strokeW,
    float remainingFraction,
    bool paused,
    float alpha
);

void DrawTimerAlertBanner(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits
);

void DrawTimerSatelliteOrb(
    Renderer& renderer,
    const NotchGeometryParams& shape,
    float rawOrbMix,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits
);

void DrawCollapsedActivity(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha
);

void DrawCollapsedIdleClock(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits
);

void DrawHudOverlay(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits,
    D2D1_RECT_F& outSliderTrackRect
);

void DrawNotificationBanner(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits,
    bool& outBodyOverflows
);

} // namespace yland
