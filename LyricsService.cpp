#include "LyricsService.h"
#include "Log.h"
#include "NotchWindow.h"
#include "TinyInflate.h"
#include "Version.h"

#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>

namespace yland {

namespace {

using namespace winrt::Windows::Data::Json;

class WinHttpHandle {
public:
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET h) : m_h(h) {}
    ~WinHttpHandle() { Reset(); }

    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;

    void Reset(HINTERNET h = nullptr) {
        if (m_h) {
            WinHttpCloseHandle(m_h);
        }
        m_h = h;
    }

    HINTERNET Get() const { return m_h; }
    explicit operator bool() const { return m_h != nullptr; }

private:
    HINTERNET m_h = nullptr;
};

std::wstring TrimWide(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && (std::iswspace(s[start]) || s[start] == L'\uFEFF')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (std::iswspace(s[end - 1]) || s[end - 1] == L'\uFEFF')) {
        --end;
    }
    return s.substr(start, end - start);
}

std::wstring ToLowerWide(std::wstring s) {
    for (auto& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

std::wstring NormalizeForMatch(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        wchar_t low = static_cast<wchar_t>(std::towlower(ch));
        if (std::iswalnum(low) || low >= 0x3000) {
            out.push_back(low);
        }
    }
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) {
        return {};
    }
    int len = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr
    );
    if (len <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr
    );
    return out;
}

std::wstring Utf8ToWide(const char* data, size_t size) {
    if (!data || size == 0) {
        return {};
    }
    if (size >= 3 &&
        static_cast<uint8_t>(data[0]) == 0xEF &&
        static_cast<uint8_t>(data[1]) == 0xBB &&
        static_cast<uint8_t>(data[2]) == 0xBF) {
        data += 3;
        size -= 3;
    }
    if (size == 0) {
        return {};
    }
    int len = MultiByteToWideChar(CP_UTF8, 0, data, static_cast<int>(size), nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, data, static_cast<int>(size), out.data(), len);
    return out;
}

std::wstring UrlEncodeUtf8(const std::wstring& input) {
    const std::string utf8 = WideToUtf8(input);
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(utf8.size() * 3);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            out.push_back(L'%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

bool Base64Decode(const std::wstring& b64Wide, std::vector<uint8_t>& out) {
    out.clear();
    std::string b64;
    b64.reserve(b64Wide.size());
    for (wchar_t ch : b64Wide) {
        if (ch < 128 && !std::iswspace(ch)) {
            b64.push_back(static_cast<char>(ch));
        }
    }
    if (b64.empty()) {
        return false;
    }
    DWORD outLen = 0;
    if (!CryptStringToBinaryA(
        b64.c_str(),
        static_cast<DWORD>(b64.size()),
        CRYPT_STRING_BASE64,
        nullptr,
        &outLen,
        nullptr,
        nullptr
    ) || outLen == 0) {
        return false;
    }
    out.resize(outLen);
    if (!CryptStringToBinaryA(
        b64.c_str(),
        static_cast<DWORD>(b64.size()),
        CRYPT_STRING_BASE64,
        out.data(),
        &outLen,
        nullptr,
        nullptr
    )) {
        out.clear();
        return false;
    }
    out.resize(outLen);
    return true;
}

bool HttpGetPlain(
    HINTERNET hSession,
    const wchar_t* host,
    const std::wstring& path,
    std::string& outBody,
    const std::function<bool()>& isCancelled
) {
    outBody.clear();
    if (!hSession || !host || (isCancelled && isCancelled())) {
        return false;
    }

    WinHttpHandle hConnect(WinHttpConnect(hSession, host, INTERNET_DEFAULT_HTTP_PORT, 0));
    if (!hConnect) {
        return false;
    }

    WinHttpHandle hRequest(WinHttpOpenRequest(
        hConnect.Get(),
        L"GET",
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        0
    ));
    if (!hRequest) {
        return false;
    }

    WinHttpSetTimeouts(hRequest.Get(), 3000, 3000, 3000, 4000);

    if (!WinHttpSendRequest(
        hRequest.Get(),
        WINHTTP_NO_ADDITIONAL_HEADERS,
        0,
        WINHTTP_NO_REQUEST_DATA,
        0,
        0,
        0
    )) {
        return false;
    }

    if (!WinHttpReceiveResponse(hRequest.Get(), nullptr)) {
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(
        hRequest.Get(),
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &statusCode,
        &statusSize,
        WINHTTP_NO_HEADER_INDEX
    ) || statusCode != 200) {
        return false;
    }

    constexpr size_t kMaxBodyBytes = 1024 * 1024;
    for (;;) {
        if (isCancelled && isCancelled()) {
            outBody.clear();
            return false;
        }
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest.Get(), &avail)) {
            return false;
        }
        if (avail == 0) {
            break;
        }
        if (outBody.size() + avail > kMaxBodyBytes) {
            return false;
        }
        const size_t prevSize = outBody.size();
        outBody.resize(prevSize + avail);
        DWORD read = 0;
        if (!WinHttpReadData(hRequest.Get(), outBody.data() + prevSize, avail, &read)) {
            return false;
        }
        outBody.resize(prevSize + read);
        if (read == 0) {
            break;
        }
    }

    return !outBody.empty();
}

