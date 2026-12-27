#pragma once

#include "Layout.h"
#include "NotchShape.h"
#include "Spring.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace yland {

enum class NotchState {
    Collapsed,
    Hover,
    Expanded
};

enum class TransientMode {
    None = 0,
    Hud,
    Notification,
    TimerFinished
};

class Animator {
public:
    void Init(const LayoutMetrics& metrics, NotchState state, bool hasActivity, int pageIndex, bool showIdleClock = true) {
        m_state = state;
        m_hasActivity = hasActivity;
        m_showIdleClock = showIdleClock;
        m_activePage = pageIndex;
        m_transient = TransientMode::None;
        const auto target = ComputeTargetShape(metrics, state, hasActivity, m_timerInIdle, m_transient, m_notifWidth, m_activePage);
        m_shapeW.epsilon = 0.016f;
        m_shapeH.epsilon = 0.016f;
        m_bottomR.epsilon = 0.012f;
        m_earR.epsilon = 0.012f;
        m_shapeW.tailCushion = 0.65f;
        m_shapeH.tailCushion = 0.65f;
        m_bottomR.tailCushion = 0.65f;
        m_earR.tailCushion = 0.65f;
        m_shapeW.Snap(target.width);
        m_shapeH.Snap(target.height);
        m_bottomR.Snap(target.bottomRadius);
        m_earR.Snap(target.earRadius);
        m_contentAlpha.epsilon = 0.002f;
        m_activityAlpha.epsilon = 0.002f;
        m_idleClockAlpha.epsilon = 0.002f;
        m_hudAlpha.epsilon = 0.002f;
        m_notifAlpha.epsilon = 0.002f;
        m_timerAlertAlpha.epsilon = 0.002f;
        m_timerOrbMix.epsilon = 0.001f;
        m_timerOrbHover.epsilon = 0.002f;
        m_pageOffset.epsilon = 0.0012f;
        m_pageOffset.tailCushion = 0.45f;
        m_contentAlpha.Snap(state == NotchState::Expanded ? 1.0f : 0.0f);
        m_activityAlpha.Snap((state != NotchState::Expanded && hasActivity) ? 1.0f : 0.0f);
        m_idleClockAlpha.Snap((state != NotchState::Expanded && !hasActivity && (m_showIdleClock || m_timerInIdle)) ? 1.0f : 0.0f);
        m_hudAlpha.Snap(0.0f);
        m_notifAlpha.Snap(0.0f);
        m_timerAlertAlpha.Snap(0.0f);
        m_timerOrbMix.Snap(0.0f);
        m_timerOrbHover.Snap(0.0f);
        for (auto& ws : m_timerWheelPos) {
            ws.epsilon = 0.002f;
        }
        m_timerWheelPos[0].Snap(0.0f);
        m_timerWheelPos[1].Snap(10.0f);
        m_timerWheelPos[2].Snap(0.0f);
        m_hudValue.epsilon = 0.001f;
        m_hudValue.Snap(0.5f);
        m_hudMute.epsilon = 0.002f;
        m_hudMute.Snap(0.0f);
        m_hudIconShake.epsilon = 0.002f;
        m_hudIconShake.Snap(0.0f);
        m_hudIconScale.epsilon = 0.002f;
        m_hudIconScale.Snap(1.0f);
        m_hudTrackH.epsilon = 0.01f;
        m_hudTrackH.Snap(5.0f);
        m_hudEdgeBounce.epsilon = 0.002f;
        m_hudEdgeBounce.Snap(0.0f);
        m_notifPop.epsilon = 0.002f;
        m_notifPop.Snap(1.0f);
        m_notifWidth = 356.0f;
        m_pageOffset.Snap(static_cast<float>(pageIndex));
        for (auto& s : m_btnScale) {
            s.epsilon = 0.002f;
            s.Snap(1.0f);
        }
        for (auto& o : m_btnOffsetX) {
            o.epsilon = 0.02f;
            o.Snap(0.0f);
        }
        m_btnHovered.fill(false);
        m_btnPressed.fill(false);
        m_glow.epsilon = 0.002f;
        m_glowR.epsilon = 0.002f;
        m_glowG.epsilon = 0.002f;
        m_glowB.epsilon = 0.002f;
        m_glow.Snap(0.0f);
        m_glowR.Snap(0.0f);
        m_glowG.Snap(0.0f);
        m_glowB.Snap(0.0f);
        m_playMorph.epsilon = 0.001f;
        m_playMorph.Snap(0.0f);
        m_isPlayingTarget = false;
        m_mediaLayoutMorph.epsilon = 0.002f;
        m_mediaLayoutMorph.Snap(hasActivity ? 1.0f : 0.0f);
        m_audioPickerMix.epsilon = 0.002f;
        m_audioPickerMix.Snap(0.0f);
        m_audioPickerScrollY.epsilon = 0.10f;
        m_audioPickerScrollY.Snap(0.0f);
        m_airPlayBtnScale.epsilon = 0.002f;
        m_airPlayBtnScale.Snap(1.0f);
        for (auto& bh : m_batteryHoverMix) {
            bh.epsilon = 0.002f;
            bh.Snap(0.0f);
        }
        m_lyricScrollY.epsilon = 0.15f;
        m_lyricScrollY.Snap(0.0f);
        m_collapsedLineSlide.epsilon = 0.003f;
        m_collapsedLineSlide.Snap(1.0f);
        m_remindersScrollY.epsilon = 0.10f;
        m_remindersScrollY.Snap(0.0f);
        m_reminderInfoMix.epsilon = 0.002f;
        m_reminderInfoMix.Snap(0.0f);
        m_scheduleExpandMix.epsilon = 0.002f;
        m_scheduleExpandMix.Snap(0.0f);
        m_scheduleScrollY.epsilon = 0.10f;
        m_scheduleScrollY.Snap(0.0f);
        m_visibility.epsilon = 0.0006f;
        m_visibility.tailCushion = 0.50f;
        m_visibility.Snap(1.0f);
        m_fullscreenHidden = false;
        m_dockMix.epsilon = 0.0004f;
        m_dockMix.tailCushion = 0.45f;
        m_dockMix.Snap(0.0f);
        m_dropHighlightMix.epsilon = 0.002f;
        m_dropHighlightMix.Snap(0.0f);
        m_drawerDropPulse.epsilon = 0.002f;
        m_drawerDropPulse.Snap(1.0f);
        m_drawerScrollX.epsilon = 0.10f;
        m_drawerScrollX.Snap(0.0f);
        m_clipboardScrollY.epsilon = 0.10f;
        m_clipboardScrollY.Snap(0.0f);
        m_edgeDocked = false;
        m_bowDrawActive = false;
        m_bowDrawElapsed = 0.0f;
        m_bowDrawDuration = 0.85f;
        m_collapsedWRef = hasActivity ? metrics.activityWidth : metrics.collapsedWidth;
        m_expandedWRef = metrics.ExpandedWidthForPage(m_activePage);
        m_collapsedHRef = metrics.barHeight;
        m_expandedHRef = metrics.expandedHeight;
    }

