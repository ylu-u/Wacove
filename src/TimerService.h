#pragma once

#include <cstdint>

namespace yland {

enum class TimerState {
    Idle = 0,
    Running,
    Paused,
    Finished
};

// Lightweight zero-thread monotonic countdown timer (uses GetTickCount64()).
class TimerService {
public:
    TimerState State() const { return m_state; }
    bool IsActive() const { return m_state == TimerState::Running || m_state == TimerState::Paused; }
    bool IsRunning() const { return m_state == TimerState::Running; }
    bool IsPaused() const { return m_state == TimerState::Paused; }
    bool IsFinished() const { return m_state == TimerState::Finished; }

    int SetupHours() const { return m_setupH; }
    int SetupMinutes() const { return m_setupM; }
    int SetupSeconds() const { return m_setupS; }
    int SetupValue(int col) const;
    void SetSetupValue(int col, int rawValue);

    uint64_t SetupTotalMs() const;
    uint64_t LastDurationMs() const { return m_lastDurationMs; }

    void Start(uint64_t nowMs);
    void Pause(uint64_t nowMs);
    void Resume(uint64_t nowMs);
    void Cancel();
    void ResetSetupToZero();
    void Restart(uint64_t nowMs);
    void DismissFinished();

    // Returns true once on the transition Running -> Finished.
    bool Tick(uint64_t nowMs);

    uint64_t GetRemainingMs(uint64_t nowMs) const;
    float GetRemainingFraction(uint64_t nowMs) const; // 1.0 = full, 0.0 = finished

private:
    TimerState m_state = TimerState::Idle;
    int m_setupH = 0;
    int m_setupM = 10;
    int m_setupS = 0;

    uint64_t m_lastDurationMs = 10ull * 60ull * 1000ull;
    uint64_t m_totalMs = 10ull * 60ull * 1000ull;
    uint64_t m_endTickMs = 0;
    uint64_t m_pausedRemainingMs = 0;
};

} // namespace yland