std::wstring JsonGetString(const JsonObject& obj, const wchar_t* key) {
    if (!obj || !obj.HasKey(key)) {
        return {};
    }
    auto val = obj.Lookup(key);
    if (!val) {
        return {};
    }
    if (val.ValueType() == JsonValueType::String) {
        return std::wstring(val.GetString().c_str());
    }
    if (val.ValueType() == JsonValueType::Number) {
        wchar_t buf[64];
        _snwprintf_s(buf, _TRUNCATE, L"%lld", static_cast<long long>(std::llround(val.GetNumber())));
        return buf;
    }
    return {};
}

double JsonGetNumber(const JsonObject& obj, const wchar_t* key, double fallback = 0.0) {
    if (!obj || !obj.HasKey(key)) {
        return fallback;
    }
    auto val = obj.Lookup(key);
    if (!val) {
        return fallback;
    }
    if (val.ValueType() == JsonValueType::Number) {
        return val.GetNumber();
    }
    if (val.ValueType() == JsonValueType::String) {
        std::wstring s(val.GetString().c_str());
        if (!s.empty()) {
            return std::wcstod(s.c_str(), nullptr);
        }
    }
    return fallback;
}

JsonObject JsonGetObject(const JsonObject& obj, const wchar_t* key) {
    if (!obj || !obj.HasKey(key)) {
        return nullptr;
    }
    auto val = obj.Lookup(key);
    if (val && val.ValueType() == JsonValueType::Object) {
        return val.GetObject();
    }
    return nullptr;
}

JsonArray JsonGetArray(const JsonObject& obj, const wchar_t* key) {
    if (!obj || !obj.HasKey(key)) {
        return nullptr;
    }
    auto val = obj.Lookup(key);
    if (val && val.ValueType() == JsonValueType::Array) {
        return val.GetArray();
    }
    return nullptr;
}

void CleanTrackMetadata(std::wstring& title, std::wstring& artist) {
    title = TrimWide(title);
    artist = TrimWide(artist);

    static const wchar_t* kBrowserSuffixes[] = {
        L" - YouTube",
        L" _ 哔哩哔哩_bilibili",
        L" - 哔哩哔哩",
        L" - bilibili",
        L" - 网易云音乐",
        L" - QQ音乐"
    };
    for (const wchar_t* suffix : kBrowserSuffixes) {
        const size_t slen = std::wcslen(suffix);
        if (title.size() > slen &&
            ToLowerWide(title.substr(title.size() - slen)) == ToLowerWide(suffix)) {
            title = TrimWide(title.substr(0, title.size() - slen));
        }
    }

    if (artist.empty()) {
        const size_t sep = title.find(L" - ");
        if (sep != std::wstring::npos && sep > 0 && sep + 3 < title.size()) {
            artist = TrimWide(title.substr(0, sep));
            title = TrimWide(title.substr(sep + 3));
        }
    }
}

std::vector<std::wstring> SplitArtistTokens(const std::wstring& artist) {
    std::vector<std::wstring> tokens;
    std::wstring cur;
    for (wchar_t ch : artist) {
        if (ch == L',' || ch == L'/' || ch == L'&' || ch == L'、' || ch == L';' || ch == L'，') {
            std::wstring norm = NormalizeForMatch(cur);
            if (!norm.empty()) {
                tokens.push_back(std::move(norm));
            }
            cur.clear();
        } else {
            cur.push_back(ch);
        }
    }
    std::wstring norm = NormalizeForMatch(cur);
    if (!norm.empty()) {
        tokens.push_back(std::move(norm));
    }
    return tokens;
}

bool ContainsUnwantedVariant(const std::wstring& candLower, const std::wstring& queryTitleLower) {
    static const wchar_t* kTags[] = {
        L"伴奏", L"instrumental", L"karaoke", L"dj版", L"dj ", L" remix", L"(remix", L"（remix",
        L"live", L"现场", L"翻唱", L"铃声"
    };
    for (const wchar_t* tag : kTags) {
        if (candLower.find(tag) != std::wstring::npos &&
            queryTitleLower.find(tag) == std::wstring::npos) {
            return true;
        }
    }
    return false;
}

