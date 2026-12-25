#include "WeatherService.h"
#include "Log.h"
#include "NotchWindow.h"
#include "Version.h"

#include <windows.h>
#include <winhttp.h>

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Devices.Geolocation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <functional>
#include <string>
#include <vector>

namespace yland {

namespace {

using namespace winrt::Windows::Data::Json;

class ScopedHttpHandle {
public:
    ScopedHttpHandle() = default;
    explicit ScopedHttpHandle(HINTERNET h) : m_h(h) {}
    ~ScopedHttpHandle() { Reset(); }

    ScopedHttpHandle(const ScopedHttpHandle&) = delete;
    ScopedHttpHandle& operator=(const ScopedHttpHandle&) = delete;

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

std::wstring CodePageToWide(UINT cp, const char* data, size_t size) {
    if (!data || size == 0) {
        return {};
    }
    if (cp == CP_UTF8 && size >= 3 &&
        static_cast<uint8_t>(data[0]) == 0xEF &&
        static_cast<uint8_t>(data[1]) == 0xBB &&
        static_cast<uint8_t>(data[2]) == 0xBF) {
        data += 3;
        size -= 3;
    }
    if (size == 0) {
        return {};
    }
    int len = MultiByteToWideChar(cp, 0, data, static_cast<int>(size), nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(cp, 0, data, static_cast<int>(size), out.data(), len);
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) {
        return {};
    }
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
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

bool HttpGetHttpsAttempt(
    DWORD accessType,
    const wchar_t* host,
    const std::wstring& path,
    std::string& outBody,
    const std::function<bool()>& isCancelled
) {
    outBody.clear();
    if (!host || (isCancelled && isCancelled())) {
        return false;
    }

    ScopedHttpHandle hSession(WinHttpOpen(
        L"Wacove/" WACOVE_VERSION_WSTR,
        accessType,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0
    ));
    if (!hSession) {
        return false;
    }
    WinHttpSetTimeouts(hSession.Get(), 2500, 3000, 3000, 4000);

    ScopedHttpHandle hConnect(WinHttpConnect(hSession.Get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!hConnect) {
        return false;
    }

    ScopedHttpHandle hRequest(WinHttpOpenRequest(
        hConnect.Get(),
        L"GET",
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE
    ));
    if (!hRequest) {
        return false;
    }

    WinHttpSetTimeouts(hRequest.Get(), 2500, 3000, 3000, 4000);

    if (!WinHttpSendRequest(
        hRequest.Get(),
        WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0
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

    constexpr size_t kMaxBytes = 64 * 1024;
    for (;;) {
        if (isCancelled && isCancelled()) {
            outBody.clear();
            return false;
        }
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest.Get(), &avail)) {
            outBody.clear();
            return false;
        }
        if (avail == 0) {
            break;
        }
        if (outBody.size() + avail > kMaxBytes) {
            avail = static_cast<DWORD>(kMaxBytes - outBody.size());
        }
        if (avail == 0) {
            break;
        }
        const size_t oldSz = outBody.size();
        outBody.resize(oldSz + avail);
        DWORD readBytes = 0;
        if (!WinHttpReadData(hRequest.Get(), outBody.data() + oldSz, avail, &readBytes)) {
            outBody.clear();
            return false;
        }
        outBody.resize(oldSz + readBytes);
        if (readBytes == 0 || outBody.size() >= kMaxBytes) {
            break;
        }
    }

    return !outBody.empty();
}

bool HttpGetHttps(
    const wchar_t* host,
    const std::wstring& path,
    bool preferDirectNoProxy,
    std::string& outBody,
    const std::function<bool()>& isCancelled
) {
    if (preferDirectNoProxy) {
        if (HttpGetHttpsAttempt(WINHTTP_ACCESS_TYPE_NO_PROXY, host, path, outBody, isCancelled)) {
            return true;
        }
        if (isCancelled && isCancelled()) {
            return false;
        }
    }
    return HttpGetHttpsAttempt(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, host, path, outBody, isCancelled);
}

std::wstring TryGetJsonString(const JsonObject& obj, const wchar_t* key) {
    try {
        if (!obj.HasKey(key)) {
            return {};
        }
        auto val = obj.GetNamedValue(key);
        if (val.ValueType() == JsonValueType::String) {
            return std::wstring(val.GetString().c_str());
        }
    } catch (...) {
    }
    return {};
}

bool TryGetJsonNumber(const JsonObject& obj, const wchar_t* key, double& outNum) {
    try {
        if (!obj.HasKey(key)) {
            return false;
        }
        auto val = obj.GetNamedValue(key);
        if (val.ValueType() == JsonValueType::Number) {
            outNum = val.GetNumber();
            return true;
        }
    } catch (...) {
    }
    return false;
}

std::wstring FormatDisplayCity(const std::wstring& raw) {
    std::wstring s = TrimWide(raw);
    if (s.size() >= 3 && s.back() == L'市') {
        s.pop_back();
    }
    return s;
}

std::wstring NormalizeProvinceStem(const std::wstring& pro) {
    std::wstring s = TrimWide(pro);
    if (s.size() >= 3 && (s.back() == L'省' || s.back() == L'市')) {
        s.pop_back();
    }
    return s;
}

bool IsLikelyBareChineseCity(const std::wstring& s) {
    if (s.size() < 2 || s.size() > 4) {
        return false;
    }
    for (wchar_t ch : s) {
        if (ch < 0x4E00 || ch > 0x9FFF) {
            return false;
        }
    }
    const wchar_t last = s.back();
    return last != L'市' && last != L'区' && last != L'县' && last != L'州' && last != L'盟';
}

bool GeocodeViaOpenMeteo(
    const std::wstring& queryName,
    const std::wstring& preferProStem,
    bool preferChina,
    double& outLat,
    double& outLon,
    std::wstring& outDisplayName,
    const std::function<bool()>& isCancelled
) {
    const std::wstring path =
        L"/v1/search?name=" + UrlEncodeUtf8(queryName) + L"&count=8&language=zh&format=json";
    std::string body;
    if (!HttpGetHttps(L"geocoding-api.open-meteo.com", path, false, body, isCancelled)) {
        return false;
    }

    const std::wstring wideJson = CodePageToWide(CP_UTF8, body.data(), body.size());
    JsonObject root{ nullptr };
    if (!JsonObject::TryParse(winrt::hstring(wideJson), root) || !root || !root.HasKey(L"results")) {
        return false;
    }

    auto resultsVal = root.GetNamedValue(L"results");
    if (resultsVal.ValueType() != JsonValueType::Array) {
        return false;
    }
    auto arr = resultsVal.GetArray();
    if (arr.Size() == 0) {
        return false;
    }

    bool found = false;
    int64_t bestScore = -1;
    double bestLat = 0.0;
    double bestLon = 0.0;
    std::wstring bestName;

    for (uint32_t i = 0; i < arr.Size(); ++i) {
        auto itemVal = arr.GetAt(i);
        if (itemVal.ValueType() != JsonValueType::Object) {
            continue;
        }
        auto obj = itemVal.GetObject();
        double lat = 0.0, lon = 0.0;
        if (!TryGetJsonNumber(obj, L"latitude", lat) || !TryGetJsonNumber(obj, L"longitude", lon)) {
            continue;
        }
        double pop = 0.0;
        TryGetJsonNumber(obj, L"population", pop);

        const std::wstring cc = TryGetJsonString(obj, L"country_code");
        const std::wstring admin1 = TryGetJsonString(obj, L"admin1");
        const std::wstring name = TryGetJsonString(obj, L"name");

        int64_t score = static_cast<int64_t>(std::max(0.0, pop));
        if (preferChina && cc == L"CN") {
            score += 1000000000LL;
        }
        if (!preferProStem.empty() && admin1.find(preferProStem) != std::wstring::npos) {
            score += 500000000LL;
        }

        if (!found || score > bestScore) {
            found = true;
            bestScore = score;
            bestLat = lat;
            bestLon = lon;
            bestName = name;
        }
    }

    if (!found) {
        return false;
    }
    outLat = bestLat;
    outLon = bestLon;
    outDisplayName = FormatDisplayCity(bestName.empty() ? queryName : bestName);
    return true;
}

bool ReverseGeocodeCity(
    double lat,
    double lon,
    std::wstring& outDisplayCity,
    const std::function<bool()>& isCancelled
) {
    // 1. Fast, zero-key BigDataCloud reverse geocode (returns clean Simplified Chinese prefecture city name)
    {
        wchar_t pathBuf[256]{};
        _snwprintf_s(
            pathBuf, _TRUNCATE,
            L"/data/reverse-geocode-client?latitude=%.4f&longitude=%.4f&localityLanguage=zh-Hans",
            lat, lon
        );
        std::string body;
        if (HttpGetHttps(L"api.bigdatacloud.net", pathBuf, true, body, isCancelled)) {
            const std::wstring wideJson = CodePageToWide(CP_UTF8, body.data(), body.size());
            JsonObject root{ nullptr };
            if (JsonObject::TryParse(winrt::hstring(wideJson), root) && root) {
                std::wstring city = TrimWide(TryGetJsonString(root, L"city"));
                if (city.empty()) {
                    city = TrimWide(TryGetJsonString(root, L"principalSubdivision"));
                }
                if (city.empty()) {
                    city = TrimWide(TryGetJsonString(root, L"locality"));
                }
                if (!city.empty()) {
                    outDisplayCity = FormatDisplayCity(city);
                    return true;
                }
            }
        }
    }

    if (isCancelled && isCancelled()) {
        return false;
    }

    // 2. OpenStreetMap Nominatim fallback
    {
        wchar_t pathBuf[256]{};
        _snwprintf_s(
            pathBuf, _TRUNCATE,
            L"/reverse?format=jsonv2&lat=%.4f&lon=%.4f&zoom=10&accept-language=zh-CN",
            lat, lon
        );
        std::string body;
        if (HttpGetHttps(L"nominatim.openstreetmap.org", pathBuf, false, body, isCancelled)) {
            const std::wstring wideJson = CodePageToWide(CP_UTF8, body.data(), body.size());
            JsonObject root{ nullptr };
            if (JsonObject::TryParse(winrt::hstring(wideJson), root) && root && root.HasKey(L"address")) {
                auto addrVal = root.GetNamedValue(L"address");
                if (addrVal.ValueType() == JsonValueType::Object) {
                    auto addr = addrVal.GetObject();
                    std::wstring city = TrimWide(TryGetJsonString(addr, L"city"));
                    if (city.empty()) city = TrimWide(TryGetJsonString(addr, L"municipality"));
                    if (city.empty()) city = TrimWide(TryGetJsonString(addr, L"county"));
                    if (city.empty()) city = TrimWide(TryGetJsonString(addr, L"state"));
                    if (!city.empty()) {
                        outDisplayCity = FormatDisplayCity(city);
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

bool TryWindowsNativeGeolocation(
    double& outLat,
    double& outLon,
    std::wstring& outDisplayCity,
    const std::function<bool()>& isCancelled
) {
    if (isCancelled && isCancelled()) {
        return false;
    }
    try {
        using namespace winrt::Windows::Devices::Geolocation;

        auto accessOp = Geolocator::RequestAccessAsync();
        if (accessOp.wait_for(std::chrono::milliseconds(1800)) != winrt::Windows::Foundation::AsyncStatus::Completed) {
            accessOp.Cancel();
            return false;
        }
        if (accessOp.GetResults() != GeolocationAccessStatus::Allowed) {
            return false;
        }

        Geolocator locator;
        locator.DesiredAccuracyInMeters(1000);
        auto posOp = locator.GetGeopositionAsync(
            std::chrono::minutes(30),
            std::chrono::milliseconds(4500)
        );
        if (posOp.wait_for(std::chrono::milliseconds(5000)) != winrt::Windows::Foundation::AsyncStatus::Completed) {
            posOp.Cancel();
            return false;
        }
        auto pos = posOp.GetResults();
        if (!pos || !pos.Coordinate() || !pos.Coordinate().Point()) {
            return false;
        }

        const auto coord = pos.Coordinate();
        const auto src = coord.PositionSource();
        const double accM = coord.Accuracy();
        // Reject coarse OS IP-only guesses (>5km) so we fall through to domestic direct IP providers;
        // accept true Wi-Fi / GPS / Cellular physical positioning (typically 30..500m accuracy!).
        if (src == PositionSource::IPAddress && accM > 5000.0) {
            return false;
        }

        const auto pt = coord.Point().Position();
        if (std::fabs(pt.Latitude) < 1e-4 && std::fabs(pt.Longitude) < 1e-4) {
            return false;
        }

        std::wstring city;
        if (!ReverseGeocodeCity(pt.Latitude, pt.Longitude, city, isCancelled) || city.empty()) {
            return false;
        }

        outLat = pt.Latitude;
        outLon = pt.Longitude;
        outDisplayCity = std::move(city);
        Log::Info(L"Weather geo: Windows native location (src=%d acc=%.0fm lat=%.4f lon=%.4f) -> '%s'",
                  static_cast<int>(src), accM, outLat, outLon, outDisplayCity.c_str());
        return true;
    } catch (...) {
        return false;
    }
}

bool ResolveCityAndCoords(
    const std::wstring& customCity,
    std::wstring& outDisplayCity,
    double& outLat,
    double& outLon,
    bool& outAutoLocated,
    const std::function<bool()>& isCancelled
) {
    const std::wstring trimmedCustom = TrimWide(customCity);
    if (!trimmedCustom.empty()) {
        outAutoLocated = false;
        if (IsLikelyBareChineseCity(trimmedCustom)) {
            if (GeocodeViaOpenMeteo(trimmedCustom + L"市", L"", true, outLat, outLon, outDisplayCity, isCancelled)) {
                return true;
            }
        }
        return GeocodeViaOpenMeteo(trimmedCustom, L"", false, outLat, outLon, outDisplayCity, isCancelled);
    }

    outAutoLocated = true;

    // Tier 1: Windows Native Location Service (Wi-Fi BSSID / GPS / Cell triangulation, ~50-200m accuracy;
    // completely immune to ISP IP-block drift like Tangshan->Langfang and VPN exits!)
    if (TryWindowsNativeGeolocation(outLat, outLon, outDisplayCity, isCancelled)) {
        return true;
    }

    if (isCancelled && isCancelled()) {
        return false;
    }

    // Tier 2a: Modern domestic direct IP lookup via IPIP.net (more accurate Chinese BGP/ISP pool data than PConline)
    {
        std::string ipipBody;
        if (HttpGetHttps(L"myip.ipip.net", L"/json", true, ipipBody, isCancelled)) {
            const std::wstring wideJson = TrimWide(CodePageToWide(CP_UTF8, ipipBody.data(), ipipBody.size()));
            JsonObject root{ nullptr };
            if (JsonObject::TryParse(winrt::hstring(wideJson), root) && root && root.HasKey(L"data")) {
                auto dataVal = root.GetNamedValue(L"data");
                if (dataVal.ValueType() == JsonValueType::Object) {
                    auto dataObj = dataVal.GetObject();
                    if (dataObj.HasKey(L"location")) {
                        auto locVal = dataObj.GetNamedValue(L"location");
                        if (locVal.ValueType() == JsonValueType::Array) {
                            auto arr = locVal.GetArray();
                            std::wstring rawCountry = (arr.Size() > 0 && arr.GetAt(0).ValueType() == JsonValueType::String)
                                ? TrimWide(arr.GetAt(0).GetString().c_str()) : L"";
                            std::wstring rawPro = (arr.Size() > 1 && arr.GetAt(1).ValueType() == JsonValueType::String)
                                ? TrimWide(arr.GetAt(1).GetString().c_str()) : L"";
                            std::wstring rawCity = (arr.Size() > 2 && arr.GetAt(2).ValueType() == JsonValueType::String)
                                ? TrimWide(arr.GetAt(2).GetString().c_str()) : L"";
                            const std::wstring queryCity = !rawCity.empty() ? rawCity : rawPro;
                            const bool inChina = (rawCountry == L"中国");
                            if (!queryCity.empty()) {
                                const std::wstring q = (inChina && IsLikelyBareChineseCity(queryCity))
                                    ? (queryCity + L"市") : queryCity;
                                if (GeocodeViaOpenMeteo(q, NormalizeProvinceStem(rawPro), inChina, outLat, outLon, outDisplayCity, isCancelled)) {
                                    outDisplayCity = FormatDisplayCity(queryCity);
                                    Log::Info(L"Weather geo: IPIP direct IP -> '%s'", outDisplayCity.c_str());
                                    return true;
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

    // Tier 2b: Secondary domestic direct IP lookup via PConline
    {
        std::string pcBody;
        if (HttpGetHttps(L"whois.pconline.com.cn", L"/ipJson.jsp?json=true", true, pcBody, isCancelled)) {
            const std::wstring wideJson = TrimWide(CodePageToWide(936, pcBody.data(), pcBody.size()));
            JsonObject root{ nullptr };
            if (JsonObject::TryParse(winrt::hstring(wideJson), root) && root) {
                const std::wstring rawCity = TrimWide(TryGetJsonString(root, L"city"));
                const std::wstring rawPro = TrimWide(TryGetJsonString(root, L"pro"));
                const std::wstring queryCity = !rawCity.empty() ? rawCity : rawPro;
                const std::wstring proStem = NormalizeProvinceStem(rawPro);

                if (!queryCity.empty()) {
                    if (GeocodeViaOpenMeteo(queryCity, proStem, true, outLat, outLon, outDisplayCity, isCancelled)) {
                        outDisplayCity = FormatDisplayCity(queryCity);
                        Log::Info(L"Weather geo: PConline direct IP -> '%s'", outDisplayCity.c_str());
                        return true;
                    }
                }
            }
        }
    }

    if (isCancelled && isCancelled()) {
        return false;
    }

    // Tier 3: International fallback via ipwho.is (returns Chinese city + direct lat/lon)
    std::string whoBody;
    if (HttpGetHttps(L"ipwho.is", L"/?lang=zh-CN&fields=success,city,latitude,longitude", false, whoBody, isCancelled)) {
        const std::wstring wideJson = CodePageToWide(CP_UTF8, whoBody.data(), whoBody.size());
        JsonObject root{ nullptr };
        if (JsonObject::TryParse(winrt::hstring(wideJson), root) && root) {
            double lat = 0.0, lon = 0.0;
            const std::wstring city = TryGetJsonString(root, L"city");
            if (!city.empty() && TryGetJsonNumber(root, L"latitude", lat) && TryGetJsonNumber(root, L"longitude", lon)) {
                outDisplayCity = FormatDisplayCity(city);
                outLat = lat;
                outLon = lon;
                Log::Info(L"Weather geo: ipwho.is fallback -> '%s'", outDisplayCity.c_str());
                return true;
            }
        }
    }

    return false;
}

void MapWmoCode(int code, bool isDay, WeatherCondition& outCond, std::wstring& outText) {
    switch (code) {
    case 0:
        outCond = isDay ? WeatherCondition::ClearDay : WeatherCondition::ClearNight;
        outText = L"晴";
        break;
    case 1:
        outCond = isDay ? WeatherCondition::PartlyCloudyDay : WeatherCondition::PartlyCloudyNight;
        outText = L"晴间多云";
        break;
    case 2:
        outCond = isDay ? WeatherCondition::PartlyCloudyDay : WeatherCondition::PartlyCloudyNight;
        outText = L"多云";
        break;
    case 3:
        outCond = WeatherCondition::Overcast;
        outText = L"阴";
        break;
    case 45:
    case 48:
        outCond = WeatherCondition::Fog;
        outText = L"雾";
        break;
    case 51:
    case 53:
    case 55:
        outCond = WeatherCondition::Drizzle;
        outText = L"小雨";
        break;
    case 56:
    case 57:
    case 66:
    case 67:
        outCond = WeatherCondition::Rain;
        outText = L"冻雨";
        break;
    case 61:
        outCond = WeatherCondition::Drizzle;
        outText = L"小雨";
        break;
    case 63:
        outCond = WeatherCondition::Rain;
        outText = L"中雨";
        break;
    case 65:
    case 82:
        outCond = WeatherCondition::HeavyRain;
        outText = L"大雨";
        break;
    case 71:
    case 77:
    case 85:
        outCond = WeatherCondition::Snow;
        outText = L"小雪";
        break;
    case 73:
        outCond = WeatherCondition::Snow;
        outText = L"中雪";
        break;
    case 75:
    case 86:
        outCond = WeatherCondition::Snow;
        outText = L"大雪";
        break;
    case 80:
    case 81:
        outCond = WeatherCondition::Rain;
        outText = L"阵雨";
        break;
    case 95:
    case 96:
    case 99:
        outCond = WeatherCondition::Thunderstorm;
        outText = L"雷阵雨";
        break;
    default:
        outCond = isDay ? WeatherCondition::PartlyCloudyDay : WeatherCondition::PartlyCloudyNight;
        outText = L"多云";
        break;
    }
}

int DayOfWeekGregorian(int y, int m, int d) {
    static constexpr int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 1 || m > 12) {
        return 0;
    }
    if (m < 3) {
        y -= 1;
    }
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

bool FetchOpenMeteoForecast(
    double lat,
    double lon,
    int& outTempC,
    int& outHighC,
    int& outLowC,
    int& outWmoCode,
    bool& outIsDay,
    std::array<DailyForecast, kMaxForecastDays>& outDaily,
    int& outDailyCount,
    const std::function<bool()>& isCancelled
) {
    wchar_t pathBuf[320]{};
    _snwprintf_s(
        pathBuf, _TRUNCATE,
        L"/v1/forecast?latitude=%.4f&longitude=%.4f&current=temperature_2m,weather_code,is_day&daily=weather_code,temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=5",
        lat, lon
    );

    std::string body;
    if (!HttpGetHttps(L"api.open-meteo.com", pathBuf, false, body, isCancelled)) {
        return false;
    }

    const std::wstring wideJson = CodePageToWide(CP_UTF8, body.data(), body.size());
    JsonObject root{ nullptr };
    if (!JsonObject::TryParse(winrt::hstring(wideJson), root) || !root || !root.HasKey(L"current")) {
        return false;
    }

    auto curVal = root.GetNamedValue(L"current");
    if (curVal.ValueType() != JsonValueType::Object) {
        return false;
    }
    auto cur = curVal.GetObject();

    double tempD = 0.0;
    double wmoD = 0.0;
    double isDayD = 1.0;
    if (!TryGetJsonNumber(cur, L"temperature_2m", tempD)) {
        return false;
    }
    TryGetJsonNumber(cur, L"weather_code", wmoD);
    TryGetJsonNumber(cur, L"is_day", isDayD);

    outTempC = static_cast<int>(std::lround(tempD));
    outWmoCode = static_cast<int>(std::lround(wmoD));
    outIsDay = (isDayD >= 0.5);
    outHighC = outTempC;
    outLowC = outTempC;
    outDailyCount = 0;

    if (root.HasKey(L"daily")) {
        auto dailyVal = root.GetNamedValue(L"daily");
        if (dailyVal.ValueType() == JsonValueType::Object) {
            auto daily = dailyVal.GetObject();
            if (daily.HasKey(L"temperature_2m_max")) {
                auto arrV = daily.GetNamedValue(L"temperature_2m_max");
                if (arrV.ValueType() == JsonValueType::Array && arrV.GetArray().Size() > 0 &&
                    arrV.GetArray().GetAt(0).ValueType() == JsonValueType::Number) {
                    outHighC = static_cast<int>(std::lround(arrV.GetArray().GetAt(0).GetNumber()));
                }
            }
            if (daily.HasKey(L"temperature_2m_min")) {
                auto arrV = daily.GetNamedValue(L"temperature_2m_min");
                if (arrV.ValueType() == JsonValueType::Array && arrV.GetArray().Size() > 0 &&
                    arrV.GetArray().GetAt(0).ValueType() == JsonValueType::Number) {
                    outLowC = static_cast<int>(std::lround(arrV.GetArray().GetAt(0).GetNumber()));
                }
            }

            try {
                auto getArr = [&](const wchar_t* key, JsonArray& out) -> bool {
                    if (!daily.HasKey(key)) {
                        return false;
                    }
                    auto v = daily.GetNamedValue(key);
                    if (v.ValueType() != JsonValueType::Array) {
                        return false;
                    }
                    out = v.GetArray();
                    return true;
                };
                JsonArray times{ nullptr };
                JsonArray codes{ nullptr };
                JsonArray highs{ nullptr };
                JsonArray lows{ nullptr };
                if (getArr(L"time", times) &&
                    getArr(L"weather_code", codes) &&
                    getArr(L"temperature_2m_max", highs) &&
                    getArr(L"temperature_2m_min", lows)) {
                    const uint32_t minSz = std::min({ times.Size(), codes.Size(), highs.Size(), lows.Size() });
                    const uint32_t n = std::min<uint32_t>(static_cast<uint32_t>(kMaxForecastDays), minSz);
                    for (uint32_t i = 0; i < n; ++i) {
                        auto tVal = times.GetAt(i);
                        auto cVal = codes.GetAt(i);
                        auto hVal = highs.GetAt(i);
                        auto lVal = lows.GetAt(i);
                        if (tVal.ValueType() != JsonValueType::String ||
                            cVal.ValueType() != JsonValueType::Number ||
                            hVal.ValueType() != JsonValueType::Number ||
                            lVal.ValueType() != JsonValueType::Number) {
                            continue;
                        }
                        const winrt::hstring hs = tVal.GetString();
                        int y = 0, m = 0, d = 0;
                        if (swscanf_s(hs.c_str(), L"%d-%d-%d", &y, &m, &d) != 3) {
                            continue;
                        }
                        WeatherCondition cond = WeatherCondition::ClearDay;
                        std::wstring ignoredText;
                        MapWmoCode(static_cast<int>(std::lround(cVal.GetNumber())), true, cond, ignoredText);
                        DailyForecast df{};
                        df.year = y;
                        df.month = m;
                        df.day = d;
                        df.weekday = DayOfWeekGregorian(y, m, d);
                        df.condition = cond;
                        df.highC = static_cast<int>(std::lround(hVal.GetNumber()));
                        df.lowC = static_cast<int>(std::lround(lVal.GetNumber()));
                        outDaily[static_cast<size_t>(outDailyCount++)] = df;
                    }
                }
            } catch (...) {
                outDailyCount = 0;
            }
        }
    }

    outHighC = std::max(outHighC, outTempC);
    outLowC = std::min(outLowC, outTempC);
    return true;
}

} // namespace

WeatherService::~WeatherService() {
    Stop();
}

void WeatherService::Start(HWND notifyHwnd, const std::wstring& customCity, bool mockMode) {
    Stop();
    m_notifyHwnd = notifyHwnd;
    m_customCity = customCity;
    m_mockMode = mockMode;

    if (m_mockMode) {
        {
            std::lock_guard<std::mutex> lock(m_snapMutex);
            m_snapshot = {};
            m_snapshot.ready = true;
            m_snapshot.autoLocated = true;
            m_snapshot.city = L"北京";
            m_snapshot.conditionText = L"多云";
            m_snapshot.condition = WeatherCondition::PartlyCloudyDay;
            m_snapshot.tempC = 12;
            m_snapshot.highC = 16;
            m_snapshot.lowC = 4;
            SYSTEMTIME stNow{};
            GetLocalTime(&stNow);
            FILETIME ftNow{};
            if (SystemTimeToFileTime(&stNow, &ftNow)) {
                ULARGE_INTEGER base{};
                base.LowPart = ftNow.dwLowDateTime;
                base.HighPart = ftNow.dwHighDateTime;
                static constexpr WeatherCondition kMockConds[kMaxForecastDays] = {
                    WeatherCondition::PartlyCloudyDay,
                    WeatherCondition::Overcast,
                    WeatherCondition::ClearDay,
                    WeatherCondition::Rain,
                    WeatherCondition::ClearDay
                };
                static constexpr int kMockLows[kMaxForecastDays] = { 4, 3, 1, 5, 2 };
                static constexpr int kMockHighs[kMaxForecastDays] = { 16, 12, 14, 9, 15 };
                for (int i = 0; i < kMaxForecastDays; ++i) {
                    ULARGE_INTEGER uli{};
                    uli.QuadPart = base.QuadPart + static_cast<ULONGLONG>(i) * 864000000000ULL;
                    FILETIME ftDay{};
                    ftDay.dwLowDateTime = uli.LowPart;
                    ftDay.dwHighDateTime = uli.HighPart;
                    SYSTEMTIME stDay{};
                    if (FileTimeToSystemTime(&ftDay, &stDay)) {
                        DailyForecast df{};
                        df.year = stDay.wYear;
                        df.month = stDay.wMonth;
                        df.day = stDay.wDay;
                        df.weekday = stDay.wDayOfWeek;
                        df.condition = kMockConds[i];
                        df.lowC = kMockLows[i];
                        df.highC = kMockHighs[i];
                        m_snapshot.daily[static_cast<size_t>(m_snapshot.dailyCount++)] = df;
                    }
                }
            }
            m_snapshot.version = 1;
        }
        if (m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_WEATHER, 0, 0);
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_stop = false;
        m_forceRefresh = false;
        m_invalidateGeo = false;
    }
    m_worker = std::thread(&WeatherService::WorkerLoop, this);
}

void WeatherService::UpdateCityAndRefresh(const std::wstring& customCity) {
    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_customCity = TrimWide(customCity);
        m_invalidateGeo = true;
        m_forceRefresh = true;
    }
    m_wakeCv.notify_all();
}

void WeatherService::ForceRefresh() {
    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_forceRefresh = true;
    }
    m_wakeCv.notify_all();
}

void WeatherService::Stop() {
    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_stop = true;
    }
    m_wakeCv.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
    m_notifyHwnd = nullptr;
}

WeatherSnapshot WeatherService::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(m_snapMutex);
    return m_snapshot;
}

void WeatherService::WorkerLoop() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    auto isCancelled = [this]() -> bool {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        return m_stop;
    };

    bool hasCoords = false;
    std::wstring cachedCity;
    double cachedLat = 0.0;
    double cachedLon = 0.0;
    bool cachedAuto = true;
    uint64_t lastGeoTickMs = 0;
    uint64_t version = 0;
    int failStreak = 0;

    static constexpr int kRetrySec[4] = { 15, 45, 120, 300 };
    static constexpr uint64_t kGeoCacheMs = 12ull * 3600ull * 1000ull; // Geolocation cached for 12 hours after startup
    static constexpr int kRefreshIntervalSec = 3600;                   // 1 hour idle sleep between weather updates

    while (!isCancelled()) {
        std::wstring activeCustomCity;
        bool forceGeo = false;
        {
            std::lock_guard<std::mutex> lock(m_wakeMutex);
            activeCustomCity = m_customCity;
            if (m_invalidateGeo) {
                forceGeo = true;
                m_invalidateGeo = false;
            }
            m_forceRefresh = false;
        }
        if (forceGeo) {
            hasCoords = false;
        }
        const uint64_t nowMs = GetTickCount64();
        const bool needGeo = !hasCoords || (nowMs - lastGeoTickMs >= kGeoCacheMs);

        if (needGeo) {
            std::wstring city;
            double lat = 0.0, lon = 0.0;
            bool autoLoc = true;
            if (ResolveCityAndCoords(activeCustomCity, city, lat, lon, autoLoc, isCancelled)) {
                cachedCity = std::move(city);
                cachedLat = lat;
                cachedLon = lon;
                cachedAuto = autoLoc;
                hasCoords = true;
                lastGeoTickMs = nowMs;
            }
        }

        bool fetched = false;
        if (hasCoords && !isCancelled()) {
            int tempC = 0, highC = 0, lowC = 0, wmoCode = 0;
            bool isDay = true;
            std::array<DailyForecast, kMaxForecastDays> daily{};
            int dailyCount = 0;
            if (FetchOpenMeteoForecast(cachedLat, cachedLon, tempC, highC, lowC, wmoCode, isDay, daily, dailyCount, isCancelled)) {
                WeatherCondition cond = WeatherCondition::ClearDay;
                std::wstring condText;
                MapWmoCode(wmoCode, isDay, cond, condText);

                {
                    std::lock_guard<std::mutex> lock(m_snapMutex);
                    m_snapshot.ready = true;
                    m_snapshot.autoLocated = cachedAuto;
                    m_snapshot.city = cachedCity;
                    m_snapshot.conditionText = condText;
                    m_snapshot.condition = cond;
                    m_snapshot.tempC = tempC;
                    m_snapshot.highC = highC;
                    m_snapshot.lowC = lowC;
                    m_snapshot.daily = daily;
                    m_snapshot.dailyCount = dailyCount;
                    m_snapshot.version = ++version;
                }
                Log::Info(
                    L"Weather updated: city='%s' temp=%dC (%d..%dC) cond='%s' (wmo=%d) days=%d",
                    cachedCity.c_str(), tempC, lowC, highC, condText.c_str(), wmoCode, dailyCount
                );
                if (m_notifyHwnd) {
                    PostMessageW(m_notifyHwnd, WM_APP_WEATHER, 0, 0);
                }
                fetched = true;
                failStreak = 0;
            }
        }

        int waitSec = kRefreshIntervalSec;
        if (!fetched) {
            const int idx = std::min(failStreak, 3);
            waitSec = kRetrySec[idx];
            ++failStreak;
        }

        std::unique_lock<std::mutex> lock(m_wakeMutex);
        m_wakeCv.wait_for(lock, std::chrono::seconds(waitSec), [this]() { return m_stop || m_forceRefresh; });
    }

    winrt::uninit_apartment();
}

} // namespace yland
