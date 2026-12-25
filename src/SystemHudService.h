#pragma once

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace yland {

enum class HudKind {
    None = 0,
    Volume,
    Brightness
};

enum class AudioDeviceKind {
    Speaker = 0,
    Headphones,
    Bluetooth,
    Monitor,
    Generic
};

struct AudioOutputDevice {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
    AudioDeviceKind kind = AudioDeviceKind::Speaker;
};

enum class BatteryDeviceKind {
    Laptop = 0,
    Headphones,
    Earbuds,
    Mouse,
    Keyboard,
    Gamepad,
    Phone,
    Bluetooth
};

struct BatteryDeviceInfo {
    std::wstring id;
    std::wstring name;
    int percent = 0;        // 0..100
    bool charging = false;
    BatteryDeviceKind kind = BatteryDeviceKind::Bluetooth;
};

struct HudSnapshot {
    HudKind kind = HudKind::None;
    float value = 0.0f;         // 0.0 .. 1.0
    bool muted = false;         // valid when kind == Volume
    bool hasBrightness = false;
    int edgePulse = 0;          // -1 when pressing down at 0%, +1 when pressing up at 100%, 0 otherwise
    bool muteChanged = false;   // true on the event that toggled mute
    uint64_t version = 0;       // monotonic event counter
    uint64_t tickMs = 0;
};

class SystemHudService {
public:
    SystemHudService() = default;
    ~SystemHudService();

    SystemHudService(const SystemHudService&) = delete;
    SystemHudService& operator=(const SystemHudService&) = delete;

    void Start(HWND notifyHwnd, bool mockMode);
    void Stop();

    HudSnapshot GetSnapshot() const;

    // Interactive write-back from HUD slider/wheel/click (non-blocking, executed on worker threads)
    void SetVolume(float scalar);
    void AdjustVolume(float delta);
    void ToggleMute();
    void SetBrightness(float scalar);
    void AdjustBrightness(float delta);

    // Core Audio output device enumeration & default switching (AirPlay picker)
    std::vector<AudioOutputDevice> GetAudioOutputs() const;
    void RefreshAudioOutputs();
    void SetDefaultAudioOutput(const std::wstring& deviceId);

    // System & connected Bluetooth battery enumeration (2x2 iOS Battery widget)
    std::vector<BatteryDeviceInfo> GetBatteryDevices() const;
    void RefreshBatteryDevices();

private:
    void AudioWorkerLoop();
    void BrightnessWorkerLoop();
    void PublishEvent(HudKind kind, float value, bool muted, bool notifyUi, bool isExternal);

    HWND m_notifyHwnd = nullptr;
    bool m_mockMode = false;

    mutable std::mutex m_snapMutex;
    HudSnapshot m_snapshot;
    float m_lastVolume = 0.5f;
    bool m_lastMuted = false;
    bool m_hasInitialVolume = false;
    float m_lastBrightness = 0.7f;
    bool m_hasBrightness = false;

    // Stop signaling
    std::atomic<bool> m_stop{ false };
    HANDLE m_audioWakeEvent = nullptr;

    // Pending write requests from UI thread
    std::mutex m_audioCmdMutex;
    bool m_pendingVolSet = false;
    float m_pendingVolVal = 0.5f;
    bool m_pendingMuteToggle = false;
    bool m_pendingDeviceRebind = false;
    bool m_pendingDeviceListRefresh = false;
    bool m_pendingSetDefaultDevice = false;
    std::wstring m_pendingDefaultDeviceId;
    bool m_pendingBatteryRefresh = false;

    mutable std::mutex m_devicesMutex;
    std::vector<AudioOutputDevice> m_audioOutputs;
    mutable std::mutex m_batteryMutex;
    std::vector<BatteryDeviceInfo> m_batteryDevices;

    std::mutex m_brightCmdMutex;
    std::condition_variable m_brightCmdCv;
    bool m_pendingBrightSet = false;
    float m_pendingBrightVal = 0.7f;

    std::thread m_audioThread;
    std::thread m_brightnessThread;
};

} // namespace yland
