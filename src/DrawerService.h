#pragma once

#include <windows.h>
#include <objidl.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace yland {

enum class DrawerItemKind {
    File = 0,
    Folder,
    Image,
    Text
};

enum class DrawerTimeGroup : int {
    JustNow = 0,   // < 15 min
    Today = 1,
    Yesterday = 2,
    Earlier = 3
};

struct DrawerFileItem {
    uint64_t id = 0;
    std::wstring path;
    std::wstring name;
    std::wstring extLower;
    std::wstring textPreview;
    DrawerItemKind kind = DrawerItemKind::File;
    DrawerTimeGroup timeGroup = DrawerTimeGroup::JustNow;
    uint64_t fileSize = 0;
    uint64_t writeTimeTicks = 0; // FILETIME as uint64
    std::shared_ptr<std::vector<uint8_t>> thumbPixels; // premultiplied BGRA
    uint32_t thumbW = 0;
    uint32_t thumbH = 0;
};

enum class ClipContentKind {
    None = 0,
    Text,
    Image
};

struct ClipboardEntry {
    uint64_t id = 0; // 0 for live card if empty; >= 1 for live/pinned items
    uint64_t contentKey = 0; // stable content fingerprint for in-place live/pinned deduplication
    ClipContentKind kind = ClipContentKind::None;
    bool isPinned = false;
    std::wstring text;
    std::wstring pinnedFilePath; // non-empty for pinned items inside ClipboardPins dir
    uint64_t writeTimeTicks = 0;
    std::shared_ptr<std::vector<uint8_t>> thumbPixels; // premultiplied BGRA (for image preview)
    uint32_t thumbW = 0;
    uint32_t thumbH = 0;
    uint64_t imageVersion = 0;
};

struct DrawerSnapshot {
    uint64_t version = 0;
    std::wstring drawerDir;
    std::wstring pinDir;
    std::vector<DrawerFileItem> files;
    std::vector<ClipboardEntry> historyClips; // newest first, in-memory only (this boot session)
    std::vector<ClipboardEntry> pinnedClips;
};

struct DrawerDropCallbacks {
    std::function<void()> onDragEnter;
    std::function<void(POINT screenPt)> onDragOver;
    std::function<void()> onDragLeave;
    std::function<void(int addedCount)> onDropCompleted;
};

class DrawerService {
public:
    DrawerService() = default;
    ~DrawerService();

    DrawerService(const DrawerService&) = delete;
    DrawerService& operator=(const DrawerService&) = delete;

    void Start(
        HWND hwnd,
        const std::wstring& drawerDir,
        const std::wstring& pinDir,
        bool clipboardSync,
        DrawerDropCallbacks dropCallbacks,
        bool registerInProcessDropTarget = true
    );
    void Stop();

    void UpdateSettings(const std::wstring& drawerDir, const std::wstring& pinDir, bool clipboardSync);

    void RefreshDirectories();
    bool SyncSystemClipboard(HWND hwnd);

    int IngestDataObject(IDataObject* dataObj);
    int IngestHDrop(HDROP hDrop);

    bool RemoveDrawerFile(uint64_t id);
    int ClearAllDrawerFiles();

    bool PinClipboardItem(uint64_t id);
    bool UnpinClipboardItem(uint64_t id);
    int ClearAllPinnedClips();
    int ClearAllClipboard();
    bool CopyClipboardItemToSystem(HWND hwnd, uint64_t id);

    bool StartFileDragOut(const std::vector<std::wstring>& paths);
    bool StartClipDragOut(uint64_t id);
    bool IsSelfDragActive() const { return m_selfDragActive.load(); }

    DrawerSnapshot GetSnapshot() const;

    static const wchar_t* TimeGroupLabel(DrawerTimeGroup g);
    static DrawerTimeGroup ClassifyTimeGroup(uint64_t fileTimeTicks, const SYSTEMTIME& localNow);

private:
    class DropTargetImpl;

    struct ThumbCacheEntry {
        uint64_t writeTimeTicks = 0;
        uint64_t fileSize = 0;
        std::shared_ptr<std::vector<uint8_t>> pixels;
        uint32_t w = 0;
        uint32_t h = 0;
    };

