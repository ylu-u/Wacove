#pragma once

#include "Layout.h"
#include "NotchShape.h"
#include "Spring.h"

#include <algorithm>
#include <array>

namespace yland {

enum class NotchState {
    Collapsed,
    Hover,
    Expanded
};

enum class TransientMode {
    None = 0,
    Hud,
    Notification
};

class Animator {
public:
    void Init(const LayoutMetrics& metrics, NotchState state, bool hasActivity, int pageIndex) {
        m_state = state;
        m_hasActivity = hasActivity;
        m_activePage = pageIndex;
        m_transient = TransientMode::None;
        const auto target = ComputeTargetShape(metrics, state, hasActivity, m_transient, m_notifWidth, m_activePage);
        m_shapeW.Snap(target.width);
        m_shapeH.Snap(target.height);
        m_bottomR.Snap(target.bottomRadius);
        m_earR.Snap(target.earRadius);
        m_contentAlpha.epsilon = 0.002f;
        m_activityAlpha.epsilon = 0.002f;
        m_hudAlpha.epsilon = 0.002f;
        m_notifAlpha.epsilon = 0.002f;
        m_pageOffset.epsilon = 0.002f;
        m_contentAlpha.Snap(state == NotchState::Expanded ? 1.0f : 0.0f);
        m_activityAlpha.Snap((state != NotchState::Expanded && hasActivity) ? 1.0f : 0.0f);
        m_hudAlpha.Snap(0.0f);
        m_notifAlpha.Snap(0.0f);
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
        for (auto& sw : m_switchPos) {
            sw.epsilon = 0.002f;
            sw.Snap(0.0f);
        }
        for (auto& swp : m_switchPress) {
            swp.epsilon = 0.003f;
            swp.Snap(0.0f);
        }
        m_settingsScrollY.epsilon = 0.10f;
        m_settingsScrollY.Snap(0.0f);
        m_settingsScrollbarAlpha.epsilon = 0.003f;
        m_settingsScrollbarAlpha.Snap(0.0f);
        m_remindersScrollY.epsilon = 0.10f;
        m_remindersScrollY.Snap(0.0f);
        m_reminderInfoMix.epsilon = 0.002f;
        m_reminderInfoMix.Snap(0.0f);
        m_visibility.epsilon = 0.002f;
        m_visibility.Snap(1.0f);
        m_fullscreenHidden = false;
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
            m_shapeW.SetTarget(metrics.activityWidth + 14.0f, 0.34f, 0.82f);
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

    void InitSwitchState(int idx, bool on) {
        if (idx < 0 || idx >= static_cast<int>(m_switchPos.size())) {
            return;
        }
        m_switchPos[idx].Snap(on ? 1.0f : 0.0f);
        m_switchPress[idx].Snap(0.0f);
    }

    void SetSwitchState(int idx, bool on) {
        if (idx < 0 || idx >= static_cast<int>(m_switchPos.size())) {
            return;
        }
        m_switchPos[idx].SetTarget(on ? 1.0f : 0.0f, 0.26f, 0.76f);
    }

    void SetSwitchPressed(int idx, bool pressed) {
        if (idx < 0 || idx >= static_cast<int>(m_switchPress.size())) {
            return;
        }
        if (pressed) {
            m_switchPress[idx].SetTarget(1.0f, 0.14f, 0.86f);
        } else {
            m_switchPress[idx].SetTarget(0.0f, 0.22f, 0.72f);
        }
    }

    void SetSettingsScrollTarget(float y, bool snap = false) {
        if (snap) {
            m_settingsScrollY.Snap(y);
        } else {
            m_settingsScrollY.SetTarget(y, 0.28f, 0.86f);
        }
    }

    void SetSettingsScrollbarVisible(bool visible) {
        if (visible) {
            m_settingsScrollbarAlpha.SetTarget(1.0f, 0.16f, 1.0f);
        } else {
            m_settingsScrollbarAlpha.SetTarget(0.0f, 0.36f, 1.0f);
        }
    }

    void SetFullscreenHidden(bool hidden) {
        if (m_fullscreenHidden == hidden) {
            return;
        }
        m_fullscreenHidden = hidden;
        if (hidden) {
            // Smooth critically-damped liquid absorption into top screen edge (zero rebound)
            m_visibility.SetTarget(0.0f, 0.34f, 0.94f);
        } else {
            // Organic macOS liquid emergence down from top screen edge
            m_visibility.SetTarget(1.0f, 0.42f, 0.78f);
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

    void SetPage(int pageIndex, const LayoutMetrics& metrics) {
        m_activePage = pageIndex;
        m_pageOffset.SetTarget(static_cast<float>(pageIndex), 0.35f, 0.86f);
        if (m_state == NotchState::Expanded) {
            m_expandedWRef = metrics.ExpandedWidthForPage(m_activePage);
            m_shapeW.SetTarget(m_expandedWRef, 0.42f, 0.78f);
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
        m_shapeW.Step(dt);
        m_shapeH.Step(dt);
        m_bottomR.Step(dt);
        m_earR.Step(dt);

        if (m_state == NotchState::Expanded) {
            UpdateContentAlphaTarget();
        }
        m_contentAlpha.Step(dt);
        m_activityAlpha.Step(dt);
        m_hudAlpha.Step(dt);
        m_notifAlpha.Step(dt);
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
        for (auto& sw : m_switchPos) {
            sw.Step(dt);
        }
        for (auto& swp : m_switchPress) {
            swp.Step(dt);
        }
        m_settingsScrollY.Step(dt);
        m_settingsScrollbarAlpha.Step(dt);
        m_remindersScrollY.Step(dt);
        m_reminderInfoMix.Step(dt);
        m_visibility.Step(dt);
    }

    void SnapAll() {
        m_shapeW.Snap(m_shapeW.target);
        m_shapeH.Snap(m_shapeH.target);
        m_bottomR.Snap(m_bottomR.target);
        m_earR.Snap(m_earR.target);
        if (m_state == NotchState::Expanded) {
            UpdateContentAlphaTarget();
        }
        m_contentAlpha.Snap(m_contentAlpha.target);
        m_activityAlpha.Snap(m_activityAlpha.target);
        m_hudAlpha.Snap(m_hudAlpha.target);
        m_notifAlpha.Snap(m_notifAlpha.target);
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
        for (auto& sw : m_switchPos) {
            sw.Snap(sw.target);
        }
        for (auto& swp : m_switchPress) {
            swp.Snap(swp.target);
        }
        m_settingsScrollY.Snap(m_settingsScrollY.target);
        m_settingsScrollbarAlpha.Snap(m_settingsScrollbarAlpha.target);
        m_remindersScrollY.Snap(m_remindersScrollY.target);
        m_reminderInfoMix.Snap(m_reminderInfoMix.target);
        m_visibility.Snap(m_visibility.target);
    }

    bool IsAnimating() const {
        if (!m_shapeW.IsSettled() || !m_shapeH.IsSettled() ||
            !m_bottomR.IsSettled() || !m_earR.IsSettled() ||
            !m_contentAlpha.IsSettled() || !m_activityAlpha.IsSettled() ||
            !m_hudAlpha.IsSettled() || !m_notifAlpha.IsSettled() ||
            !m_hudValue.IsSettled() || !m_hudMute.IsSettled() ||
            !m_hudIconShake.IsSettled() || !m_hudIconScale.IsSettled() ||
            !m_hudTrackH.IsSettled() || !m_hudEdgeBounce.IsSettled() ||
            !m_notifPop.IsSettled() ||
            !m_pageOffset.IsSettled() || !m_glow.IsSettled() ||
            !m_glowR.IsSettled() || !m_glowG.IsSettled() || !m_glowB.IsSettled() ||
            !m_playMorph.IsSettled() || !m_mediaLayoutMorph.IsSettled() ||
            !m_audioPickerMix.IsSettled() || !m_audioPickerScrollY.IsSettled() ||
            !m_airPlayBtnScale.IsSettled() || !m_lyricScrollY.IsSettled() ||
            !m_collapsedLineSlide.IsSettled() || !m_settingsScrollY.IsSettled() ||
            !m_settingsScrollbarAlpha.IsSettled() || !m_remindersScrollY.IsSettled() ||
            !m_reminderInfoMix.IsSettled() || !m_visibility.IsSettled()) {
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
        for (const auto& sw : m_switchPos) {
            if (!sw.IsSettled()) {
                return true;
            }
        }
        for (const auto& swp : m_switchPress) {
            if (!swp.IsSettled()) {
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
    float HudAlpha() const { return std::clamp(m_hudAlpha.value, 0.0f, 1.0f); }
    float NotifAlpha() const { return std::clamp(m_notifAlpha.value, 0.0f, 1.0f); }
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
    float SwitchPos(int idx) const {
        if (idx < 0 || idx >= static_cast<int>(m_switchPos.size())) return 0.0f;
        return m_switchPos[idx].value;
    }
    float SwitchPress(int idx) const {
        if (idx < 0 || idx >= static_cast<int>(m_switchPress.size())) return 0.0f;
        return m_switchPress[idx].value;
    }
    float SettingsScrollY() const { return m_settingsScrollY.value; }
    float SettingsScrollbarAlpha() const { return std::clamp(m_settingsScrollbarAlpha.value, 0.0f, 1.0f); }
    float RemindersScrollY() const { return m_remindersScrollY.value; }
    float ReminderInfoMix() const { return std::clamp(m_reminderInfoMix.value, 0.0f, 1.0f); }
    float Visibility() const { return std::clamp(m_visibility.value, 0.0f, 1.0f); }
    bool IsFullscreenHiddenTarget() const { return m_fullscreenHidden; }

private:
    void ApplyShapeAndOverlayTargets(const LayoutMetrics& metrics) {
        m_collapsedWRef = m_hasActivity ? metrics.activityWidth : metrics.collapsedWidth;
        m_expandedWRef = metrics.ExpandedWidthForPage(m_activePage);
        m_collapsedHRef = metrics.barHeight;
        m_expandedHRef = metrics.expandedHeight;

        const auto target = ComputeTargetShape(metrics, m_state, m_hasActivity, m_transient, m_notifWidth, m_activePage);

        if (m_state == NotchState::Expanded) {
            m_shapeW.SetTarget(target.width, 0.42f, 0.72f);
            m_shapeH.SetTarget(target.height, 0.48f, 0.74f);
            m_bottomR.SetTarget(target.bottomRadius, 0.44f, 0.74f);
            m_earR.SetTarget(target.earRadius, 0.42f, 0.74f);
            m_activityAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_hudAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_notifAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            UpdateContentAlphaTarget();
        } else if (m_transient == TransientMode::Hud) {
            m_shapeW.SetTarget(target.width, 0.30f, 0.76f);
            m_shapeH.SetTarget(target.height, 0.30f, 0.80f);
            m_bottomR.SetTarget(target.bottomRadius, 0.30f, 0.80f);
            m_earR.SetTarget(target.earRadius, 0.30f, 0.80f);
            m_contentAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_activityAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_notifAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_hudAlpha.SetTarget(1.0f, 0.18f, 1.0f);
        } else if (m_transient == TransientMode::Notification) {
            m_shapeW.SetTarget(target.width, 0.38f, 0.72f);
            m_shapeH.SetTarget(target.height, 0.42f, 0.74f);
            m_bottomR.SetTarget(target.bottomRadius, 0.38f, 0.74f);
            m_earR.SetTarget(target.earRadius, 0.38f, 0.74f);
            m_contentAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_activityAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_hudAlpha.SetTarget(0.0f, 0.14f, 1.0f);
            m_notifAlpha.SetTarget(1.0f, 0.22f, 1.0f);
        } else if (m_state == NotchState::Hover) {
            m_shapeW.SetTarget(target.width, 0.30f, 0.60f);
            m_shapeH.SetTarget(target.height, 0.30f, 0.60f);
            m_bottomR.SetTarget(target.bottomRadius, 0.30f, 0.65f);
            m_earR.SetTarget(target.earRadius, 0.30f, 0.65f);
            m_contentAlpha.SetTarget(0.0f, 0.15f, 1.0f);
            m_hudAlpha.SetTarget(0.0f, 0.16f, 1.0f);
            m_notifAlpha.SetTarget(0.0f, 0.16f, 1.0f);
            m_activityAlpha.SetTarget(m_hasActivity ? 1.0f : 0.0f, 0.25f, 1.0f);
        } else {
            m_shapeW.SetTarget(target.width, 0.38f, 0.90f);
            m_shapeH.SetTarget(target.height, 0.38f, 0.90f);
            m_bottomR.SetTarget(target.bottomRadius, 0.38f, 0.90f);
            m_earR.SetTarget(target.earRadius, 0.38f, 0.90f);
            m_contentAlpha.SetTarget(0.0f, 0.15f, 1.0f);
            m_hudAlpha.SetTarget(0.0f, 0.18f, 1.0f);
            m_notifAlpha.SetTarget(0.0f, 0.18f, 1.0f);
            m_activityAlpha.SetTarget(m_hasActivity ? 1.0f : 0.0f, 0.25f, 1.0f);
        }
    }

    static NotchGeometryParams ComputeTargetShape(
        const LayoutMetrics& m,
        NotchState state,
        bool hasActivity,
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
            float baseW = hasActivity ? m.activityWidth : m.collapsedWidth;
            p.width = baseW + 14.0f;
            p.height = m.barHeight + 3.0f;
            p.bottomRadius = 14.0f;
            p.earRadius = 8.5f;
        } else {
            p.width = hasActivity ? m.activityWidth : m.collapsedWidth;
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
        if (std::min(progressH, progressW) >= 0.58f) {
            m_contentAlpha.SetTarget(1.0f, 0.25f, 1.0f);
        } else {
            m_contentAlpha.SetTarget(0.0f, 0.15f, 1.0f);
        }
    }

    NotchState m_state = NotchState::Collapsed;
    TransientMode m_transient = TransientMode::None;
    int m_activePage = 0;
    bool m_hasActivity = false;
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
    Spring m_hudAlpha;
    Spring m_notifAlpha;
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
    std::array<Spring, 5> m_switchPos;
    std::array<Spring, 5> m_switchPress;
    Spring m_settingsScrollY;
    Spring m_settingsScrollbarAlpha;
    Spring m_remindersScrollY;
    Spring m_reminderInfoMix;
    Spring m_visibility;
    bool m_fullscreenHidden = false;
};

} // namespace yland