bool IsCreditLine(const std::wstring& rawText, size_t idx, int64_t startMs, const std::wstring& normTitle) {
    if (idx >= 24 || startMs >= 38000) {
        return false;
    }
    const std::wstring trimmed = TrimWide(rawText);
    if (trimmed.empty()) {
        return true;
    }
    const std::wstring low = ToLowerWide(trimmed);

    // Preserve explicit instrumental notice if present
    if (low.find(L"纯音乐") != std::wstring::npos) {
        return false;
    }

    // Check "Title - Artist" on first line
    if (idx == 0 && trimmed.find(L" - ") != std::wstring::npos && !normTitle.empty()) {
        if (NormalizeForMatch(trimmed).find(normTitle) != std::wstring::npos) {
            return true;
        }
    }

    static const wchar_t* kByPrefixes[] = {
        L"lyrics by ", L"composed by ", L"produced by ", L"arranged by ",
        L"written by ", L"mixed by ", L"mastered by "
    };
    for (const wchar_t* pfx : kByPrefixes) {
        if (low.rfind(pfx, 0) == 0) {
            return true;
        }
    }

    size_t colonPos = trimmed.find(L'：');
    if (colonPos == std::wstring::npos) {
        colonPos = trimmed.find(L':');
    }
    if (colonPos != std::wstring::npos && colonPos > 0 && colonPos <= 14) {
        const std::wstring key = ToLowerWide(TrimWide(trimmed.substr(0, colonPos)));
        static const wchar_t* kCreditKeys[] = {
            L"词", L"作词", L"曲", L"作曲", L"编曲", L"制作", L"制作人", L"监制",
            L"混音", L"混音师", L"混音工程", L"母带", L"母带师", L"母带工程",
            L"录音", L"录音师", L"录音室", L"录音棚", L"吉他", L"贝斯", L"鼓",
            L"弦乐", L"大提琴", L"小提琴", L"和声", L"合声", L"和音", L"演唱",
            L"原唱", L"出品", L"发行", L"统筹", L"企划", L"宣传", L"文案",
            L"配唱", L"钢琴", L"键盘", L"音乐总监", L"版权", L"人声编辑",
            L"op", L"sp", L"lyrics", L"lyricist", L"composed", L"composer",
            L"produced", L"producer", L"arranged", L"arranger", L"mixed",
            L"mastered", L"written", L"vocal", L"guitar", L"bass", L"drums"
        };
        for (const wchar_t* ck : kCreditKeys) {
            if (key == ck || key.find(ck) != std::wstring::npos) {
                return true;
            }
        }
    }

    return false;
}

void FilterLeadingCredits(std::vector<LyricLine>& lines, const std::wstring& title) {
    if (lines.empty()) {
        return;
    }
    const std::wstring normTitle = NormalizeForMatch(title);
    std::vector<LyricLine> filtered;
    filtered.reserve(lines.size());
    for (size_t i = 0; i < lines.size(); ++i) {
        if (!IsCreditLine(lines[i].text, i, lines[i].startMs, normTitle)) {
            filtered.push_back(lines[i]);
        }
    }
    if (!filtered.empty()) {
        lines.swap(filtered);
    }
}

void ParseKrcLanguageTag(const std::wstring& b64, std::vector<std::wstring>& outTranslations) {
    outTranslations.clear();
    std::vector<uint8_t> decoded;
    if (!Base64Decode(b64, decoded) || decoded.empty()) {
        return;
    }
    const std::wstring jsonText = Utf8ToWide(reinterpret_cast<const char*>(decoded.data()), decoded.size());
    if (jsonText.empty()) {
        return;
    }
    JsonObject root{ nullptr };
    if (!JsonObject::TryParse(jsonText, root) || !root) {
        return;
    }
    JsonArray content = JsonGetArray(root, L"content");
    if (!content) {
        return;
    }
    for (uint32_t i = 0; i < content.Size(); ++i) {
        auto itemVal = content.GetAt(i);
        if (!itemVal || itemVal.ValueType() != JsonValueType::Object) {
            continue;
        }
        JsonObject item = itemVal.GetObject();
        const int type = static_cast<int>(std::llround(JsonGetNumber(item, L"type", -1.0)));
        if (type != 1) {
            continue; // Only type == 1 (Chinese translation); ignore type == 0 (romaji)
        }
        JsonArray lyricContent = JsonGetArray(item, L"lyricContent");
        if (!lyricContent) {
            continue;
        }
        outTranslations.reserve(lyricContent.Size());
        for (uint32_t j = 0; j < lyricContent.Size(); ++j) {
            std::wstring combined;
            auto rowVal = lyricContent.GetAt(j);
            if (rowVal && rowVal.ValueType() == JsonValueType::Array) {
                JsonArray rowArr = rowVal.GetArray();
                for (uint32_t k = 0; k < rowArr.Size(); ++k) {
                    auto elem = rowArr.GetAt(k);
                    if (elem && elem.ValueType() == JsonValueType::String) {
                        combined.append(elem.GetString().c_str());
                    }
                }
            } else if (rowVal && rowVal.ValueType() == JsonValueType::String) {
                combined = rowVal.GetString().c_str();
            }
            combined = TrimWide(combined);
            if (combined == L"//" || combined == L"/") {
                combined.clear();
            }
            outTranslations.push_back(std::move(combined));
        }
        break;
    }
}

