#include "ReminderService.h"
#include "Config.h"
#include "Log.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <cwctype>
#include <string>
#include <vector>

namespace yland {

namespace {

std::wstring TrimWide(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && std::iswspace(s[a])) {
        ++a;
    }
    size_t b = s.size();
    while (b > a && std::iswspace(s[b - 1])) {
        --b;
    }
    return s.substr(a, b - a);
}

std::string WideToUtf8(const std::wstring& ws) {
    if (ws.empty()) {
        return {};
    }
    const int n = WideCharToMultiByte(
        CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr
    );
    if (n <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr
    );
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(
        CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0
    );
    if (n <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n
    );
    return out;
}

void AppendJsonEscaped(std::string& out, const std::wstring& ws) {
    out.push_back('"');
    const std::string utf8 = WideToUtf8(ws);
    for (unsigned char c : utf8) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b";  break;
        case '\f': out += "\\f";  break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

void AppendUtf8CodePoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

class JsonCursor {
public:
    explicit JsonCursor(const std::string& src) : m_s(src) {}

    void SkipWs() {
        while (m_p < m_s.size() && std::isspace(static_cast<unsigned char>(m_s[m_p]))) {
            ++m_p;
        }
    }

    bool Consume(char ch) {
        SkipWs();
        if (m_p < m_s.size() && m_s[m_p] == ch) {
            ++m_p;
            return true;
        }
        return false;
    }

    bool Peek(char ch) {
        SkipWs();
        return (m_p < m_s.size() && m_s[m_p] == ch);
    }

    bool ReadHex4(uint32_t& out) {
        if (m_p + 4 > m_s.size()) {
            return false;
        }
        uint32_t val = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = m_s[m_p++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(10 + c - 'A');
            else return false;
        }
        out = val;
        return true;
    }

    bool ReadString(std::string& out) {
        SkipWs();
        if (m_p >= m_s.size() || m_s[m_p] != '"') {
            return false;
        }
        ++m_p;
        out.clear();
        while (m_p < m_s.size()) {
            const char c = m_s[m_p++];
            if (c == '"') {
                return true;
            }
            if (c == '\\') {
                if (m_p >= m_s.size()) {
                    return false;
                }
                const char esc = m_s[m_p++];
                switch (esc) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!ReadHex4(cp)) return false;
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (m_p + 2 <= m_s.size() && m_s[m_p] == '\\' && m_s[m_p + 1] == 'u') {
                            m_p += 2;
                            uint32_t low = 0;
                            if (!ReadHex4(low)) return false;
                            if (low >= 0xDC00u && low <= 0xDFFFu) {
                                cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                            }
                        }
                    }
                    AppendUtf8CodePoint(out, cp);
                    break;
                }
                default:
                    return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ReadBool(bool& out) {
        SkipWs();
        if (m_s.compare(m_p, 4, "true") == 0) {
            m_p += 4;
            out = true;
            return true;
        }
        if (m_s.compare(m_p, 5, "false") == 0) {
            m_p += 5;
            out = false;
            return true;
        }
        return false;
    }

    bool ReadInt64(int64_t& out) {
        SkipWs();
        if (m_p >= m_s.size()) return false;
        const size_t start = m_p;
        if (m_s[m_p] == '-') ++m_p;
        if (m_p >= m_s.size() || !std::isdigit(static_cast<unsigned char>(m_s[m_p]))) {
            m_p = start;
            return false;
        }
        while (m_p < m_s.size() && std::isdigit(static_cast<unsigned char>(m_s[m_p]))) {
            ++m_p;
        }
        const std::string num = m_s.substr(start, m_p - start);
        out = _atoi64(num.c_str());
        return true;
    }

    bool SkipValue() {
        SkipWs();
        if (m_p >= m_s.size()) return false;
        const char c = m_s[m_p];
        if (c == '"') {
            std::string dummy;
            return ReadString(dummy);
        }
        if (c == '{') {
            ++m_p;
            if (Consume('}')) return true;
            for (;;) {
                std::string k;
                if (!ReadString(k) || !Consume(':') || !SkipValue()) return false;
                if (Consume('}')) return true;
                if (!Consume(',')) return false;
            }
        }
        if (c == '[') {
            ++m_p;
            if (Consume(']')) return true;
            for (;;) {
                if (!SkipValue()) return false;
                if (Consume(']')) return true;
                if (!Consume(',')) return false;
            }
        }
        if (m_s.compare(m_p, 4, "true") == 0 || m_s.compare(m_p, 4, "null") == 0) {
            m_p += 4;
            return true;
        }
        if (m_s.compare(m_p, 5, "false") == 0) {
            m_p += 5;
            return true;
        }
        int64_t dummyNum = 0;
        if (ReadInt64(dummyNum)) {
            if (m_p < m_s.size() && m_s[m_p] == '.') {
                ++m_p;
                while (m_p < m_s.size() && std::isdigit(static_cast<unsigned char>(m_s[m_p]))) ++m_p;
            }
            if (m_p < m_s.size() && (m_s[m_p] == 'e' || m_s[m_p] == 'E')) {
                ++m_p;
                if (m_p < m_s.size() && (m_s[m_p] == '+' || m_s[m_p] == '-')) ++m_p;
                while (m_p < m_s.size() && std::isdigit(static_cast<unsigned char>(m_s[m_p]))) ++m_p;
            }
            return true;
        }
        return false;
    }

private:
    const std::string& m_s;
    size_t m_p = 0;
};

} // namespace

std::wstring ReminderService::StorageFilePath() {
    return Config::ConfigDirectory() + L"\\reminders.json";
}

void ReminderService::Load() {
    m_items.clear();
    m_nextId = 1;

    const std::wstring path = StorageFilePath();
    HANDLE hFile = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (hFile == INVALID_HANDLE_VALUE) {
        return;
    }

    LARGE_INTEGER li{};
    if (!GetFileSizeEx(hFile, &li) || li.QuadPart <= 0 || li.QuadPart > 8 * 1024 * 1024) {
        CloseHandle(hFile);
        return;
    }

    std::string raw(static_cast<size_t>(li.QuadPart), '\0');
    DWORD bytesRead = 0;
    const BOOL ok = ReadFile(hFile, raw.data(), static_cast<DWORD>(raw.size()), &bytesRead, nullptr);
    CloseHandle(hFile);
    if (!ok || bytesRead == 0) {
        return;
    }
    raw.resize(bytesRead);
    if (raw.size() >= 3 &&
        static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB &&
        static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.erase(0, 3);
    }

    JsonCursor jc(raw);
    if (!jc.Consume('{')) {
        Log::Warn(L"ReminderService: malformed reminders.json root");
        return;
    }

    uint64_t maxId = 0;
    if (!jc.Consume('}')) {
        for (;;) {
            std::string key;
            if (!jc.ReadString(key) || !jc.Consume(':')) {
                break;
            }
            if (key == "nextId") {
                int64_t v = 1;
                if (jc.ReadInt64(v) && v > 0) {
                    m_nextId = static_cast<uint64_t>(v);
                }
            } else if (key == "items") {
                if (jc.Consume('[')) {
                    if (!jc.Consume(']')) {
                        for (;;) {
                            if (!jc.Consume('{')) break;
                            ReminderItem item{};
                            if (!jc.Consume('}')) {
                                for (;;) {
                                    std::string fk;
                                    if (!jc.ReadString(fk) || !jc.Consume(':')) break;
                                    if (fk == "id") {
                                        int64_t idVal = 0;
                                        if (jc.ReadInt64(idVal) && idVal > 0) {
                                            item.id = static_cast<uint64_t>(idVal);
                                        }
                                    } else if (fk == "title") {
                                        std::string t;
                                        if (jc.ReadString(t)) item.title = Utf8ToWide(t);
                                    } else if (fk == "completed") {
                                        bool b = false;
                                        if (jc.ReadBool(b)) item.completed = b;
                                    } else if (fk == "createdAt") {
                                        int64_t ts = 0;
                                        if (jc.ReadInt64(ts)) item.createdAt = ts;
                                    } else if (fk == "dueDate") {
                                        std::string d;
                                        if (jc.ReadString(d)) item.dueDate = Utf8ToWide(d);
                                    } else {
                                        jc.SkipValue();
                                    }
                                    if (jc.Consume('}')) break;
                                    if (!jc.Consume(',')) break;
                                }
                            }
                            if (item.id > 0 && !item.title.empty()) {
                                maxId = std::max(maxId, item.id);
                                m_items.push_back(std::move(item));
                            }
                            if (jc.Consume(']')) break;
                            if (!jc.Consume(',')) break;
                        }
                    }
                } else {
                    jc.SkipValue();
                }
            } else {
                jc.SkipValue();
            }

            if (jc.Consume('}')) break;
            if (!jc.Consume(',')) break;
        }
    }

    if (m_nextId <= maxId) {
        m_nextId = maxId + 1;
    }
    PruneCompleted(50);
    Log::Info(L"ReminderService: loaded %zu items (active=%d)", m_items.size(), ActiveCount());
}

bool ReminderService::Save() const {
    const std::wstring path = StorageFilePath();
    const std::wstring tmpPath = path + L".tmp";

    std::string out;
    out.reserve(128 + m_items.size() * 96);
    out += "{\r\n";
    out += "  \"version\": 1,\r\n";
    out += "  \"nextId\": " + std::to_string(m_nextId) + ",\r\n";
    out += "  \"items\": [\r\n";

    for (size_t i = 0; i < m_items.size(); ++i) {
        const auto& it = m_items[i];
        out += "    {\r\n";
        out += "      \"id\": " + std::to_string(it.id) + ",\r\n";
        out += "      \"title\": ";
        AppendJsonEscaped(out, it.title);
        out += ",\r\n";
        out += std::string("      \"completed\": ") + (it.completed ? "true" : "false") + ",\r\n";
        out += "      \"createdAt\": " + std::to_string(it.createdAt) + ",\r\n";
        out += "      \"dueDate\": ";
        AppendJsonEscaped(out, it.dueDate);
        out += "\r\n    }";
        if (i + 1 < m_items.size()) {
            out.push_back(',');
        }
        out += "\r\n";
    }
    out += "  ]\r\n}\r\n";

    HANDLE hFile = CreateFileW(
        tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (hFile == INVALID_HANDLE_VALUE) {
        Log::Error(L"ReminderService: failed to create temp file (err=%lu)", GetLastError());
        return false;
    }

    DWORD written = 0;
    const BOOL wrote = WriteFile(hFile, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    const BOOL flushed = wrote ? FlushFileBuffers(hFile) : FALSE;
    CloseHandle(hFile);

    if (!wrote || !flushed || written != static_cast<DWORD>(out.size())) {
        DeleteFileW(tmpPath.c_str());
        Log::Error(L"ReminderService: write/flush failed (err=%lu)", GetLastError());
        return false;
    }

    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        Log::Error(L"ReminderService: atomic replace failed (err=%lu)", GetLastError());
        return false;
    }
    return true;
}

uint64_t ReminderService::Add(const std::wstring& title, const std::wstring& dueDate) {
    const std::wstring clean = TrimWide(title);
    if (clean.empty()) {
        return 0;
    }
    ReminderItem item{};
    item.id = m_nextId++;
    item.title = clean;
    item.completed = false;
    item.createdAt = static_cast<int64_t>(std::time(nullptr));
    item.dueDate = TrimWide(dueDate);
    m_items.push_back(std::move(item));
    Save();
    return m_items.back().id;
}

bool ReminderService::ToggleCompleting(uint64_t id, uint64_t nowMs) {
    for (auto& it : m_items) {
        if (it.id == id && !it.completed) {
            if (it.completing) {
                it.completing = false;
                it.completeStartMs = 0;
            } else {
                it.completing = true;
                it.completeStartMs = nowMs;
            }
            return true;
        }
    }
    return false;
}

bool ReminderService::CommitExpiredCompletions(uint64_t nowMs, uint64_t graceMs) {
    bool changed = false;
    for (auto& it : m_items) {
        if (!it.completed && it.completing && nowMs >= it.completeStartMs &&
            (nowMs - it.completeStartMs) >= graceMs) {
            it.completed = true;
            it.completing = false;
            it.completeStartMs = 0;
            changed = true;
        }
    }
    if (changed) {
        PruneCompleted(50);
        Save();
    }
    return changed;
}

bool ReminderService::SetDueDate(uint64_t id, const std::wstring& dueDate) {
    for (auto& it : m_items) {
        if (it.id == id && !it.completed) {
            const std::wstring clean = TrimWide(dueDate);
            if (it.dueDate != clean) {
                it.dueDate = clean;
                Save();
            }
            return true;
        }
    }
    return false;
}

std::wstring ReminderService::FormatIsoDateOffset(int daysFromToday) {
    const std::time_t nowSec = std::time(nullptr);
    std::tm tmBuf{};
    if (localtime_s(&tmBuf, &nowSec) != 0) {
        return {};
    }
    tmBuf.tm_hour = 12;
    tmBuf.tm_min = 0;
    tmBuf.tm_sec = 0;
    tmBuf.tm_mday += daysFromToday;
    tmBuf.tm_isdst = -1;
    if (std::mktime(&tmBuf) == static_cast<std::time_t>(-1)) {
        return {};
    }
    wchar_t buf[32]{};
    _snwprintf_s(buf, _TRUNCATE, L"%04d-%02d-%02d", tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday);
    return buf;
}

bool ReminderService::ParseIsoDate(const std::wstring& isoDate, int& outYear, int& outMonth, int& outDay, int& outWeekday) {
    if (isoDate.size() < 10 || isoDate[4] != L'-' || isoDate[7] != L'-') {
        return false;
    }
    int y = 0, m = 0, d = 0;
    if (swscanf_s(isoDate.c_str(), L"%d-%d-%d", &y, &m, &d) != 3) {
        return false;
    }
    if (y < 1970 || y > 2100 || m < 1 || m > 12 || d < 1 || d > 31) {
        return false;
    }
    std::tm tmBuf{};
    tmBuf.tm_year = y - 1900;
    tmBuf.tm_mon = m - 1;
    tmBuf.tm_mday = d;
    tmBuf.tm_hour = 12;
    tmBuf.tm_isdst = -1;
    if (std::mktime(&tmBuf) == static_cast<std::time_t>(-1)) {
        return false;
    }
    outYear = tmBuf.tm_year + 1900;
    outMonth = tmBuf.tm_mon + 1;
    outDay = tmBuf.tm_mday;
    outWeekday = std::clamp(tmBuf.tm_wday, 0, 6);
    return true;
}

std::wstring ReminderService::ShiftIsoDate(const std::wstring& isoDate, int deltaDays) {
    int y = 0, m = 0, d = 0, wd = 0;
    if (!ParseIsoDate(isoDate, y, m, d, wd)) {
        return FormatIsoDateOffset(0);
    }
    std::tm tmBuf{};
    tmBuf.tm_year = y - 1900;
    tmBuf.tm_mon = m - 1;
    tmBuf.tm_mday = d + deltaDays;
    tmBuf.tm_hour = 12;
    tmBuf.tm_isdst = -1;
    if (std::mktime(&tmBuf) == static_cast<std::time_t>(-1)) {
        return FormatIsoDateOffset(0);
    }
    wchar_t buf[32]{};
    _snwprintf_s(buf, _TRUNCATE, L"%04d-%02d-%02d", tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday);
    return buf;
}

std::wstring ReminderService::FormatShortDateLabel(const std::wstring& isoDate) {
    int y = 0, m = 0, d = 0, wd = 0;
    if (!ParseIsoDate(isoDate, y, m, d, wd)) {
        return {};
    }
    wchar_t buf[16]{};
    _snwprintf_s(buf, _TRUNCATE, L"%d/%d", m, d);
    return buf;
}

std::wstring ReminderService::FormatFriendlyDateLabel(const std::wstring& isoDate) {
    int y = 0, m = 0, d = 0, wd = 0;
    if (!ParseIsoDate(isoDate, y, m, d, wd)) {
        return {};
    }
    static constexpr const wchar_t* kWk[7] = { L"日", L"一", L"二", L"三", L"四", L"五", L"六" };
    wchar_t buf[32]{};
    _snwprintf_s(buf, _TRUNCATE, L"%d月%d日 周%s", m, d, kWk[wd]);
    return buf;
}

bool ReminderService::Delete(uint64_t id) {
    const auto it = std::find_if(m_items.begin(), m_items.end(), [id](const ReminderItem& r) {
        return r.id == id;
    });
    if (it == m_items.end()) {
        return false;
    }
    m_items.erase(it);
    Save();
    return true;
}

int ReminderService::ClearCompletedHistory() {
    const size_t before = m_items.size();
    m_items.erase(
        std::remove_if(m_items.begin(), m_items.end(), [](const ReminderItem& r) {
            return r.completed;
        }),
        m_items.end()
    );
    const int removed = static_cast<int>(before - m_items.size());
    if (removed > 0) {
        Save();
    }
    return removed;
}

int ReminderService::CompletedHistoryCount() const {
    int count = 0;
    for (const auto& it : m_items) {
        if (it.completed) {
            ++count;
        }
    }
    return count;
}

bool ReminderService::HasCompleting() const {
    for (const auto& it : m_items) {
        if (!it.completed && it.completing) {
            return true;
        }
    }
    return false;
}

std::vector<ReminderItem> ReminderService::GetActiveItems() const {
    std::vector<ReminderItem> out;
    out.reserve(m_items.size());
    for (const auto& it : m_items) {
        if (!it.completed) {
            out.push_back(it);
        }
    }
    return out;
}

int ReminderService::ActiveCount() const {
    int count = 0;
    for (const auto& it : m_items) {
        if (!it.completed && !it.completing) {
            ++count;
        }
    }
    return count;
}

std::vector<ReminderItem> ReminderService::GetScheduledItems() const {
    std::vector<ReminderItem> out;
    for (const auto& it : m_items) {
        if (!it.dueDate.empty()) {
            out.push_back(it);
        }
    }
    std::sort(out.begin(), out.end(), [](const ReminderItem& a, const ReminderItem& b) {
        if (a.dueDate != b.dueDate) {
            return a.dueDate < b.dueDate;
        }
        const bool aDone = (a.completed || a.completing);
        const bool bDone = (b.completed || b.completing);
        if (aDone != bDone) {
            return !aDone; // Active items appear before dimmed completed items on the same day
        }
        return a.id < b.id;
    });
    return out;
}

void ReminderService::PruneCompleted(size_t maxKeep) {
    size_t completedCount = 0;
    for (const auto& it : m_items) {
        if (it.completed) ++completedCount;
    }
    if (completedCount <= maxKeep) {
        return;
    }
    size_t dropNeed = completedCount - maxKeep;
    std::vector<ReminderItem> kept;
    kept.reserve(m_items.size() - dropNeed);
    for (auto& it : m_items) {
        if (it.completed && dropNeed > 0) {
            --dropNeed;
            continue;
        }
        kept.push_back(std::move(it));
    }
    m_items = std::move(kept);
}

} // namespace yland