    void SetGlow(bool on, D2D1_COLOR_F color) {
        if (on) {
            if (m_glow.value < 0.02f) {
                // Currently invisible: snap RGB immediately to avoid sweeping from stale color
                m_glowR.Snap(color.r);
                m_glowG.Snap(color.g);
                m_glowB.Snap(color.b);
            } else {
                m_glowR.SetTarget(color.r, 0.50f, 1.0f);
                m_glowG.SetTarget(color.g, 0.50f, 1.0f);
                m_glowB.SetTarget(color.b, 0.50f, 1.0f);
            }
            m_glow.SetTarget(1.0f, 0.45f, 1.0f);
        } else {
            // Keep RGB unchanged while fading out so hue does not shift during fade
            m_glow.SetTarget(0.0f, 0.35f, 1.0f);
        }
    }

    void SetState(const LayoutMetrics& metrics, NotchState newState, bool hasActivity) {
        m_state = newState;
        m_hasActivity = hasActivity;
        ApplyShapeAndOverlayTargets(metrics);
    }

    void SetTransientMode(const LayoutMetrics& metrics, TransientMode mode) {
        if (m_transient == mode) {
            return;
        }
        m_transient = mode;
        ApplyShapeAndOverlayTargets(metrics);
    }

    void SetShowIdleClock(bool show) {
        if (m_showIdleClock == show) {
            return;
        }
        m_showIdleClock = show;
        const bool visible = (m_state != NotchState::Expanded &&
                              m_transient == TransientMode::None &&
                              !m_hasActivity &&
                              (m_showIdleClock || m_timerInIdle));
        m_idleClockAlpha.SetTarget(visible ? 1.0f : 0.0f, visible ? 0.22f : 0.14f, 1.0f);
    }

    void SetTimerCollapsedFlags(const LayoutMetrics& metrics, bool activeInIdle, bool showOrb) {
        const bool idleWChanged = (m_timerInIdle != activeInIdle);
        m_timerInIdle = activeInIdle;
        m_timerOrbMix.SetTarget(showOrb ? 1.0f : 0.0f, showOrb ? 0.36f : 0.27f, showOrb ? 0.72f : 0.88f);
        if (idleWChanged && m_state != NotchState::Expanded && m_transient == TransientMode::None) {
            ApplyShapeAndOverlayTargets(metrics);
        } else if (m_state != NotchState::Expanded && m_transient == TransientMode::None) {
            const bool visible = (!m_hasActivity && (m_showIdleClock || m_timerInIdle));
            m_idleClockAlpha.SetTarget(visible ? 1.0f : 0.0f, visible ? 0.22f : 0.14f, 1.0f);
        }
    }

    void SetTimerOrbHovered(bool hovered) {
        if (m_timerOrbHovered == hovered) {
            return;
        }
        m_timerOrbHovered = hovered;
        m_timerOrbHover.SetTarget(hovered ? 1.0f : 0.0f, 0.22f, 0.74f);
    }

    void SetTimerWheelTarget(int col, float target, bool snap, bool tracking = false) {
        if (col < 0 || col >= 3) return;
        if (snap) {
            m_timerWheelPos[col].Snap(target);
        } else if (tracking) {
            m_timerWheelPos[col].TrackTarget(target, 0.08f, 0.96f);
        } else {
            m_timerWheelPos[col].SetTarget(target, 0.28f, 0.84f);
        }
    }

    void ShiftTimerWheelValue(int col, float delta) {
        if (col < 0 || col >= 3) return;
        m_timerWheelPos[col].value += delta;
        m_timerWheelPos[col].target += delta;
    }

    float TimerWheelPos(int col) const {
        return (col >= 0 && col < 3) ? m_timerWheelPos[col].value : 0.0f;
    }

    float TimerWheelTarget(int col) const {
        return (col >= 0 && col < 3) ? m_timerWheelPos[col].target : 0.0f;
    }

    void SetHudValue(float value, bool snap) {
        value = std::clamp(value, 0.0f, 1.0f);
        if (snap) {
            m_hudValue.Snap(value);
        } else {
            m_hudValue.SetTarget(value, 0.13f, 0.88f);
        }
    }

    void SetHudMuted(bool muted, bool snap) {
        const float t = muted ? 1.0f : 0.0f;
        if (snap) {
            m_hudMute.Snap(t);
            m_hudIconScale.Snap(1.0f);
            m_hudIconShake.Snap(0.0f);
        } else {
            m_hudMute.SetTarget(t, 0.32f, 0.84f);
        }
    }

    void SetHudTrackHeight(float h, bool snap) {
        h = std::clamp(h, 3.8f, 7.6f);
        if (snap) {
            m_hudTrackH.Snap(h);
        } else {
            m_hudTrackH.SetTarget(h, 0.22f, 0.80f);
        }
    }

    void TriggerHudMuteShake(bool muted) {
        if (muted) {
            // Tactile Apple mute dip + refined damped bell sway
            m_hudIconScale.Snap(0.86f);
            m_hudIconScale.SetTarget(1.0f, 0.34f, 0.52f);
            m_hudIconShake.SetTarget(0.0f, 0.34f, 0.42f);
            m_hudIconShake.velocity += 10.5f;
        } else {
            // Upbeat unmute pop as acoustic waves ripple outward
            m_hudIconScale.Snap(0.90f);
            m_hudIconScale.SetTarget(1.0f, 0.30f, 0.46f);
            m_hudIconScale.velocity += 2.2f;
            m_hudIconShake.SetTarget(0.0f, 0.28f, 0.56f);
            m_hudIconShake.velocity -= 6.5f;
        }
    }