bool ParseKrcText(
    const std::wstring& krcText,
    const std::wstring& title,
    std::vector<LyricLine>& outLines,
    bool& outHasWords,
    bool& outHasTrans
) {
    outLines.clear();
    outHasWords = false;
    outHasTrans = false;

    int64_t offsetMs = 0;
    std::vector<std::wstring> rawLines;
    {
        size_t pos = 0;
        while (pos < krcText.size()) {
            size_t nl = krcText.find(L'\n', pos);
            std::wstring ln = (nl == std::wstring::npos) ? krcText.substr(pos) : krcText.substr(pos, nl - pos);
            if (!ln.empty() && ln.back() == L'\r') {
                ln.pop_back();
            }
            rawLines.push_back(std::move(ln));
            if (nl == std::wstring::npos) {
                break;
            }
            pos = nl + 1;
        }
    }

    std::vector<std::wstring> transByOrigIdx;
    for (const auto& ln : rawLines) {
        if (ln.size() > 10 && ln.rfind(L"[offset:", 0) == 0 && ln.back() == L']') {
            offsetMs = std::wcstoll(ln.c_str() + 8, nullptr, 10);
            offsetMs = std::clamp<int64_t>(offsetMs, -10000, 10000);
        } else if (ln.size() > 12 && ln.rfind(L"[language:", 0) == 0 && ln.back() == L']') {
            ParseKrcLanguageTag(ln.substr(10, ln.size() - 11), transByOrigIdx);
        }
    }

    size_t origTimedIdx = 0;
    for (const auto& ln : rawLines) {
        if (ln.size() < 4 || ln[0] != L'[') {
            continue;
        }
        const size_t closeBr = ln.find(L']');
        if (closeBr == std::wstring::npos) {
            continue;
        }
        const size_t comma = ln.find(L',');
        if (comma == std::wstring::npos || comma > closeBr) {
            continue;
        }
        // Ensure characters inside [start,dur] are numeric
        bool numeric = true;
        for (size_t i = 1; i < closeBr; ++i) {
            if (i == comma) continue;
            if (!std::iswdigit(ln[i])) {
                numeric = false;
                break;
            }
        }
        if (!numeric) {
            continue;
        }

        const int64_t rawStart = std::wcstoll(ln.c_str() + 1, nullptr, 10);
        const int64_t rawDur = std::wcstoll(ln.c_str() + comma + 1, nullptr, 10);
        const size_t curOrigIdx = origTimedIdx++;

        LyricLine line{};
        line.startMs = std::max<int64_t>(0, rawStart - offsetMs);
        line.durationMs = std::max<int64_t>(0, rawDur);
        if (curOrigIdx < transByOrigIdx.size()) {
            line.translation = transByOrigIdx[curOrigIdx];
        }

        const std::wstring body = ln.substr(closeBr + 1);
        size_t p = 0;
        bool foundWordTag = false;
        while (p < body.size()) {
            const size_t lt = body.find(L'<', p);
            if (lt == std::wstring::npos) {
                if (!foundWordTag) {
                    line.text.append(body.substr(p));
                }
                break;
            }
            const size_t gt = body.find(L'>', lt + 1);
            if (gt == std::wstring::npos) {
                break;
            }
            const std::wstring tag = body.substr(lt + 1, gt - lt - 1);
            const size_t c1 = tag.find(L',');
            const size_t c2 = (c1 != std::wstring::npos) ? tag.find(L',', c1 + 1) : std::wstring::npos;
            if (c1 == std::wstring::npos) {
                p = gt + 1;
                continue;
            }
            foundWordTag = true;
            const int32_t wOff = static_cast<int32_t>(std::wcstol(tag.c_str(), nullptr, 10));
            const int32_t wDur = static_cast<int32_t>(std::wcstol(tag.c_str() + c1 + 1, nullptr, 10));
            (void)c2;

            const size_t nextLt = body.find(L'<', gt + 1);
            const std::wstring wordText = (nextLt == std::wstring::npos)
                ? body.substr(gt + 1)
                : body.substr(gt + 1, nextLt - (gt + 1));

            if (!wordText.empty()) {
                LyricWord w{};
                w.offsetMs = std::max<int32_t>(0, wOff);
                w.durationMs = std::max<int32_t>(0, wDur);
                w.textStart = static_cast<uint32_t>(line.text.size());
                w.textLen = static_cast<uint32_t>(wordText.size());
                line.text.append(wordText);
                line.words.push_back(w);
            }

            if (nextLt == std::wstring::npos) {
                break;
            }
            p = nextLt;
        }

        if (TrimWide(line.text).empty()) {
            continue;
        }
        outLines.push_back(std::move(line));
    }

    FilterLeadingCredits(outLines, title);

    std::stable_sort(outLines.begin(), outLines.end(), [](const LyricLine& a, const LyricLine& b) {
        return a.startMs < b.startMs;
    });

    for (size_t i = 0; i < outLines.size(); ++i) {
        if (outLines[i].durationMs <= 0 && i + 1 < outLines.size()) {
            outLines[i].durationMs = std::max<int64_t>(500, outLines[i + 1].startMs - outLines[i].startMs);
        }
        if (!outLines[i].words.empty()) {
            outHasWords = true;
        }
        if (!outLines[i].translation.empty()) {
            outHasTrans = true;
        }
    }

    return !outLines.empty();
}