    struct RawPngSlot {
        uint64_t id = 0;
        std::vector<uint8_t> bytes;
    };

    void EnsureDirectoriesExistLocked();
    void RestartWatcherThread();
    void StopWatcherThread();
    void StartWinHistoryImport();
    void StopWinHistoryImport();
    void WatcherLoop(HANDLE stopEvent, std::wstring drawerDir, std::wstring pinDir);

    void UpsertHistoryClipLocked(ClipboardEntry entry, std::vector<uint8_t> rawPng, bool fromLiveEvent);
    void StoreHistoryRawPngLocked(uint64_t id, std::vector<uint8_t> rawPng);
    bool FindHistoryRawPngLocked(uint64_t id, std::vector<uint8_t>& outPng) const;
    void EraseHistoryRawPngLocked(uint64_t id);
    void TrimHistoryClipsLocked();

    void ScanDrawerDirectoryLocked();
    void ScanPinDirectoryLocked();
    uint64_t AssignStableId(const std::wstring& pathLower);
    void LoadThumbForFile(DrawerFileItem& item);
    void LoadClipThumbFromFile(ClipboardEntry& entry, const std::wstring& path);
    static bool IsImageExt(const std::wstring& extLower);
    static bool IsTextExt(const std::wstring& extLower);

    bool SavePngBytesToFile(const uint8_t* data, size_t size, const std::wstring& destPath);
    bool DecodeMemoryImageToThumb(const uint8_t* data, size_t size, std::shared_ptr<std::vector<uint8_t>>& outPx, uint32_t& outW, uint32_t& outH);
    bool DecodeDibToPngBytes(const void* dibData, size_t dibSize, std::vector<uint8_t>& outPng);
    bool ReadTextFileUtf8Or16(const std::wstring& path, size_t maxChars, std::wstring& outText);
    bool WriteTextFileUtf8(const std::wstring& path, const std::wstring& text);
    std::wstring MakeUniqueDestPath(const std::wstring& dir, const std::wstring& desiredName);
    bool ExtractShellIconThumb(const std::wstring& path, bool isDir, std::shared_ptr<std::vector<uint8_t>>& outPx, uint32_t& outW, uint32_t& outH);
    bool IsPathDirectlyInDir(const std::wstring& filePath, const std::wstring& dirPath) const;

    HWND m_hwnd = nullptr;
    DrawerDropCallbacks m_dropCallbacks;
    Microsoft::WRL::ComPtr<IDropTarget> m_dropTarget;
    bool m_dropRegistered = false;

    std::atomic<bool> m_selfDragActive{ false };
    std::atomic<uint32_t> m_lastSelfClipSeq{ 0 };
    std::atomic<uint32_t> m_lastSyncedClipSeq{ 0 };
    std::atomic<uint64_t> m_nextImgVersion{ 1 };
    std::atomic<bool> m_winHistStop{ false };
    bool m_clipboardSync = true;
    bool m_winHistStarted = false;

    mutable std::mutex m_mutex;
    std::wstring m_drawerDir;
    std::wstring m_pinDir;
    std::vector<DrawerFileItem> m_files;
    std::vector<ClipboardEntry> m_historyClips;
    std::vector<RawPngSlot> m_historyRawPngs;
    size_t m_historyRawPngBytesTotal = 0;
    std::vector<ClipboardEntry> m_pinnedClips;
    uint64_t m_version = 1;
    uint64_t m_nextStableId = 1000;
    uint64_t m_nextHistoryId = 1;
    uint64_t m_lastPinnedLiveImgVer = 0;
    uint64_t m_lastPinnedImgContentKey = 0;
    std::wstring m_lastPinnedImgPathLower;
    std::unordered_map<std::wstring, uint64_t> m_pathIds;
    std::unordered_map<std::wstring, ThumbCacheEntry> m_thumbCache;

    HANDLE m_watchStopEvent = nullptr;
    std::thread m_watchThread;
    std::thread m_winHistThread;
};

} // namespace yland