    void TriggerHudEdgeBounce(int dir) {
        if (dir == 0) return;
        m_hudEdgeBounce.SetTarget(0.0f, 0.24f, 0.52f);
        m_hudEdgeBounce.velocity += static_cast<float>(dir) * 14.0f;
    }

    void TriggerNotifPop() {
        m_notifPop.Snap(0.0f);
        m_notifPop.SetTarget(1.0f, 0.36f, 0.68f);
    }

    void TriggerNotifSoftRefresh() {
        m_notifPop.Snap(0.58f);
        m_notifPop.SetTarget(1.0f, 0.28f, 0.78f);
    }

    void SetNotifWidth(const LayoutMetrics& metrics, float w) {
        const float maxW = std::min(404.0f, std::max(300.0f, metrics.expandedWidth - 28.0f));
        m_notifWidth = std::clamp(w, 318.0f, maxW);
        if (m_state != NotchState::Expanded && m_transient == TransientMode::Notification) {
            m_shapeW.SetTarget(m_notifWidth, 0.34f, 0.78f);
        }
    }

    void SetActivityWidth(const LayoutMetrics& metrics) {
        m_collapsedWRef = m_hasActivity ? metrics.activityWidth : metrics.collapsedWidth;
        if (!m_hasActivity || m_transient != TransientMode::None) {
            return;
        }
        if (m_state == NotchState::Collapsed) {
            m_shapeW.SetTarget(metrics.activityWidth, 0.38f, 0.86f);
        } else if (m_state == NotchState::Hover) {
            if (!m_bowDrawActive) {
                m_shapeW.SetTarget(metrics.activityWidth + 14.0f, 0.34f, 0.82f);
            }
        }
    }

    void SetLyricScrollTarget(float y, bool snap) {
        if (snap) {
            m_lyricScrollY.Snap(y);
        } else {
            m_lyricScrollY.SetTarget(y, 0.42f, 0.86f);
        }
    }

    void TriggerCollapsedLineTransition() {
        m_collapsedLineSlide.Snap(0.0f);
        m_collapsedLineSlide.SetTarget(1.0f, 0.26f, 0.88f);
    }

    void SetFullscreenHidden(bool hidden) {
        if (m_fullscreenHidden == hidden) {
            return;
        }
        m_fullscreenHidden = hidden;
        if (hidden) {
            m_bowDrawActive = false;
            m_bowDrawElapsed = 0.0f;
            // Smooth critically-damped liquid absorption into top screen edge (zero rebound)
            m_visibility.SetTarget(0.0f, 0.34f, 0.94f);
        } else {
            // Organic macOS liquid emergence down from top screen edge
            m_visibility.SetTarget(1.0f, 0.42f, 0.78f);
        }
    }

    void BeginBowDraw(float durationSec = 0.85f) {
        m_bowDrawActive = true;
        m_bowDrawElapsed = 0.0f;
        m_bowDrawDuration = std::max(durationSec, 0.25f);
    }

    void SetEdgeDocked(bool docked, bool snap = false) {
        if (m_edgeDocked == docked && !snap) {
            return;
        }
        m_edgeDocked = docked;
        if (docked) {
            m_bowDrawActive = false;
            m_bowDrawElapsed = 0.0f;
        }
        const float target = docked ? 1.0f : 0.0f;
        if (snap) {
            m_dockMix.Snap(target);
        } else if (docked) {
            // Smooth liquid capillary absorption upward into top screen bezel
            m_dockMix.SetTarget(1.0f, 0.38f, 0.88f);
        } else {
            // iOS Dynamic Island fluid liquid drop bloom downward from top bezel
            m_dockMix.SetTarget(0.0f, 0.38f, 0.77f);
        }
    }

    void SetRemindersScrollTarget(float y, bool snap = false) {
        if (snap) {
            m_remindersScrollY.Snap(y);
        } else {
            m_remindersScrollY.SetTarget(y, 0.28f, 0.86f);
        }
    }

    void SetReminderInfoOpen(bool open, bool snap = false) {
        const float target = open ? 1.0f : 0.0f;
        if (snap) {
            m_reminderInfoMix.Snap(target);
        } else if (open) {
            m_reminderInfoMix.SetTarget(1.0f, 0.30f, 0.80f);
        } else {
            m_reminderInfoMix.SetTarget(0.0f, 0.22f, 0.90f);
        }
    }

    void PulseReminderInfoSwitch() {
        m_reminderInfoMix.Snap(std::min(m_reminderInfoMix.value, 0.68f));
        m_reminderInfoMix.SetTarget(1.0f, 0.24f, 0.78f);
    }

    void SetScheduleExpandOpen(bool open, bool snap = false) {
        const float target = open ? 1.0f : 0.0f;
        if (snap) {
            m_scheduleExpandMix.Snap(target);
        } else {
            // Silky critically-damped physical displacement spring (zero bounce jitter)
            m_scheduleExpandMix.SetTarget(target, 0.34f, 0.90f);
        }
    }

    void SetScheduleScrollTarget(float y, bool snap = false) {
        if (snap) {
            m_scheduleScrollY.Snap(y);
        } else {
            m_scheduleScrollY.SetTarget(y, 0.24f, 0.88f);
        }
    }

    void SetPage(int pageIndex, const LayoutMetrics& metrics) {
        m_activePage = pageIndex;
        m_pageOffset.SetTarget(static_cast<float>(pageIndex), 0.35f, 0.85f);
        if (m_state == NotchState::Expanded) {
            m_expandedWRef = metrics.ExpandedWidthForPage(m_activePage);
            m_shapeW.SetTarget(m_expandedWRef, 0.40f, 0.80f);
        }
    }

    void SnapPage(int pageIndex, const LayoutMetrics& metrics) {
        m_activePage = pageIndex;
        m_pageOffset.Snap(static_cast<float>(pageIndex));
        m_expandedWRef = metrics.ExpandedWidthForPage(m_activePage);
        if (m_state == NotchState::Expanded) {
            m_shapeW.Snap(m_expandedWRef);
        }
    }