bool ParseLrcText(
    const std::wstring& lrcText,
    const std::wstring& title,
    std::vector<LyricLine>& outLines
) {
    outLines.clear();
    int64_t offsetMs = 0;

    size_t pos = 0;
    while (pos < lrcText.size()) {
        size_t nl = lrcText.find(L'\n', pos);
        std::wstring ln = (nl == std::wstring::npos) ? lrcText.substr(pos) : lrcText.substr(pos, nl - pos);
        if (!ln.empty() && ln.back() == L'\r') {
            ln.pop_back();
        }
        if (nl == std::wstring::npos) {
            pos = lrcText.size();
        } else {
            pos = nl + 1;
        }

        if (ln.size() > 10 && ln.rfind(L"[offset:", 0) == 0 && ln.back() == L']') {
            offsetMs = std::clamp<int64_t>(std::wcstoll(ln.c_str() + 8, nullptr, 10), -10000, 10000);
            continue;
        }

        std::vector<int64_t> timestamps;
        size_t cur = 0;
        while (cur < ln.size() && ln[cur] == L'[') {
            const size_t closeBr = ln.find(L']', cur + 1);
            if (closeBr == std::wstring::npos) {
                break;
            }
            const std::wstring tag = ln.substr(cur + 1, closeBr - cur - 1);
            const size_t colon = tag.find(L':');
            if (colon != std::wstring::npos && colon > 0 && std::iswdigit(tag[0])) {
                int mins = static_cast<int>(std::wcstol(tag.c_str(), nullptr, 10));
                double secs = std::wcstod(tag.c_str() + colon + 1, nullptr);
                int64_t tsMs = static_cast<int64_t>(mins) * 60000 + static_cast<int64_t>(std::llround(secs * 1000.0));
                timestamps.push_back(std::max<int64_t>(0, tsMs - offsetMs));
                cur = closeBr + 1;
            } else {
                break;
            }
        }

        if (timestamps.empty()) {
            continue;
        }
        const std::wstring text = TrimWide(ln.substr(cur));
        if (text.empty()) {
            continue;
        }
        for (int64_t ts : timestamps) {
            LyricLine line{};
            line.startMs = ts;
            line.text = text;
            outLines.push_back(std::move(line));
        }
    }

    FilterLeadingCredits(outLines, title);

    std::stable_sort(outLines.begin(), outLines.end(), [](const LyricLine& a, const LyricLine& b) {
        return a.startMs < b.startMs;
    });

    for (size_t i = 0; i < outLines.size(); ++i) {
        if (i + 1 < outLines.size()) {
            outLines[i].durationMs = std::max<int64_t>(500, outLines[i + 1].startMs - outLines[i].startMs);
        } else {
            outLines[i].durationMs = 5000;
        }
    }

    return !outLines.empty();
}

bool DecryptAndParseKrcPayload(
    const std::wstring& b64Content,
    const std::wstring& title,
    std::vector<LyricLine>& outLines,
    bool& outHasWords,
    bool& outHasTrans
) {
    std::vector<uint8_t> raw;
    if (!Base64Decode(b64Content, raw) || raw.size() <= 10) {
        return false;
    }
    if (std::memcmp(raw.data(), "krc1", 4) != 0) {
        return false;
    }

    static constexpr uint8_t kKrcKey[16] = {
        0x40, 0x47, 0x61, 0x77, 0x5E, 0x32, 0x74, 0x47,
        0x51, 0x36, 0x31, 0x2D, 0xCE, 0xD2, 0x6E, 0x69
    };

    const size_t zLen = raw.size() - 4;
    for (size_t i = 0; i < zLen; ++i) {
        raw[4 + i] ^= kKrcKey[i & 15u];
    }

    std::vector<uint8_t> inflated;
    if (!ZlibDecompress(raw.data() + 4, zLen, inflated, 512 * 1024)) {
        return false;
    }

    const std::wstring krcText = Utf8ToWide(reinterpret_cast<const char*>(inflated.data()), inflated.size());
    if (krcText.empty()) {
        return false;
    }

    return ParseKrcText(krcText, title, outLines, outHasWords, outHasTrans);
}

LyricLine MakeMockWordTimedLine(int64_t startMs, int64_t durMs, const std::wstring& text, const std::wstring& trans) {
    LyricLine line{};
    line.startMs = startMs;
    line.durationMs = durMs;
    line.text = text;
    line.translation = trans;

    // Split by space (keeping trailing spaces with each word) for smooth word-by-word karaoke sweep
    std::vector<std::pair<uint32_t, uint32_t>> spans;
    size_t i = 0;
    while (i < text.size()) {
        size_t sp = text.find(L' ', i);
        if (sp == std::wstring::npos) {
            spans.emplace_back(static_cast<uint32_t>(i), static_cast<uint32_t>(text.size() - i));
            break;
        }
        spans.emplace_back(static_cast<uint32_t>(i), static_cast<uint32_t>(sp - i + 1));
        i = sp + 1;
    }
    if (!spans.empty()) {
        const double totalChars = static_cast<double>(std::max<size_t>(1, text.size()));
        int32_t cursorMs = 0;
        for (size_t k = 0; k < spans.size(); ++k) {
            int32_t wDur = static_cast<int32_t>(std::llround(static_cast<double>(durMs) * spans[k].second / totalChars));
            wDur = std::max<int32_t>(120, wDur);
            if (k + 1 == spans.size()) {
                wDur = std::max<int32_t>(120, static_cast<int32_t>(durMs) - cursorMs);
            }
            line.words.push_back(LyricWord{ cursorMs, wDur, spans[k].first, spans[k].second });
            cursorMs += wDur;
        }
    }
    return line;
}

} // namespace

