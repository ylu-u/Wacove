#pragma once

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace yland {

struct LyricWord {
    int32_t offsetMs = 0;     // relative to LyricLine::startMs
    int32_t durationMs = 0;
    uint32_t textStart = 0;   // UTF-16 wchar_t offset into LyricLine::text
    uint32_t textLen = 0;     // UTF-16 wchar_t count
};

struct LyricLine {
    int64_t startMs = 0;
    int64_t durationMs = 0;
    std::wstring text;
    std::wstring translation; // Chinese translation when available (KRC language type == 1)
    std::vector<LyricWord> words;
};

enum class LyricsStatus {
    Idle,
    Loading,
    Ready,
    Empty
};

struct LyricsSnapshot {
    LyricsStatus status = LyricsStatus::Idle;
    std::wstring trackKey;
    std::shared_ptr<const std::vector<LyricLine>> lines;
    bool hasWordTiming = false;
    bool hasTranslation = false;
    uint64_t version = 0;
};

class LyricsService {
public:
    LyricsService() = default;
    ~LyricsService();

    LyricsService(const LyricsService&) = delete;
    LyricsService& operator=(const LyricsService&) = delete;

    void Start(HWND notifyHwnd, bool mockMode);
    void Stop();

    void RequestTrack(
        const std::wstring& trackKey,
        const std::wstring& title,
        const std::wstring& artist,
        int64_t durationMs,
        const std::wstring& sourceApp = {}
    );
    void Clear();

    LyricsSnapshot GetSnapshot() const;

    // Synchronous multi-source player-aware lyrics fetch (Kugou KRC / NetEase YRC+LRC / QQ Music / LRCLIB, zero disk cache).
    static bool FetchMultiSourceLyricsSync(
        const std::wstring& title,
        const std::wstring& artist,
        int64_t durationMs,
        const std::wstring& sourceApp,
        std::vector<LyricLine>& outLines,
        bool& outHasWords,
        bool& outHasTrans,
        const std::function<bool()>& isCancelled = nullptr
    );

    // Synchronous Kugou two-step KRC/LRC fetch (zero disk cache).
    static bool FetchKugouLyricsSync(
        const std::wstring& title,
        const std::wstring& artist,
        int64_t durationMs,
        std::vector<LyricLine>& outLines,
        bool& outHasWords,
        bool& outHasTrans,
        const std::function<bool()>& isCancelled = nullptr
    );

private:
    struct PendingRequest {
        uint64_t seq = 0;
        std::wstring trackKey;
        std::wstring title;
        std::wstring artist;
        int64_t durationMs = 0;
        std::wstring sourceApp;
    };

    void WorkerLoop();
    void PopulateMockLyrics(const std::wstring& trackKey);

    HWND m_notifyHwnd = nullptr;
    bool m_mockMode = false;

    mutable std::mutex m_snapMutex;
    LyricsSnapshot m_snapshot;
    uint64_t m_version = 0;

    std::atomic<uint64_t> m_requestSeq{ 0 };
    std::mutex m_wakeMutex;
    std::condition_variable m_wakeCv;
    bool m_stop = false;
    bool m_hasPending = false;
    PendingRequest m_pending;

    std::thread m_worker;
};

} // namespace yland
