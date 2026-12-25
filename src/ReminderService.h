#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace yland {

struct ReminderItem {
    uint64_t id = 0;
    std::wstring title;
    bool completed = false;
    int64_t createdAt = 0;
    std::wstring dueDate; // Optional "YYYY-MM-DD" for Page 1 Schedule integration

    // Runtime-only completion animation state (not serialized)
    bool completing = false;
    uint64_t completeStartMs = 0;
};

class ReminderService {
public:
    static std::wstring StorageFilePath();

    void Load();
    bool Save() const;

    uint64_t Add(const std::wstring& title, const std::wstring& dueDate = L"");
    bool ToggleCompleting(uint64_t id, uint64_t nowMs);
    bool CommitExpiredCompletions(uint64_t nowMs, uint64_t graceMs = 550);
    bool SetDueDate(uint64_t id, const std::wstring& dueDate);
    bool Delete(uint64_t id);
    int ClearCompletedHistory();
    int CompletedHistoryCount() const;

    static std::wstring FormatIsoDateOffset(int daysFromToday);
    static std::wstring ShiftIsoDate(const std::wstring& isoDate, int deltaDays);
    static bool ParseIsoDate(const std::wstring& isoDate, int& outYear, int& outMonth, int& outDay, int& outWeekday);
    static std::wstring FormatShortDateLabel(const std::wstring& isoDate);
    static std::wstring FormatFriendlyDateLabel(const std::wstring& isoDate);

    bool HasCompleting() const;
    std::vector<ReminderItem> GetActiveItems() const;
    int ActiveCount() const;
    std::vector<ReminderItem> GetScheduledItems() const;

private:
    void PruneCompleted(size_t maxKeep = 50);

    uint64_t m_nextId = 1;
    std::vector<ReminderItem> m_items;
};

} // namespace yland