LyricsService::~LyricsService() {
    Stop();
}

void LyricsService::Start(HWND notifyHwnd, bool mockMode) {
    Stop();
    m_notifyHwnd = notifyHwnd;
    m_mockMode = mockMode;

    if (m_mockMode) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_stop = false;
        m_hasPending = false;
    }
    m_worker = std::thread(&LyricsService::WorkerLoop, this);
}

void LyricsService::Stop() {
    m_requestSeq.fetch_add(1);
    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_stop = true;
        m_hasPending = false;
    }
    m_wakeCv.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
    m_notifyHwnd = nullptr;
}

void LyricsService::Clear() {
    m_requestSeq.fetch_add(1);
    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_hasPending = false;
    }
    {
        std::lock_guard<std::mutex> lock(m_snapMutex);
        m_snapshot = {};
        m_snapshot.status = LyricsStatus::Idle;
        m_snapshot.version = ++m_version;
    }
}

void LyricsService::RequestTrack(
    const std::wstring& trackKey,
    const std::wstring& title,
    const std::wstring& artist,
    int64_t durationMs
) {
    if (m_mockMode) {
        PopulateMockLyrics(trackKey);
        if (m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_LYRICS, 0, 0);
        }
        return;
    }

    const uint64_t seq = m_requestSeq.fetch_add(1) + 1;
    {
        std::lock_guard<std::mutex> lock(m_snapMutex);
        m_snapshot = {};
        m_snapshot.status = LyricsStatus::Loading;
        m_snapshot.trackKey = trackKey;
        m_snapshot.version = ++m_version;
    }

    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_pending = PendingRequest{ seq, trackKey, title, artist, durationMs };
        m_hasPending = true;
    }
    m_wakeCv.notify_one();
}

LyricsSnapshot LyricsService::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(m_snapMutex);
    return m_snapshot;
}

void LyricsService::PopulateMockLyrics(const std::wstring& trackKey) {
    auto lines = std::make_shared<std::vector<LyricLine>>();
    // Mock lines anchored around 156000ms (02:36) with varied lengths for dynamic notch testing
    lines->push_back(MakeMockWordTimedLine(140000, 3800, L"How much money you got? (A lot)", L"你到底有多少钱？（很多）"));
    lines->push_back(MakeMockWordTimedLine(144000, 3800, L"How many problems you got? (A lot)", L"你到底有多少麻烦？（很多）"));
    lines->push_back(MakeMockWordTimedLine(148000, 3800, L"How many people done doubted you? (A lot)", L"有多少人曾怀疑过你？（很多）"));
    lines->push_back(MakeMockWordTimedLine(152000, 3600, L"How many faking they streams? (A lot)", L"有多少人在刷假流量？（很多）"));
    lines->push_back(MakeMockWordTimedLine(155800, 3600, L"You a stand up guy, I love seein' things like that", L"你是个顶天立地的人，我欣赏这样的做派"));
    lines->push_back(MakeMockWordTimedLine(159600, 2600, L"Question", L"问一个问题"));
    lines->push_back(MakeMockWordTimedLine(162400, 4200, L"How many faking they streams? Getting they plays from machines?", L"有多少人在伪造播放量？靠机器刷出数据？"));
    lines->push_back(MakeMockWordTimedLine(166800, 3800, L"I can see behind the smoke and mirrors", L"我看穿了这烟雾与镜花水月"));
    lines->push_back(MakeMockWordTimedLine(170800, 4200, L"Every single bar feels lighter when the truth shines through", L"当真相闪耀时，每一句韵脚都显得格外坦荡"));

    std::lock_guard<std::mutex> lock(m_snapMutex);
    m_snapshot = {};
    m_snapshot.status = LyricsStatus::Ready;
    m_snapshot.trackKey = trackKey;
    m_snapshot.lines = std::move(lines);
    m_snapshot.hasWordTiming = true;
    m_snapshot.hasTranslation = true;
    m_snapshot.version = ++m_version;
}