    void UpdateExpandedPageWidth(const LayoutMetrics& metrics) {
        m_expandedWRef = metrics.ExpandedWidthForPage(m_activePage);
        if (m_state == NotchState::Expanded) {
            m_shapeW.SetTarget(m_expandedWRef, 0.40f, 0.80f);
        }
    }

    void SetDropHighlight(bool active, bool snap = false) {
        const float target = active ? 1.0f : 0.0f;
        if (snap) {
            m_dropHighlightMix.Snap(target);
        } else {
            m_dropHighlightMix.SetTarget(target, 0.22f, 0.82f);
        }
    }

    void TriggerDrawerDropPulse() {
        m_drawerDropPulse.Snap(0.0f);
        m_drawerDropPulse.SetTarget(1.0f, 0.34f, 0.64f);
    }

    void SetDrawerScrollX(float x, bool snap = false) {
        if (snap) {
            m_drawerScrollX.Snap(x);
        } else {
            m_drawerScrollX.SetTarget(x, 0.26f, 0.88f);
        }
    }

    void SetClipboardScrollY(float y, bool snap = false) {
        if (snap) {
            m_clipboardScrollY.Snap(y);
        } else {
            m_clipboardScrollY.SetTarget(y, 0.26f, 0.88f);
        }
    }

    void SetButtonHovered(int idx, bool hovered) {
        if (idx < 0 || idx >= static_cast<int>(m_btnScale.size())) {
            return;
        }
        if (m_btnHovered[idx] == hovered) {
            return;
        }
        m_btnHovered[idx] = hovered;
        if (!m_btnPressed[idx]) {
            if (hovered) {
                m_btnScale[idx].SetTarget(1.12f, 0.24f, 0.62f);
            } else {
                m_btnScale[idx].SetTarget(1.0f, 0.26f, 0.72f);
            }
        }
    }

    void SetButtonPressed(int idx, bool pressed, bool celebrateRelease = true) {
        if (idx < 0 || idx >= static_cast<int>(m_btnScale.size())) {
            return;
        }
        if (m_btnPressed[idx] == pressed) {
            return;
        }
        m_btnPressed[idx] = pressed;
        if (pressed) {
            m_btnScale[idx].SetTarget(0.76f, 0.14f, 0.80f);
        } else {
            const float releaseTarget = m_btnHovered[idx] ? 1.12f : 1.0f;
            if (celebrateRelease) {
                m_btnScale[idx].SetTarget(releaseTarget, 0.30f, 0.46f);
                m_btnScale[idx].velocity += 2.2f;
            } else {
                m_btnScale[idx].SetTarget(releaseTarget, 0.24f, 0.78f);
            }
        }
    }

    void TriggerButtonNudge(int idx, float direction) {
        if (idx < 0 || idx >= static_cast<int>(m_btnOffsetX.size())) {
            return;
        }
        m_btnOffsetX[idx].SetTarget(0.0f, 0.30f, 0.52f);
        m_btnOffsetX[idx].velocity += direction * 45.0f;
    }

    void InitPlayState(bool isPlaying) {
        m_isPlayingTarget = isPlaying;
        m_playMorph.Snap(isPlaying ? 1.0f : 0.0f);
    }

    void SetPlaying(bool isPlaying, bool externalPulse = false) {
        if (m_isPlayingTarget == isPlaying) {
            return;
        }
        m_isPlayingTarget = isPlaying;
        m_playMorph.SetTarget(isPlaying ? 1.0f : 0.0f, 0.32f, 0.84f);
        if (externalPulse && !m_btnPressed[1]) {
            const float restTarget = m_btnHovered[1] ? 1.12f : 1.0f;
            m_btnScale[1].SetTarget(restTarget, 0.30f, 0.48f);
            m_btnScale[1].velocity += 1.6f;
        }
    }

    void SetMediaLayoutMorph(float target, bool snap = false) {
        target = std::clamp(target, 0.0f, 1.0f);
        if (snap) {
            m_mediaLayoutMorph.Snap(target);
        } else {
            // Unhurried, weighty Apple morph (~0.95s) so every scale/displacement beat reads clearly
            m_mediaLayoutMorph.SetTarget(target, 0.88f, 0.90f);
        }
    }

    void SetAudioPickerOpen(bool open, bool snap = false) {
        const float target = open ? 1.0f : 0.0f;
        if (snap) {
            m_audioPickerMix.Snap(target);
        } else {
            m_audioPickerMix.SetTarget(target, 0.34f, 0.82f);
        }
    }

    void SetAudioPickerScrollTarget(float y, bool snap = false) {
        if (snap) {
            m_audioPickerScrollY.Snap(y);
        } else {
            m_audioPickerScrollY.SetTarget(y, 0.28f, 0.86f);
        }
    }

    void SetAirPlayButtonState(bool hovered, bool pressed) {
        if (pressed) {
            m_airPlayBtnScale.SetTarget(0.86f, 0.14f, 0.82f);
        } else if (hovered) {
            m_airPlayBtnScale.SetTarget(1.08f, 0.24f, 0.68f);
        } else {
            m_airPlayBtnScale.SetTarget(1.0f, 0.26f, 0.76f);
        }
    }

    void SetBatteryRingHovered(int hoveredIndex) {
        for (int i = 0; i < 4; ++i) {
            const bool active = (i == hoveredIndex);
            m_batteryHoverMix[static_cast<size_t>(i)].SetTarget(
                active ? 1.0f : 0.0f,
                active ? 0.28f : 0.30f,
                active ? 0.84f : 0.86f
            );
        }
    }

    float BatteryHoverMix(int idx) const {
        if (idx < 0 || idx >= 4) return 0.0f;
        return std::clamp(m_batteryHoverMix[static_cast<size_t>(idx)].value, 0.0f, 1.0f);
    }

