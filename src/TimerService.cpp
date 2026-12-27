#include "TimerService.h"

#include <algorithm>

namespace yland {

namespace {

int PositiveMod(int v, int m) {
    const int r = v % m;
    return (r < 0) ? (r + m) : r;
}

} // namespace

int TimerService::SetupValue(int col) const {
    switch (col) {
    case 0: return m_setupH;
    case 1: return m_setupM;
    case 2: return m_setupS;
    default: return 0;
    }
}

void TimerService::SetSetupValue(int col, int rawValue) {
    switch (col) {
    case 0: m_setupH = PositiveMod(rawValue, 24); break;
    case 1: m_setupM = PositiveMod(rawValue, 60); break;
    case 2: m_setupS = PositiveMod(rawValue, 60); break;
    default: break;
    }
}

uint64_t TimerService::SetupTotalMs() const {
    const uint64_t sec =
        static_cast<uint64_t>(m_setupH) * 3600ull +
        static_cast<uint64_t>(m_setupM) * 60ull +
        static_cast<uint64_t>(m_setupS);
    return sec * 1000ull;
}

void TimerService::Start(uint64_t nowMs) {
    const uint64_t dur = SetupTotalMs();
    if (dur == 0) {
        return;
    }
    m_lastDurationMs = dur;
    m_totalMs = dur;
    m_endTickMs = nowMs + dur;
    m_pausedRemainingMs = dur;
    m_state = TimerState::Running;
}

void TimerService::Pause(uint64_t nowMs) {
    if (m_state != TimerState::Running) {
        return;
    }
    m_pausedRemainingMs = (m_endTickMs > nowMs) ? (m_endTickMs - nowMs) : 0;
    m_state = TimerState::Paused;
}

void TimerService::Resume(uint64_t nowMs) {
    if (m_state != TimerState::Paused) {
        return;
    }
    if (m_pausedRemainingMs == 0) {
        m_state = TimerState::Finished;
        return;
    }
    m_endTickMs = nowMs + m_pausedRemainingMs;
    m_state = TimerState::Running;
}

void TimerService::Cancel() {
    m_state = TimerState::Idle;
    m_pausedRemainingMs = 0;
    m_endTickMs = 0;
}

void TimerService::ResetSetupToZero() {
    m_setupH = 0;
    m_setupM = 0;
    m_setupS = 0;
}

void TimerService::Restart(uint64_t nowMs) {
    const uint64_t dur = (m_lastDurationMs > 0) ? m_lastDurationMs : SetupTotalMs();
    if (dur == 0) {
        m_state = TimerState::Idle;
        return;
    }
    m_totalMs = dur;
    m_endTickMs = nowMs + dur;
    m_pausedRemainingMs = dur;
    m_state = TimerState::Running;
}

void TimerService::DismissFinished() {
    if (m_state == TimerState::Finished) {
        m_state = TimerState::Idle;
        m_pausedRemainingMs = 0;
        m_endTickMs = 0;
    }
}

bool TimerService::Tick(uint64_t nowMs) {
    if (m_state != TimerState::Running) {
        return false;
    }
    if (nowMs >= m_endTickMs) {
        m_pausedRemainingMs = 0;
        m_state = TimerState::Finished;
        return true;
    }
    return false;
}

uint64_t TimerService::GetRemainingMs(uint64_t nowMs) const {
    if (m_state == TimerState::Running) {
        return (m_endTickMs > nowMs) ? (m_endTickMs - nowMs) : 0;
    }
    if (m_state == TimerState::Paused) {
        return m_pausedRemainingMs;
    }
    return 0;
}

float TimerService::GetRemainingFraction(uint64_t nowMs) const {
    if (m_totalMs == 0) {
        return 0.0f;
    }
    const uint64_t rem = GetRemainingMs(nowMs);
    return std::clamp(static_cast<float>(rem) / static_cast<float>(m_totalMs), 0.0f, 1.0f);
}

} // namespace yland
