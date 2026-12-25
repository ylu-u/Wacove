#pragma once

#include "Config.h"

#include <windows.h>
#include <d2d1_1.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace yland {

enum class MediaCommand {
    TogglePlayPause,
    Next,
    Previous
};

struct MediaSnapshot {
    bool hasSession = false;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring appName;
    bool isPlaying = false;
    int64_t positionMs = 0;
    int64_t durationMs = 0;
    int64_t sampleQpc = 0;
    bool canPrev = false;
    bool canNext = false;
    bool canPlayPause = false;

    std::shared_ptr<std::vector<uint8_t>> coverPixels;
    uint32_t coverWidth = 0;
    uint32_t coverHeight = 0;
    bool hasAccent = false;
    D2D1_COLOR_F accentColor = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);

    uint64_t version = 0;
    uint64_t coverVersion = 0;
};

struct MediaSourceItem {
    std::wstring appKey;
    std::wstring rawAumid;
    std::wstring displayName;
    bool isRunning = false;
    bool isPlaying = false;
    bool isBlocked = false;

    std::shared_ptr<std::vector<uint8_t>> iconPixels;
    uint32_t iconWidth = 0;
    uint32_t iconHeight = 0;
};

int64_t ComputeExtrapolatedPositionMs(const MediaSnapshot& snap);

class MediaService {
public:
    MediaService() = default;
    ~MediaService();

    MediaService(const MediaService&) = delete;
    MediaService& operator=(const MediaService&) = delete;

    void Start(HWND notifyHwnd, bool mockMode, bool mockMono = false);
    void Stop();

    MediaSnapshot GetSnapshot() const;
    std::vector<MediaSourceItem> GetKnownSources() const;
    void SetBlockedApps(const std::vector<BlockedMediaAppEntry>& blocked);
    void RequestRefreshSessions();
    void Send(MediaCommand cmd);

private:
    void WorkerLoop();
    void PopulateMockData(bool mono);

    HWND m_notifyHwnd = nullptr;
    bool m_mockMode = false;

    mutable std::mutex m_snapMutex;
    MediaSnapshot m_snapshot;
    std::vector<MediaSourceItem> m_knownSources;

    std::mutex m_wakeMutex;
    std::condition_variable m_wakeCv;
    bool m_stop = false;
    bool m_dirtySessions = false;
    bool m_dirtyMediaProps = false;
    bool m_dirtyPlayback = false;
    bool m_dirtyTimeline = false;
    bool m_dirtyFallbackMeta = false;
    std::vector<BlockedMediaAppEntry> m_blockedApps;
    std::deque<MediaCommand> m_commands;

    std::thread m_worker;
};

} // namespace yland