    void Step(float dt) {
        if (m_bowDrawActive && m_state == NotchState::Hover && m_transient == TransientMode::None) {
            m_bowDrawElapsed = std::min(m_bowDrawElapsed + dt, m_bowDrawDuration);
            const float bow = EvalBowTension();
            m_shapeW.TrackTarget(m_collapsedWRef + 24.0f * bow, 0.13f, 0.95f);
            m_shapeH.TrackTarget(m_collapsedHRef + 6.2f * bow, 0.13f, 0.95f);
            m_bottomR.TrackTarget(13.0f + 2.3f * bow, 0.13f, 0.95f);
            m_earR.TrackTarget(8.0f + 1.3f * bow, 0.13f, 0.95f);
        }
        m_shapeW.Step(dt);
        m_shapeH.Step(dt);
        m_bottomR.Step(dt);
        m_earR.Step(dt);

        if (m_state == NotchState::Expanded) {
            UpdateContentAlphaTarget();
        }
        m_contentAlpha.Step(dt);
        m_activityAlpha.Step(dt);
        m_idleClockAlpha.Step(dt);
        m_hudAlpha.Step(dt);
        m_notifAlpha.Step(dt);
        m_timerAlertAlpha.Step(dt);
        m_timerOrbMix.Step(dt);
        m_timerOrbHover.Step(dt);
        for (auto& ws : m_timerWheelPos) {
            ws.Step(dt);
        }
        m_hudValue.Step(dt);
        m_hudMute.Step(dt);
        m_hudIconShake.Step(dt);
        m_hudIconScale.Step(dt);
        m_hudTrackH.Step(dt);
        m_hudEdgeBounce.Step(dt);
        m_notifPop.Step(dt);
        m_pageOffset.Step(dt);
        for (auto& s : m_btnScale) {
            s.Step(dt);
        }
        for (auto& o : m_btnOffsetX) {
            o.Step(dt);
        }
        m_glow.Step(dt);
        m_glowR.Step(dt);
        m_glowG.Step(dt);
        m_glowB.Step(dt);
        m_playMorph.Step(dt);
        m_mediaLayoutMorph.Step(dt);
        m_audioPickerMix.Step(dt);
        m_audioPickerScrollY.Step(dt);
        m_airPlayBtnScale.Step(dt);
        for (auto& bh : m_batteryHoverMix) {
            bh.Step(dt);
        }
        m_lyricScrollY.Step(dt);
        m_collapsedLineSlide.Step(dt);
        m_remindersScrollY.Step(dt);
        m_reminderInfoMix.Step(dt);
        m_scheduleExpandMix.Step(dt);
        m_scheduleScrollY.Step(dt);
        m_visibility.Step(dt);
        m_dockMix.Step(dt);
        m_dropHighlightMix.Step(dt);
        m_drawerDropPulse.Step(dt);
        m_drawerScrollX.Step(dt);
        m_clipboardScrollY.Step(dt);
    }

    void SnapAll() {
        m_bowDrawActive = false;
        m_bowDrawElapsed = 0.0f;
        m_shapeW.Snap(m_shapeW.target);
        m_shapeH.Snap(m_shapeH.target);
        m_bottomR.Snap(m_bottomR.target);
        m_earR.Snap(m_earR.target);
        if (m_state == NotchState::Expanded) {
            UpdateContentAlphaTarget();
        }
        m_contentAlpha.Snap(m_contentAlpha.target);
        m_activityAlpha.Snap(m_activityAlpha.target);
        m_idleClockAlpha.Snap(m_idleClockAlpha.target);
        m_hudAlpha.Snap(m_hudAlpha.target);
        m_notifAlpha.Snap(m_notifAlpha.target);
        m_timerAlertAlpha.Snap(m_timerAlertAlpha.target);
        m_timerOrbMix.Snap(m_timerOrbMix.target);
        m_timerOrbHover.Snap(m_timerOrbHover.target);
        for (auto& ws : m_timerWheelPos) {
            ws.Snap(ws.target);
        }
        m_hudValue.Snap(m_hudValue.target);
        m_hudMute.Snap(m_hudMute.target);
        m_hudIconShake.Snap(m_hudIconShake.target);
        m_hudIconScale.Snap(m_hudIconScale.target);
        m_hudTrackH.Snap(m_hudTrackH.target);
        m_hudEdgeBounce.Snap(m_hudEdgeBounce.target);
        m_notifPop.Snap(m_notifPop.target);
        m_pageOffset.Snap(m_pageOffset.target);
        for (auto& s : m_btnScale) {
            s.Snap(s.target);
        }
        for (auto& o : m_btnOffsetX) {
            o.Snap(o.target);
        }
        m_glow.Snap(m_glow.target);
        m_glowR.Snap(m_glowR.target);
        m_glowG.Snap(m_glowG.target);
        m_glowB.Snap(m_glowB.target);
        m_playMorph.Snap(m_playMorph.target);
        m_mediaLayoutMorph.Snap(m_mediaLayoutMorph.target);
        m_audioPickerMix.Snap(m_audioPickerMix.target);
        m_audioPickerScrollY.Snap(m_audioPickerScrollY.target);
        m_airPlayBtnScale.Snap(m_airPlayBtnScale.target);
        for (auto& bh : m_batteryHoverMix) {
            bh.Snap(bh.target);
        }
        m_lyricScrollY.Snap(m_lyricScrollY.target);
        m_collapsedLineSlide.Snap(m_collapsedLineSlide.target);
        m_remindersScrollY.Snap(m_remindersScrollY.target);
        m_reminderInfoMix.Snap(m_reminderInfoMix.target);
        m_scheduleExpandMix.Snap(m_scheduleExpandMix.target);
        m_scheduleScrollY.Snap(m_scheduleScrollY.target);
        m_visibility.Snap(m_visibility.target);
        m_dockMix.Snap(m_dockMix.target);
        m_dropHighlightMix.Snap(m_dropHighlightMix.target);
        m_drawerDropPulse.Snap(m_drawerDropPulse.target);
        m_drawerScrollX.Snap(m_drawerScrollX.target);
        m_clipboardScrollY.Snap(m_clipboardScrollY.target);
    }

