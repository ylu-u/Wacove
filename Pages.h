#pragma once

#include "Animator.h"
#include "Layout.h"
#include "LyricsService.h"
#include "MediaService.h"
#include "NotificationService.h"
#include "ReminderService.h"
#include "Renderer.h"
#include "SystemHudService.h"
#include "WeatherService.h"
#include "ui/LyricsRenderer.h"

#include <d2d1_1.h>

#include <string>
#include <vector>

namespace yland {

enum class HitId {
    None = 0,
    Tab0,
    Tab1,
    Tab2,
    Tab3,
    Tab4,
    MediaPrev,
    MediaPlayPause,
    MediaNext,
    MediaAirPlay,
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
    SetFontPrev,
    SetFontNext,
    SetWeightPrev,
    SetWeightNext,
    SetScalePrev,
    SetScaleNext,
    SetFontSizeEdit,
    SetToggleTranslation,
    SetToggleAutoStart,
    SetToggleHoverExpand,
    SetToggleFullscreenHide,
    SetToggleCoverGlow,
    HudIcon,
    HudSlider,
    NotificationBanner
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

    bool usePingFang = true;
    bool hasPingFangFont = false;
    int fontWeightTier = 3;
    int fontScalePercent = 100;
    bool editingFontScale = false;
    bool fontScaleSelectAll = false;
    bool caretVisible = true;
    std::wstring fontScaleEditText;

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
    bool showTranslation = true;
    float settingsScrollY = 0.0f;
    float settingsScrollbarAlpha = 0.0f;
    float switchPos[5] = { 1.0f, 0.0f, 1.0f, 1.0f, 1.0f };
    float switchPress[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };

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

void DrawPageIndicator(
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

void DrawClockPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state
);

void DrawFilesPlaceholderPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect
);

float ComputeRemindersMaxScrollY(size_t activeItemCount, float viewportH);

void DrawRemindersPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits,
    D2D1_POINT_2F* outCaretDip = nullptr
);

float ComputeSettingsMaxScrollY(float viewportH);

void DrawSettingsPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
);

void DrawCollapsedActivity(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha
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
