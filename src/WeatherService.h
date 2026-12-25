#pragma once

#include <windows.h>

#include <array>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace yland {

enum class WeatherCondition {
    ClearDay,
    ClearNight,
    PartlyCloudyDay,
    PartlyCloudyNight,
    Overcast,
    Fog,
    Drizzle,
    Rain,
    HeavyRain,
    Snow,
    Thunderstorm
};

struct DailyForecast {
    int year = 0;
    int month = 0;
    int day = 0;
    int weekday = 0; // 0 = Sunday
    WeatherCondition condition = WeatherCondition::ClearDay;
    int highC = 0;
    int lowC = 0;
};

constexpr int kMaxForecastDays = 5;

struct WeatherSnapshot {
    bool ready = false;
    bool autoLocated = true;
    std::wstring city;
    std::wstring conditionText;
    WeatherCondition condition = WeatherCondition::ClearDay;
    int tempC = 0;
    int highC = 0;
    int lowC = 0;
    std::array<DailyForecast, kMaxForecastDays> daily{};
    int dailyCount = 0;
    uint64_t version = 0;
};

class WeatherService {
public:
    WeatherService() = default;
    ~WeatherService();

    WeatherService(const WeatherService&) = delete;
    WeatherService& operator=(const WeatherService&) = delete;

    void Start(HWND notifyHwnd, const std::wstring& customCity, bool mockMode);
    void Stop();

    void UpdateCityAndRefresh(const std::wstring& customCity);
    void ForceRefresh();

    WeatherSnapshot GetSnapshot() const;

private:
    void WorkerLoop();

    HWND m_notifyHwnd = nullptr;
    std::wstring m_customCity;
    bool m_mockMode = false;

    mutable std::mutex m_snapMutex;
    WeatherSnapshot m_snapshot;

    std::mutex m_wakeMutex;
    std::condition_variable m_wakeCv;
    bool m_stop = false;
    bool m_forceRefresh = false;
    bool m_invalidateGeo = false;

    std::thread m_worker;
};

} // namespace yland