    bool IsAnimating() const {
        if (m_bowDrawActive && m_bowDrawElapsed < m_bowDrawDuration) {
            return true;
        }
        if (!m_shapeW.IsSettled() || !m_shapeH.IsSettled() ||
            !m_bottomR.IsSettled() || !m_earR.IsSettled() ||
            !m_contentAlpha.IsSettled() || !m_activityAlpha.IsSettled() ||
            !m_idleClockAlpha.IsSettled() ||
            !m_hudAlpha.IsSettled() || !m_notifAlpha.IsSettled() ||
            !m_timerAlertAlpha.IsSettled() || !m_timerOrbMix.IsSettled() ||
            !m_timerOrbHover.IsSettled() ||
            !m_timerWheelPos[0].IsSettled() || !m_timerWheelPos[1].IsSettled() || !m_timerWheelPos[2].IsSettled() ||
            !m_hudValue.IsSettled() || !m_hudMute.IsSettled() ||
            !m_hudIconShake.IsSettled() || !m_hudIconScale.IsSettled() ||
            !m_hudTrackH.IsSettled() || !m_hudEdgeBounce.IsSettled() ||
            !m_notifPop.IsSettled() ||
            !m_pageOffset.IsSettled() || !m_glow.IsSettled() ||
            !m_glowR.IsSettled() || !m_glowG.IsSettled() || !m_glowB.IsSettled() ||
            !m_playMorph.IsSettled() || !m_mediaLayoutMorph.IsSettled() ||
            !m_audioPickerMix.IsSettled() || !m_audioPickerScrollY.IsSettled() ||
            !m_airPlayBtnScale.IsSettled() || !m_lyricScrollY.IsSettled() ||
            !m_collapsedLineSlide.IsSettled() || !m_remindersScrollY.IsSettled() ||
            !m_reminderInfoMix.IsSettled() || !m_scheduleExpandMix.IsSettled() ||
            !m_scheduleScrollY.IsSettled() ||
            !m_visibility.IsSettled() ||
            !m_dockMix.IsSettled() ||
            !m_dropHighlightMix.IsSettled() ||
            !m_drawerDropPulse.IsSettled() ||
            !m_drawerScrollX.IsSettled() ||
            !m_clipboardScrollY.IsSettled()) {
            return true;
        }
        for (const auto& bh : m_batteryHoverMix) {
            if (!bh.IsSettled()) return true;
        }
        if (m_state == NotchState::Expanded && m_contentAlpha.target < 0.99f) {
            return true;
        }
        for (const auto& s : m_btnScale) {
            if (!s.IsSettled()) {
                return true;
            }
        }
        for (const auto& o : m_btnOffsetX) {
            if (!o.IsSettled()) {
                return true;
            }
        }
        return false;
    }

    NotchGeometryParams CurrentShape(float centerX) const {
        NotchGeometryParams p{};
        p.centerX = centerX;
        p.width = m_shapeW.value;
        p.height = m_shapeH.value;
        p.bottomRadius = m_bottomR.value;
        p.earRadius = m_earR.value;
        return p;
    }

    NotchGeometryParams TargetShape(float centerX) const {
        NotchGeometryParams p{};
        p.centerX = centerX;
        p.width = m_shapeW.target;
        p.height = m_shapeH.target;
        p.bottomRadius = m_bottomR.target;
        p.earRadius = m_earR.target;
        return p;
    }

    float ContentAlpha() const { return std::clamp(m_contentAlpha.value, 0.0f, 1.0f); }
    float ActivityAlpha() const { return std::clamp(m_activityAlpha.value, 0.0f, 1.0f); }
    float IdleClockAlpha() const { return std::clamp(m_idleClockAlpha.value, 0.0f, 1.0f); }
    float HudAlpha() const { return std::clamp(m_hudAlpha.value, 0.0f, 1.0f); }
    float NotifAlpha() const { return std::clamp(m_notifAlpha.value, 0.0f, 1.0f); }
    float TimerAlertAlpha() const { return std::clamp(m_timerAlertAlpha.value, 0.0f, 1.0f); }
    float RawTimerOrbMix() const { return m_timerOrbMix.value; }
    float TimerOrbHover() const { return std::clamp(m_timerOrbHover.value, 0.0f, 1.0f); }
    float HudValue() const { return std::clamp(m_hudValue.value, 0.0f, 1.0f); }
    float HudMuteMix() const { return std::clamp(m_hudMute.value, 0.0f, 1.0f); }
    float HudIconShake() const { return m_hudIconShake.value; }
    float HudIconScale() const { return m_hudIconScale.value; }
    float HudTrackH() const { return m_hudTrackH.value; }
    float HudEdgeBounce() const { return m_hudEdgeBounce.value; }
    float NotifPop() const { return m_notifPop.value; }
    float PageOffset() const { return m_pageOffset.value; }
    float Glow() const { return std::clamp(m_glow.value, 0.0f, 1.0f); }
    D2D1_COLOR_F GlowColor() const {
        return D2D1::ColorF(
            std::clamp(m_glowR.value, 0.0f, 1.0f),
            std::clamp(m_glowG.value, 0.0f, 1.0f),
            std::clamp(m_glowB.value, 0.0f, 1.0f),
            1.0f
        );
    }
    float ButtonScale(int idx) const {
        if (idx < 0 || idx >= static_cast<int>(m_btnScale.size())) {
            return 1.0f;
        }
        return m_btnScale[idx].value;
    }
    float ButtonOffsetX(int idx) const {
        if (idx < 0 || idx >= static_cast<int>(m_btnOffsetX.size())) {
            return 0.0f;
        }
        return m_btnOffsetX[idx].value;
    }
    float PlayMorph() const { return m_playMorph.value; }
    bool IsPlayingTarget() const { return m_isPlayingTarget; }
    float MediaLayoutMorph() const { return std::clamp(m_mediaLayoutMorph.value, 0.0f, 1.0f); }
    float AudioPickerMix() const { return std::clamp(m_audioPickerMix.value, 0.0f, 1.0f); }
    float AudioPickerScrollY() const { return m_audioPickerScrollY.value; }
    float AirPlayBtnScale() const { return m_airPlayBtnScale.value; }
    float LyricScrollY() const { return m_lyricScrollY.value; }
    float CollapsedLineSlide() const { return std::clamp(m_collapsedLineSlide.value, 0.0f, 1.0f); }
    float RemindersScrollY() const { return m_remindersScrollY.value; }
    float ReminderInfoMix() const { return std::clamp(m_reminderInfoMix.value, 0.0f, 1.0f); }
    float ScheduleExpandMix() const { return std::clamp(m_scheduleExpandMix.value, 0.0f, 1.0f); }
    float ScheduleScrollY() const { return m_scheduleScrollY.value; }
    float Visibility() const { return std::clamp(m_visibility.value, 0.0f, 1.0f); }
    bool IsFullscreenHiddenTarget() const { return m_fullscreenHidden; }
    float DockedMix() const { return std::clamp(m_dockMix.value, 0.0f, 1.0f); }
    float RawDockedMix() const { return m_dockMix.value; }
    bool IsEdgeDockedTarget() const { return m_edgeDocked; }
    float DropHighlightMix() const { return std::clamp(m_dropHighlightMix.value, 0.0f, 1.0f); }
    float DrawerDropPulse() const { return m_drawerDropPulse.value; }
    float DrawerScrollX() const { return m_drawerScrollX.value; }
    float ClipboardScrollY() const { return m_clipboardScrollY.value; }

private:
    float EvalBowTension() const {
        constexpr float kLeadSec = 0.12f;
        const float drawSpan = std::max(m_bowDrawDuration - kLeadSec, 0.10f);
        const float tau = std::clamp((m_bowDrawElapsed - kLeadSec) / drawSpan, 0.0f, 1.0f);
        if (tau <= 0.0f) {
            return 0.0f;
        }
        constexpr float kK = 7.5f;
        const float invDenom = 1.0f / std::log(1.0f + kK);
        return std::clamp(std::log(1.0f + kK * std::pow(tau, 1.20f)) * invDenom, 0.0f, 1.0f);
    }