bool LyricsService::FetchKugouLyricsSync(
    const std::wstring& rawTitle,
    const std::wstring& rawArtist,
    int64_t durationMs,
    std::vector<LyricLine>& outLines,
    bool& outHasWords,
    bool& outHasTrans,
    const std::function<bool()>& isCancelled
) {
    outLines.clear();
    outHasWords = false;
    outHasTrans = false;

    std::wstring title = rawTitle;
    std::wstring artist = rawArtist;
    CleanTrackMetadata(title, artist);
    if (title.empty()) {
        return false;
    }

    WinHttpHandle hSession(WinHttpOpen(
        L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) Wacove/" WACOVE_VERSION_WSTR,
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0
    ));
    if (!hSession) {
        Log::Warn(L"Lyrics: WinHttpOpen failed (%lu)", GetLastError());
        return false;
    }

    const std::wstring queryTitleLower = ToLowerWide(title);
    const std::wstring normTitle = NormalizeForMatch(title);
    const auto artistTokens = SplitArtistTokens(artist);

    // Step 1: Kugou Song Search on mobilecdn.kugou.com (HTTP port 80) to obtain exact song hash
    std::wstring bestHash;
    int64_t bestDurMs = durationMs;
    {
        const std::wstring keyword = artist.empty() ? title : (artist + L" " + title);
        const std::wstring path =
            L"/api/v3/search/song?format=json&keyword=" + UrlEncodeUtf8(keyword) +
            L"&page=1&pagesize=8&showtype=1";

        std::string body;
        if (HttpGetPlain(hSession.Get(), L"mobilecdn.kugou.com", path, body, isCancelled)) {
            JsonObject root{ nullptr };
            if (JsonObject::TryParse(Utf8ToWide(body.data(), body.size()), root) && root) {
                if (JsonObject data = JsonGetObject(root, L"data")) {
                    if (JsonArray info = JsonGetArray(data, L"info")) {
                        int bestScore = 0;
                        for (uint32_t i = 0; i < info.Size(); ++i) {
                            auto itemVal = info.GetAt(i);
                            if (!itemVal || itemVal.ValueType() != JsonValueType::Object) continue;
                            JsonObject item = itemVal.GetObject();

                            const std::wstring songName = JsonGetString(item, L"songname");
                            const std::wstring singerName = JsonGetString(item, L"singername");
                            const std::wstring hash = JsonGetString(item, L"hash");
                            const int64_t itemDurMs = static_cast<int64_t>(std::llround(JsonGetNumber(item, L"duration", 0.0))) * 1000;
                            if (hash.empty()) continue;

                            int score = 10;
                            const std::wstring normSong = NormalizeForMatch(songName);
                            if (!normTitle.empty() && !normSong.empty()) {
                                if (normSong == normTitle) {
                                    score += 60;
                                } else if (normSong.find(normTitle) != std::wstring::npos ||
                                           normTitle.find(normSong) != std::wstring::npos) {
                                    score += 35;
                                }
                            }

                            if (ContainsUnwantedVariant(ToLowerWide(songName), queryTitleLower)) {
                                score -= 45;
                            }

                            if (!artistTokens.empty()) {
                                const std::wstring normSinger = NormalizeForMatch(singerName);
                                for (const auto& tok : artistTokens) {
                                    if (normSinger.find(tok) != std::wstring::npos) {
                                        score += 40;
                                        break;
                                    }
                                }
                            }

                            if (durationMs > 0 && itemDurMs > 0) {
                                const int64_t diff = std::llabs(itemDurMs - durationMs);
                                if (diff <= 2500) score += 35;
                                else if (diff <= 6000) score += 15;
                                else if (diff > 20000) score -= 30;
                            }

                            if (score > bestScore) {
                                bestScore = score;
                                bestHash = hash;
                                if (durationMs <= 0 && itemDurMs > 0) {
                                    bestDurMs = itemDurMs;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    if (isCancelled && isCancelled()) {
        return false;
    }

    // Step 2: Kugou Lyrics Candidate Search on lyrics.kugou.com
    struct Candidate {
        std::wstring id;
        std::wstring accesskey;
        int rank = -9999;
    };
    Candidate bestCand{};

    auto searchCandidates = [&](const std::wstring& kw, const std::wstring& hash) {
        std::wstring path =
            L"/search?ver=1&man=yes&client=pc&keyword=" + UrlEncodeUtf8(kw) +
            L"&duration=" + std::to_wstring(std::max<int64_t>(0, bestDurMs)) +
            L"&hash=" + UrlEncodeUtf8(hash);

        std::string body;
        if (!HttpGetPlain(hSession.Get(), L"lyrics.kugou.com", path, body, isCancelled)) {
            return;
        }
        JsonObject root{ nullptr };
        if (!JsonObject::TryParse(Utf8ToWide(body.data(), body.size()), root) || !root) {
            return;
        }
        JsonArray cands = JsonGetArray(root, L"candidates");
        if (!cands || cands.Size() == 0) {
            return;
        }

        for (uint32_t i = 0; i < cands.Size(); ++i) {
            auto cv = cands.GetAt(i);
            if (!cv || cv.ValueType() != JsonValueType::Object) continue;
            JsonObject c = cv.GetObject();

            const std::wstring id = JsonGetString(c, L"id");
            const std::wstring accesskey = JsonGetString(c, L"accesskey");
            if (id.empty() || accesskey.empty()) continue;

            const std::wstring song = JsonGetString(c, L"song");
            const int krcType = static_cast<int>(std::llround(JsonGetNumber(c, L"krctype", 0.0)));
            const int krcScore = static_cast<int>(std::llround(JsonGetNumber(c, L"score", 0.0)));
            const int64_t cDurMs = static_cast<int64_t>(std::llround(JsonGetNumber(c, L"duration", 0.0)));

            int rank = krcScore / 4;
            if (krcType == 2) rank += 18;
            else if (krcType == 1) rank += 8;

            if (ContainsUnwantedVariant(ToLowerWide(song), queryTitleLower)) {
                rank -= 40;
            }
            if (bestDurMs > 0 && cDurMs > 0) {
                const int64_t diff = std::llabs(cDurMs - bestDurMs);
                if (diff <= 2500) rank += 25;
                else if (diff <= 6000) rank += 10;
                else if (diff > 20000) rank -= 25;
            }

            if (rank > bestCand.rank) {
                bestCand.id = id;
                bestCand.accesskey = accesskey;
                bestCand.rank = rank;
            }
        }
    };

    if (!bestHash.empty()) {
        searchCandidates(title, bestHash);
    }
    if (bestCand.id.empty() && !(isCancelled && isCancelled())) {
        const std::wstring fallbackKw = artist.empty() ? title : (artist + L" " + title);
        searchCandidates(fallbackKw, L"");
    }

    if (bestCand.id.empty() || (isCancelled && isCancelled())) {
        Log::Info(L"Lyrics: no Kugou candidates for '%s' - '%s'", title.c_str(), artist.c_str());
        return false;
    }

    // Step 3: Download KRC (preferred, word-by-word + translation), fallback to LRC
    {
        const std::wstring krcPath =
            L"/download?ver=1&client=pc&id=" + UrlEncodeUtf8(bestCand.id) +
            L"&accesskey=" + UrlEncodeUtf8(bestCand.accesskey) +
            L"&fmt=krc&charset=utf8";

        std::string body;
        if (HttpGetPlain(hSession.Get(), L"lyrics.kugou.com", krcPath, body, isCancelled)) {
            JsonObject root{ nullptr };
            if (JsonObject::TryParse(Utf8ToWide(body.data(), body.size()), root) && root) {
                const std::wstring b64 = JsonGetString(root, L"content");
                if (!b64.empty() && DecryptAndParseKrcPayload(b64, title, outLines, outHasWords, outHasTrans)) {
                    Log::Info(L"Lyrics: fetched KRC (%zu lines, words=%d, trans=%d) for '%s'",
                        outLines.size(), outHasWords ? 1 : 0, outHasTrans ? 1 : 0, title.c_str());
                    return true;
                }
            }
        }
    }

    if (isCancelled && isCancelled()) {
        return false;
    }

    // LRC Fallback
    {
        const std::wstring lrcPath =
            L"/download?ver=1&client=pc&id=" + UrlEncodeUtf8(bestCand.id) +
            L"&accesskey=" + UrlEncodeUtf8(bestCand.accesskey) +
            L"&fmt=lrc&charset=utf8";

        std::string body;
        if (HttpGetPlain(hSession.Get(), L"lyrics.kugou.com", lrcPath, body, isCancelled)) {
            JsonObject root{ nullptr };
            if (JsonObject::TryParse(Utf8ToWide(body.data(), body.size()), root) && root) {
                const std::wstring b64 = JsonGetString(root, L"content");
                std::vector<uint8_t> raw;
                if (!b64.empty() && Base64Decode(b64, raw)) {
                    const std::wstring lrcText = Utf8ToWide(reinterpret_cast<const char*>(raw.data()), raw.size());
                    if (ParseLrcText(lrcText, title, outLines)) {
                        Log::Info(L"Lyrics: fetched LRC fallback (%zu lines) for '%s'", outLines.size(), title.c_str());
                        return true;
                    }
                }
            }
        }
    }

    return false;
}

void LyricsService::WorkerLoop() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    while (true) {
        PendingRequest req{};
        {
            std::unique_lock<std::mutex> lock(m_wakeMutex);
            m_wakeCv.wait(lock, [this]() { return m_stop || m_hasPending; });
            if (m_stop) {
                break;
            }
            req = std::move(m_pending);
            m_hasPending = false;
        }

        auto isCancelled = [this, seq = req.seq]() -> bool {
            return m_stop || m_requestSeq.load() != seq;
        };

        auto lines = std::make_shared<std::vector<LyricLine>>();
        bool hasWords = false;
        bool hasTrans = false;
        bool ok = false;

        try {
            ok = FetchKugouLyricsSync(
                req.title, req.artist, req.durationMs,
                *lines, hasWords, hasTrans, isCancelled
            );
        } catch (const winrt::hresult_error& e) {
            Log::Warn(L"Lyrics WinRT error: 0x%08X %s", static_cast<unsigned>(e.code().value), e.message().c_str());
            ok = false;
        } catch (...) {
            Log::Warn(L"Lyrics worker unexpected exception");
            ok = false;
        }

        if (isCancelled()) {
            continue; // Stale track response; discard silently
        }

        {
            std::lock_guard<std::mutex> lock(m_snapMutex);
            if (m_requestSeq.load() != req.seq) {
                continue;
            }
            m_snapshot = {};
            m_snapshot.trackKey = req.trackKey;
            if (ok && !lines->empty()) {
                m_snapshot.status = LyricsStatus::Ready;
                m_snapshot.lines = std::move(lines);
                m_snapshot.hasWordTiming = hasWords;
                m_snapshot.hasTranslation = hasTrans;
            } else {
                m_snapshot.status = LyricsStatus::Empty;
            }
            m_snapshot.version = ++m_version;
        }

        if (m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_LYRICS, 0, 0);
        }
    }

    winrt::uninit_apartment();
}

} // namespace yland