    void ApplyShapeAndOverlayTargets(const LayoutMetrics& metrics) {
        const float releasedBow = (m_bowDrawActive && (m_state != NotchState::Hover || m_transient != TransientMode::None))
            ? EvalBowTension()
            : 0.0f;
        if (m_state != NotchState::Hover || m_transient != TransientMode::None) {
            m_bowDrawActive = false;
            m_bowDrawElapsed = 0.0f;
        }

        m_collapsedWRef = m_hasActivity
            ? metrics.activityWidth
            : (metrics.collapsedWidth + (m_timerInIdle ? 28.0f : 0.0f));
        m_expandedWRef = metrics.ExpandedWidthForPage(m_activePage);
        m_collapsedHRef = metrics.barHeight;
        m_expandedHRef = metrics.expandedHeight;

        const auto target = ComputeTargetShape(metrics, m_state, m_hasActivity, m_timerInIdle, m_transient, m_notifWidth, m_activePage);

        if (m_state == NotchState::Expanded) {
            m_shapeW.SetTarget(target.width, 0.41f, 0.79f);
            m_shapeH.SetTarget(target.height, 0.44f, 0.80f);
            m_bottomR.SetTarget(target.bottomRadius, 0.42f, 0.80f);
            m_earR.SetTarget(target.earRadius, 0.41f, 0.80f);
            if (releasedBow > 0.15f) {
                m_shapeW.velocity = std::max(m_shapeW.velocity, 0.0f) + 135.0f * releasedBow;
                m_shapeH.velocity = std::max(m_shapeH.velocity, 0.0f) + 70.0f * releasedBow;
            }
            m_activityAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_idleClockAlpha.SetTarget(0.0f, 0.12f, 1.0f);
            m_hudAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_notifAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_timerAlertAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            UpdateContentAlphaTarget();
        } else if (m_transient == TransientMode::TimerFinished) {
            m_shapeW.SetTarget(target.width, 0.36f, 0.70f);
            m_shapeH.SetTarget(target.height, 0.38f, 0.74f);
            m_bottomR.SetTarget(target.bottomRadius, 0.36f, 0.74f);
            m_earR.SetTarget(target.earRadius, 0.36f, 0.74f);
            m_contentAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_activityAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_idleClockAlpha.SetTarget(0.0f, 0.12f, 1.0f);
            m_hudAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_notifAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_timerAlertAlpha.SetTarget(1.0f, 0.20f, 1.0f);
        } else if (m_transient == TransientMode::Hud) {
            m_shapeW.SetTarget(target.width, 0.30f, 0.76f);
            m_shapeH.SetTarget(target.height, 0.30f, 0.80f);
            m_bottomR.SetTarget(target.bottomRadius, 0.30f, 0.80f);
            m_earR.SetTarget(target.earRadius, 0.30f, 0.80f);
            m_contentAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_activityAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_idleClockAlpha.SetTarget(0.0f, 0.12f, 1.0f);
            m_notifAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_timerAlertAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_hudAlpha.SetTarget(1.0f, 0.18f, 1.0f);
        } else if (m_transient == TransientMode::Notification) {
            m_shapeW.SetTarget(target.width, 0.38f, 0.72f);
            m_shapeH.SetTarget(target.height, 0.42f, 0.74f);
            m_bottomR.SetTarget(target.bottomRadius, 0.38f, 0.74f);
            m_earR.SetTarget(target.earRadius, 0.38f, 0.74f);
            m_contentAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_activityAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_idleClockAlpha.SetTarget(0.0f, 0.12f, 1.0f);
            m_hudAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_timerAlertAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_notifAlpha.SetTarget(1.0f, 0.22f, 1.0f);
        } else if (m_state == NotchState::Hover) {
            if (m_bowDrawActive) {
                const float bow = EvalBowTension();
                m_shapeW.TrackTarget(m_collapsedWRef + 24.0f * bow, 0.13f, 0.95f);
                m_shapeH.TrackTarget(m_collapsedHRef + 6.2f * bow, 0.13f, 0.95f);
                m_bottomR.TrackTarget(13.0f + 2.3f * bow, 0.13f, 0.95f);
                m_earR.TrackTarget(8.0f + 1.3f * bow, 0.13f, 0.95f);
            } else {
                m_shapeW.SetTarget(target.width, 0.30f, 0.60f);
                m_shapeH.SetTarget(target.height, 0.30f, 0.60f);
                m_bottomR.SetTarget(target.bottomRadius, 0.30f, 0.65f);
                m_earR.SetTarget(target.earRadius, 0.30f, 0.65f);
            }
            m_contentAlpha.SetTarget(0.0f, 0.15f, 1.0f);
            m_hudAlpha.SetTarget(0.0f, 0.16f, 1.0f);
            m_notifAlpha.SetTarget(0.0f, 0.16f, 1.0f);
            m_timerAlertAlpha.SetTarget(0.0f, 0.16f, 1.0f);
            m_activityAlpha.SetTarget(m_hasActivity ? 1.0f : 0.0f, 0.25f, 1.0f);
            m_idleClockAlpha.SetTarget((!m_hasActivity && (m_showIdleClock || m_timerInIdle)) ? 1.0f : 0.0f, 0.22f, 1.0f);
        } else {
            m_shapeW.SetTarget(target.width, 0.37f, 0.86f);
            m_shapeH.SetTarget(target.height, 0.38f, 0.86f);
            m_bottomR.SetTarget(target.bottomRadius, 0.37f, 0.86f);
            m_earR.SetTarget(target.earRadius, 0.37f, 0.86f);
            m_contentAlpha.SetTarget(0.0f, 0.15f, 1.0f);
            m_hudAlpha.SetTarget(0.0f, 0.18f, 1.0f);
            m_notifAlpha.SetTarget(0.0f, 0.18f, 1.0f);
            m_timerAlertAlpha.SetTarget(0.0f, 0.16f, 1.0f);
            m_activityAlpha.SetTarget(m_hasActivity ? 1.0f : 0.0f, 0.25f, 1.0f);
            m_idleClockAlpha.SetTarget((!m_hasActivity && (m_showIdleClock || m_timerInIdle)) ? 1.0f : 0.0f, 0.22f, 1.0f);
        }
    }

    static NotchGeometryParams ComputeTargetShape(
        const LayoutMetrics& m,
        NotchState state,
        bool hasActivity,
        bool timerInIdle,
        TransientMode transient,
        float notifWidth,
        int activePage
    ) {
        NotchGeometryParams p{};
        if (state == NotchState::Expanded) {
            p.width = m.ExpandedWidthForPage(activePage);
            p.height = m.expandedHeight;
            p.bottomRadius = 26.0f;
            p.earRadius = 13.5f;
        } else if (transient == TransientMode::TimerFinished) {
            p.width = 258.0f;
            p.height = 46.0f;
            p.bottomRadius = 23.0f;
            p.earRadius = 11.0f;
        } else if (transient == TransientMode::Hud) {
            p.width = 246.0f;
            p.height = std::max(m.barHeight + 2.0f, 34.0f);
            p.bottomRadius = 14.0f;
            p.earRadius = 8.5f;
        } else if (transient == TransientMode::Notification) {
            const float maxW = std::min(404.0f, std::max(300.0f, m.expandedWidth - 28.0f));
            p.width = std::clamp(notifWidth, 318.0f, maxW);
            p.height = 58.0f;
            p.bottomRadius = 22.0f;
            p.earRadius = 10.5f;
        } else if (state == NotchState::Hover) {
            float baseW = hasActivity ? m.activityWidth : (m.collapsedWidth + (timerInIdle ? 28.0f : 0.0f));
            p.width = baseW + 14.0f;
            p.height = m.barHeight + 3.0f;
            p.bottomRadius = 14.0f;
            p.earRadius = 8.5f;
        } else {
            p.width = hasActivity ? m.activityWidth : (m.collapsedWidth + (timerInIdle ? 28.0f : 0.0f));
            p.height = m.barHeight;
            p.bottomRadius = 13.0f;
            p.earRadius = 8.0f;
        }
        return p;
    }

    void UpdateContentAlphaTarget() {
        const float denomH = std::max(m_expandedHRef - m_collapsedHRef, 1.0f);
        const float progressH = (m_shapeH.value - m_collapsedHRef) / denomH;
        const float denomW = m_expandedWRef - m_collapsedWRef;
        const float progressW = (denomW > 40.0f)
            ? ((m_shapeW.value - m_collapsedWRef) / denomW)
            : progressH;
        if (std::min(progressH, progressW) >= 0.56f) {
            m_contentAlpha.SetTarget(1.0f, 0.24f, 1.0f);
        } else {
            m_contentAlpha.SetTarget(0.0f, 0.15f, 1.0f);
        }
    }

    NotchState m_state = NotchState::Collapsed;
    TransientMode m_transient = TransientMode::None;
    int m_activePage = 0;
    bool m_hasActivity = false;
    bool m_showIdleClock = true;
    bool m_timerInIdle = false;
    bool m_timerOrbHovered = false;
    float m_collapsedWRef = 156.0f;
    float m_expandedWRef = 480.0f;
    float m_collapsedHRef = 32.0f;
    float m_expandedHRef = 148.0f;

    Spring m_shapeW;
    Spring m_shapeH;
    Spring m_bottomR;
    Spring m_earR;
    Spring m_contentAlpha;
    Spring m_activityAlpha;
    Spring m_idleClockAlpha;
    Spring m_hudAlpha;
    Spring m_notifAlpha;
    Spring m_timerAlertAlpha;
    Spring m_timerOrbMix;
    Spring m_timerOrbHover;
    std::array<Spring, 3> m_timerWheelPos;
    Spring m_hudValue;
    Spring m_hudMute;
    Spring m_hudIconShake;
    Spring m_hudIconScale;
    Spring m_hudTrackH;
    Spring m_hudEdgeBounce;
    Spring m_notifPop;
    float m_notifWidth = 356.0f;
    Spring m_pageOffset;
    std::array<Spring, 3> m_btnScale;
    std::array<Spring, 3> m_btnOffsetX;
    std::array<bool, 3> m_btnHovered{};
    std::array<bool, 3> m_btnPressed{};
    Spring m_glow;
    Spring m_glowR;
    Spring m_glowG;
    Spring m_glowB;
    Spring m_playMorph;
    bool m_isPlayingTarget = false;
    Spring m_mediaLayoutMorph;
    Spring m_audioPickerMix;
    Spring m_audioPickerScrollY;
    Spring m_airPlayBtnScale;
    std::array<Spring, 4> m_batteryHoverMix;
    Spring m_lyricScrollY;
    Spring m_collapsedLineSlide;
    Spring m_remindersScrollY;
    Spring m_reminderInfoMix;
    Spring m_scheduleExpandMix;
    Spring m_scheduleScrollY;
    Spring m_visibility;
    bool m_fullscreenHidden = false;
    Spring m_dockMix;
    bool m_edgeDocked = false;
    bool m_bowDrawActive = false;
    float m_bowDrawElapsed = 0.0f;
    float m_bowDrawDuration = 0.85f;
    Spring m_dropHighlightMix;
    Spring m_drawerDropPulse;
    Spring m_drawerScrollX;
    Spring m_clipboardScrollY;
};

} // namespace yland
