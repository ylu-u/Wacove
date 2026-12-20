#include "ui/Pages.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace yland {

namespace {

bool IsLeapGregorian(int year) {
    return ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
}

int DaysInMonth(int year, int month) {
    static constexpr int kDays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month == 2) {
        return IsLeapGregorian(year) ? 29 : 28;
    }
    return kDays[month - 1];
}

int FirstWeekdayOfMonth(int year, int month) {
    // Returns 0 = Sunday .. 6 = Saturday via Sakamoto's algorithm
    static constexpr int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int y = year;
    if (month < 3) {
        y -= 1;
    }
    return (y + y / 4 - y / 100 + y / 400 + t[month - 1] + 1) % 7;
}

// Verified 2020..2060 Chinese Lunar calendar table (matching Windows ChineseLunisolarCalendar):
//   bits  0..12 : 30-day month mask (bit m-1 set => month m has 30 days, else 29)
//   bits 13..16 : leapMonth (0 = none; else 1-based month index of the leap month)
//   bits 17..23 : Chinese New Year day offset from Gregorian Jan 1
constexpr uint32_t kLunarPacked[41] = {
    0x30B52Eu, 0x540556u, 0x3E0AB5u, 0x2A75B2u, 0x5006D2u, 0x38EEA5u, 0x5E0725u, 0x48064Bu,
    0x32CC97u, 0x560CABu, 0x42055Au, 0x2C8AD6u, 0x520B69u, 0x3D9752u, 0x620B52u, 0x4C0B25u,
    0x36FA4Bu, 0x5A0A4Bu, 0x4404ABu, 0x2EC55Bu, 0x5405ADu, 0x3E0B6Au, 0x2A7B52u, 0x500D92u,
    0x3B1D25u, 0x5E0D25u, 0x480A55u, 0x32D4ADu, 0x5804B6u, 0x4005B5u, 0x2C8DAAu, 0x520EC9u,
    0x3F3E92u, 0x620E92u, 0x4C0D26u, 0x36EA56u, 0x5A0A57u, 0x4404D6u, 0x2EA6D5u, 0x540755u,
    0x400749u
};

std::wstring FormatChineseLunarDate(int year, int month, int day) {
    static int s_cachedY = 0;
    static int s_cachedM = 0;
    static int s_cachedD = 0;
    static std::wstring s_cachedStr;
    if (year == s_cachedY && month == s_cachedM && day == s_cachedD && !s_cachedStr.empty()) {
        return s_cachedStr;
    }

    if (year < 2021 || year > 2060) {
        return {};
    }

    int dayOfYear0 = day - 1;
    for (int m = 1; m < month; ++m) {
        dayOfYear0 += DaysInMonth(year, m);
    }

    int lunarYear = year;
    uint32_t packed = kLunarPacked[lunarYear - 2020];
    int cnyOffset = static_cast<int>((packed >> 17) & 0x7Fu);
    int remDays = 0;

    if (dayOfYear0 < cnyOffset) {
        --lunarYear;
        packed = kLunarPacked[lunarYear - 2020];
        cnyOffset = static_cast<int>((packed >> 17) & 0x7Fu);
        const int prevYearDays = IsLeapGregorian(lunarYear) ? 366 : 365;
        remDays = (prevYearDays - cnyOffset) + dayOfYear0;
    } else {
        remDays = dayOfYear0 - cnyOffset;
    }

    const int leapM = static_cast<int>((packed >> 13) & 0x0Fu);
    const int monthsInYear = (leapM > 0) ? 13 : 12;

    int foundM = 1;
    int lunarDay = 1;
    for (int m = 1; m <= monthsInYear; ++m) {
        const int dim = ((packed >> (m - 1)) & 1u) ? 30 : 29;
        if (remDays < dim) {
            foundM = m;
            lunarDay = remDays + 1;
            break;
        }
        remDays -= dim;
    }

    bool isLeap = false;
    int monthNum = foundM;
    if (leapM > 0) {
        if (foundM == leapM) {
            isLeap = true;
            monthNum = leapM - 1;
        } else if (foundM > leapM) {
            monthNum = foundM - 1;
        }
    }
    monthNum = std::clamp(monthNum, 1, 12);
    lunarDay = std::clamp(lunarDay, 1, 30);

    static constexpr const wchar_t* kLunarMonths[12] = {
        L"正月", L"二月", L"三月", L"四月", L"五月", L"六月",
        L"七月", L"八月", L"九月", L"十月", L"冬月", L"腊月"
    };
    static constexpr const wchar_t* kLunarDays[30] = {
        L"初一", L"初二", L"初三", L"初四", L"初五", L"初六", L"初七", L"初八", L"初九", L"初十",
        L"十一", L"十二", L"十三", L"十四", L"十五", L"十六", L"十七", L"十八", L"十九", L"二十",
        L"廿一", L"廿二", L"廿三", L"廿四", L"廿五", L"廿六", L"廿七", L"廿八", L"廿九", L"三十"
    };

    std::wstring res;
    if (isLeap) {
        res += L"闰";
    }
    res += kLunarMonths[monthNum - 1];
    res += kLunarDays[lunarDay - 1];

    s_cachedY = year;
    s_cachedM = month;
    s_cachedD = day;
    s_cachedStr = res;
    return res;
}

enum class InkHAlign { Left, Center, Right };
enum class InkVAlign { Top, Center, Bottom };

struct InkMetrics {
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;

    float width() const { return std::max(0.0f, right - left); }
    float height() const { return std::max(0.0f, bottom - top); }
    float centerX() const { return 0.5f * (left + right); }
    float centerY() const { return 0.5f * (top + bottom); }
};

constexpr float kTextBoxW = 240.0f;
constexpr float kTextBoxH = 80.0f;

IDWriteTextFormat* GetWidgetFmt(
    Renderer& renderer,
    const std::wstring& family,
    DWRITE_FONT_WEIGHT weight,
    float sizeDip
) {
    return renderer.GetWidgetTextFormat(family, weight, sizeDip);
}

Microsoft::WRL::ComPtr<IDWriteTextLayout> CreateInkLayout(
    IDWriteFactory* dwrite,
    IDWriteTextFormat* fmt,
    IDWriteTypography* typography,
    const wchar_t* text,
    UINT32 len,
    InkMetrics& outMetrics
) {
    if (!dwrite || !fmt || !text || len == 0) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text, len, fmt, kTextBoxW, kTextBoxH, &layout)) || !layout) {
        return nullptr;
    }
    if (typography) {
        layout->SetTypography(typography, DWRITE_TEXT_RANGE{ 0, len });
    }
    DWRITE_OVERHANG_METRICS om{};
    if (FAILED(layout->GetOverhangMetrics(&om))) {
        return nullptr;
    }
    outMetrics.left = -om.left;
    outMetrics.right = kTextBoxW + om.right;
    outMetrics.top = -om.top;
    outMetrics.bottom = kTextBoxH + om.bottom;
    return layout;
}

float MeasureReferenceInkCenterY(
    IDWriteFactory* dwrite,
    IDWriteTextFormat* fmt,
    const wchar_t* sample,
    UINT32 len,
    IDWriteTypography* typography = nullptr
) {
    InkMetrics m{};
    return CreateInkLayout(dwrite, fmt, typography, sample, len, m) ? m.centerY() : 0.0f;
}

float MeasureInkWidth(
    IDWriteFactory* dwrite,
    IDWriteTextFormat* fmt,
    const wchar_t* text,
    UINT32 len,
    IDWriteTypography* typography = nullptr
) {
    InkMetrics m{};
    return CreateInkLayout(dwrite, fmt, typography, text, len, m) ? m.width() : 0.0f;
}

// Unified glyph-outline ink-aligned text renderer (immune to CJK capHeight distortion & baseline pixel snapping).
// Returns visual ink metrics of the drawn text in layout-local coordinates (or zeroed on failure).
InkMetrics DrawInkText(
    ID2D1DeviceContext* dc,
    IDWriteFactory* dwrite,
    IDWriteTextFormat* fmt,
    const wchar_t* text,
    UINT32 len,
    float anchorX,
    InkHAlign hAlign,
    float anchorY,
    InkVAlign vAlign,
    ID2D1Brush* brush,
    IDWriteTypography* typography = nullptr,
    float refCenterY = -1.0f,
    float opticalShiftX = 0.0f
) {
    InkMetrics m{};
    if (!dc || !brush) {
        return m;
    }
    auto layout = CreateInkLayout(dwrite, fmt, typography, text, len, m);
    if (!layout) {
        return {};
    }

    float originX = anchorX;
    switch (hAlign) {
    case InkHAlign::Left:
        originX = anchorX - m.left;
        break;
    case InkHAlign::Center:
        originX = anchorX - (m.centerX() + opticalShiftX);
        break;
    case InkHAlign::Right:
        originX = anchorX - m.right;
        break;
    }

    float originY = anchorY;
    switch (vAlign) {
    case InkVAlign::Top:
        originY = anchorY - m.top;
        break;
    case InkVAlign::Center:
        originY = anchorY - ((refCenterY >= 0.0f) ? refCenterY : m.centerY());
        break;
    case InkVAlign::Bottom:
        originY = anchorY - m.bottom;
        break;
    }

    dc->DrawTextLayout(
        D2D1::Point2F(originX, originY),
        layout.Get(),
        brush,
        D2D1_DRAW_TEXT_OPTIONS_NO_SNAP
    );
    return m;
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> BuildUnifiedCloudGeometry(
    ID2D1Factory1* factory,
    float cx,
    float cy,
    float s
) {
    if (!factory) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> basePill;
    const D2D1_ROUNDED_RECT baseRr = D2D1::RoundedRect(
        D2D1::RectF(cx - 12.2f * s, cy + 0.2f * s, cx + 12.2f * s, cy + 7.8f * s),
        3.8f * s, 3.8f * s
    );
    if (FAILED(factory->CreateRoundedRectangleGeometry(baseRr, &basePill))) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1EllipseGeometry> leftPuff;
    if (FAILED(factory->CreateEllipseGeometry(
        D2D1::Ellipse(D2D1::Point2F(cx - 4.9f * s, cy + 0.6f * s), 5.3f * s, 5.3f * s), &leftPuff))) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1EllipseGeometry> mainDome;
    if (FAILED(factory->CreateEllipseGeometry(
        D2D1::Ellipse(D2D1::Point2F(cx + 2.2f * s, cy - 1.2f * s), 7.2f * s, 7.2f * s), &mainDome))) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> step1;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink1;
    if (FAILED(factory->CreatePathGeometry(&step1)) || FAILED(step1->Open(&sink1))) {
        return nullptr;
    }
    basePill->CombineWithGeometry(leftPuff.Get(), D2D1_COMBINE_MODE_UNION, nullptr, sink1.Get());
    sink1->Close();

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> unified;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink2;
    if (FAILED(factory->CreatePathGeometry(&unified)) || FAILED(unified->Open(&sink2))) {
        return nullptr;
    }
    step1->CombineWithGeometry(mainDome.Get(), D2D1_COMBINE_MODE_UNION, nullptr, sink2.Get());
    sink2->Close();
    return unified;
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> BuildCrescentMoonGeometry(
    ID2D1Factory1* factory,
    float cx,
    float cy,
    float r
) {
    if (!factory) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1EllipseGeometry> outer;
    Microsoft::WRL::ComPtr<ID2D1EllipseGeometry> cutout;
    if (FAILED(factory->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), &outer)) ||
        FAILED(factory->CreateEllipseGeometry(
            D2D1::Ellipse(D2D1::Point2F(cx + 0.42f * r, cy - 0.28f * r), 0.80f * r, 0.80f * r), &cutout))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> crescent;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&crescent)) || FAILED(crescent->Open(&sink))) {
        return nullptr;
    }
    outer->CombineWithGeometry(cutout.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get());
    sink->Close();
    return crescent;
}

constexpr float kGeoTol = 0.02f; // Fine flattening tolerance for crisp small-scale curves

Microsoft::WRL::ComPtr<ID2D1PathGeometry> CombineGeo(
    ID2D1Factory1* f,
    ID2D1Geometry* a,
    ID2D1Geometry* b,
    D2D1_COMBINE_MODE mode
) {
    if (!f || !a || !b) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> out;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(f->CreatePathGeometry(&out)) || FAILED(out->Open(&sink))) {
        return nullptr;
    }
    const HRESULT hr = a->CombineWithGeometry(b, mode, nullptr, kGeoTol, sink.Get());
    const HRESULT hrClose = sink->Close();
    return (SUCCEEDED(hr) && SUCCEEDED(hrClose)) ? out : nullptr;
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> WidenGeo(
    ID2D1Factory1* f,
    ID2D1Geometry* g,
    float width,
    ID2D1StrokeStyle* style
) {
    if (!f || !g) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> out;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(f->CreatePathGeometry(&out)) || FAILED(out->Open(&sink))) {
        return nullptr;
    }
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    const HRESULT hr = g->Widen(width, style, nullptr, kGeoTol, sink.Get());
    const HRESULT hrClose = sink->Close();
    return (SUCCEEDED(hr) && SUCCEEDED(hrClose)) ? out : nullptr;
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> ExpandGeo(
    ID2D1Factory1* f,
    ID2D1Geometry* g,
    float gap,
    ID2D1StrokeStyle* round
) {
    auto ring = WidenGeo(f, g, gap * 2.0f, round);
    return ring ? CombineGeo(f, g, ring.Get(), D2D1_COMBINE_MODE_UNION) : nullptr;
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> BuildSunGeometry(
    ID2D1Factory1* f,
    float cx,
    float cy,
    float r,
    float rayIn,
    float rayOut,
    float rayW,
    ID2D1StrokeStyle* round
) {
    if (!f) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1EllipseGeometry> disc;
    if (FAILED(f->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), &disc))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> rays;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(f->CreatePathGeometry(&rays)) || FAILED(rays->Open(&sink))) {
        return nullptr;
    }
    constexpr float kPi = 3.14159265f;
    for (int i = 0; i < 8; ++i) {
        const float ang = static_cast<float>(i) * (kPi * 0.25f);
        const float cs = std::cos(ang);
        const float sn = std::sin(ang);
        sink->BeginFigure(D2D1::Point2F(cx + cs * rayIn, cy + sn * rayIn), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(D2D1::Point2F(cx + cs * rayOut, cy + sn * rayOut));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    }
    if (FAILED(sink->Close())) {
        return nullptr;
    }
    auto wideRays = WidenGeo(f, rays.Get(), rayW, round);
    return wideRays ? CombineGeo(f, disc.Get(), wideRays.Get(), D2D1_COMBINE_MODE_UNION) : nullptr;
}

std::wstring FormatIosTemp(int c) {
    return (c < 0 ? std::wstring(L"\u2212") + std::to_wstring(-c) : std::to_wstring(c)) + L"\u00B0";
}

D2D1_COLOR_F IosTempColor(float c) {
    struct Stop {
        float temp;
        float r, g, b;
    };
    static constexpr Stop kStops[8] = {
        { -10.0f, 0.33f, 0.42f, 1.00f },
        {   0.0f, 0.20f, 0.62f, 1.00f },
        {   8.0f, 0.35f, 0.80f, 0.95f },
        {  15.0f, 0.45f, 0.85f, 0.55f },
        {  21.0f, 0.85f, 0.87f, 0.30f },
        {  26.0f, 1.00f, 0.80f, 0.10f },
        {  31.0f, 1.00f, 0.58f, 0.10f },
        {  37.0f, 1.00f, 0.27f, 0.23f }
    };
    if (c <= kStops[0].temp) {
        return D2D1::ColorF(kStops[0].r, kStops[0].g, kStops[0].b, 1.0f);
    }
    for (int i = 0; i < 7; ++i) {
        if (c <= kStops[i + 1].temp) {
            const float t = (c - kStops[i].temp) / (kStops[i + 1].temp - kStops[i].temp);
            return D2D1::ColorF(
                kStops[i].r + (kStops[i + 1].r - kStops[i].r) * t,
                kStops[i].g + (kStops[i + 1].g - kStops[i].g) * t,
                kStops[i].b + (kStops[i + 1].b - kStops[i].b) * t,
                1.0f
            );
        }
    }
    return D2D1::ColorF(kStops[7].r, kStops[7].g, kStops[7].b, 1.0f);
}

void DrawIosWeatherIcon(
    Renderer& renderer,
    ID2D1StrokeStyle* roundCap,
    WeatherCondition cond,
    float cx,
    float cy,
    float alpha,
    float scale = 1.0f
) {
    auto* dc = renderer.DC();
    auto* f = renderer.D2DFactory();
    if (!dc || !f || alpha <= 0.01f) {
        return;
    }

    D2D1_MATRIX_3X2_F saved{};
    dc->GetTransform(&saved);
    if (std::fabs(scale - 1.0f) > 0.001f) {
        dc->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, D2D1::Point2F(cx, cy)) * saved);
    }

    const D2D1_COLOR_F white = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * alpha);
    const D2D1_COLOR_F yellow = D2D1::ColorF(1.0f, 0.839f, 0.039f, alpha);     // #FFD60A
    const D2D1_COLOR_F cyan = D2D1::ColorF(0.392f, 0.824f, 1.0f, alpha);       // #64D2FF
    const D2D1_COLOR_F fogGray = D2D1::ColorF(0.682f, 0.682f, 0.698f, alpha);  // #AEAEB2

    auto fill = [&](ID2D1Geometry* geo, const D2D1_COLOR_F& color) {
        if (!geo) {
            return;
        }
        if (auto br = renderer.Brush(color)) {
            dc->FillGeometry(geo, br.Get());
        }
    };
    auto line = [&](float x0, float y0, float x1, float y1, float width, const D2D1_COLOR_F& color) {
        if (auto br = renderer.Brush(color)) {
            dc->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), br.Get(), width, roundCap);
        }
    };
    auto cloud = [&](float dx, float dy, float s) {
        return BuildUnifiedCloudGeometry(f, cx + dx, cy + dy, s);
    };

    constexpr float kGap = 1.1f;
    constexpr float kPi = 3.14159265f;

    switch (cond) {
    case WeatherCondition::ClearDay: {
        auto sun = BuildSunGeometry(f, cx, cy, 4.1f, 6.0f, 8.5f, 1.6f, roundCap);
        fill(sun.Get(), yellow);
        break;
    }

    case WeatherCondition::ClearNight: {
        auto moon = BuildCrescentMoonGeometry(f, cx + 0.8f, cy - 0.6f, 7.2f);
        fill(moon.Get(), white);
        break;
    }

    case WeatherCondition::Overcast: {
        auto c = cloud(0.0f, 0.3f, 0.70f);
        fill(c.Get(), white);
        break;
    }

    case WeatherCondition::PartlyCloudyDay: {
        auto c = cloud(-2.2f, 3.9f, 0.62f);
        auto sun = BuildSunGeometry(f, cx + 2.4f, cy - 1.4f, 3.6f, 5.1f, 6.9f, 1.35f, roundCap);
        auto mask = ExpandGeo(f, c.Get(), kGap, roundCap);
        auto sunCut = CombineGeo(f, sun.Get(), mask.Get(), D2D1_COMBINE_MODE_EXCLUDE);
        fill(sunCut.Get(), yellow);
        fill(c.Get(), white);
        break;
    }

    case WeatherCondition::PartlyCloudyNight: {
        auto c = cloud(-2.2f, 3.9f, 0.62f);
        auto moon = BuildCrescentMoonGeometry(f, cx + 2.6f, cy - 2.4f, 5.4f);
        auto mask = ExpandGeo(f, c.Get(), kGap, roundCap);
        auto moonCut = CombineGeo(f, moon.Get(), mask.Get(), D2D1_COMBINE_MODE_EXCLUDE);
        fill(moonCut.Get(), white);
        fill(c.Get(), white);
        break;
    }

    case WeatherCondition::Fog: {
        auto c = cloud(0.0f, -2.6f, 0.64f);
        fill(c.Get(), white);
        line(cx - 7.0f, cy + 5.2f, cx + 5.0f, cy + 5.2f, 1.5f, fogGray);
        line(cx - 4.6f, cy + 8.3f, cx + 7.2f, cy + 8.3f, 1.5f, fogGray);
        break;
    }

    case WeatherCondition::Drizzle: {
        auto c = cloud(0.0f, -2.8f, 0.66f);
        fill(c.Get(), white);
        if (auto br = renderer.Brush(cyan)) {
            static constexpr float kDots[5][2] = {
                { -4.6f, 5.4f }, { 0.0f, 5.4f }, { 4.6f, 5.4f },
                { -2.9f, 8.6f }, { 1.7f, 8.6f }
            };
            for (const auto& d : kDots) {
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + d[0], cy + d[1]), 0.95f, 0.95f), br.Get());
            }
        }
        break;
    }

    case WeatherCondition::Rain: {
        auto c = cloud(0.0f, -2.8f, 0.66f);
        fill(c.Get(), white);
        static constexpr float kXs[3] = { -4.4f, 0.0f, 4.4f };
        for (float dx : kXs) {
            line(cx + dx + 1.1f, cy + 4.6f, cx + dx - 1.1f, cy + 8.8f, 1.6f, cyan);
        }
        break;
    }

    case WeatherCondition::HeavyRain: {
        auto c = cloud(0.0f, -2.8f, 0.66f);
        fill(c.Get(), white);
        static constexpr float kXs[4] = { -5.1f, -1.7f, 1.7f, 5.1f };
        for (float dx : kXs) {
            line(cx + dx + 1.3f, cy + 4.3f, cx + dx - 1.3f, cy + 9.3f, 1.5f, cyan);
        }
        break;
    }

    case WeatherCondition::Snow: {
        auto c = cloud(0.0f, -2.8f, 0.66f);
        fill(c.Get(), white);
        static constexpr float kCenters[3][2] = { { -4.4f, 5.8f }, { 4.4f, 5.8f }, { 0.0f, 8.4f } };
        static constexpr float kAngles[3] = { 90.0f, 30.0f, 150.0f };
        constexpr float kArm = 1.75f;
        for (const auto& pt : kCenters) {
            const float fx = cx + pt[0];
            const float fy = cy + pt[1];
            for (float deg : kAngles) {
                const float rad = deg * (kPi / 180.0f);
                const float dx = std::cos(rad) * kArm;
                const float dy = std::sin(rad) * kArm;
                line(fx - dx, fy - dy, fx + dx, fy + dy, 1.0f, white);
            }
        }
        break;
    }

    case WeatherCondition::Thunderstorm: {
        auto c = cloud(0.0f, -2.8f, 0.66f);
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> bolt;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(f->CreatePathGeometry(&bolt)) && SUCCEEDED(bolt->Open(&sink))) {
            static constexpr float kBolt[6][2] = {
                { 0.8f, -0.8f }, { -3.6f, 4.4f }, { -0.5f, 4.4f },
                { -2.0f, 9.4f }, { 3.4f, 3.2f }, { 0.3f, 3.2f }
            };
            auto mapPt = [&](int i) {
                return D2D1::Point2F(cx + 0.70f * kBolt[i][0], cy + 3.2f + 0.70f * kBolt[i][1]);
            };
            sink->BeginFigure(mapPt(0), D2D1_FIGURE_BEGIN_FILLED);
            for (int i = 1; i < 6; ++i) {
                sink->AddLine(mapPt(i));
            }
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (FAILED(sink->Close())) {
                bolt.Reset();
            }
        } else {
            bolt.Reset();
        }
        auto boltMask = ExpandGeo(f, bolt.Get(), 0.9f, roundCap);
        auto cloudCut = CombineGeo(f, c.Get(), boltMask.Get(), D2D1_COMBINE_MODE_EXCLUDE);
        fill(cloudCut ? cloudCut.Get() : c.Get(), white);
        fill(bolt.Get(), yellow);
        line(cx - 4.1f, cy + 4.8f, cx - 5.9f, cy + 8.4f, 1.5f, cyan);
        line(cx + 6.1f, cy + 4.8f, cx + 4.3f, cy + 8.4f, 1.5f, cyan);
        break;
    }
    }

    dc->SetTransform(saved);
}

void DrawIosLocationArrow(Renderer& renderer, float leftX, float cy, float size, float alpha) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    if (!dc || !factory) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> arrow;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&arrow)) || FAILED(arrow->Open(&sink))) {
        return;
    }
    const float half = size * 0.5f;
    sink->BeginFigure(D2D1::Point2F(leftX + size, cy - half), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(leftX + size * 0.52f, cy + half));
    sink->AddLine(D2D1::Point2F(leftX + size * 0.42f, cy + size * 0.04f));
    sink->AddLine(D2D1::Point2F(leftX, cy - size * 0.04f));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();

    if (auto br = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f * alpha))) {
        dc->FillGeometry(arrow.Get(), br.Get());
    }
}

void DrawClockAndWeatherColumn(
    Renderer& renderer,
    ID2D1StrokeStyle* roundCap,
    const SYSTEMTIME& st,
    const WeatherSnapshot* weather,
    float leftL,
    float leftR,
    float midY,
    float pxScale
) {
    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    auto snapPx = [pxScale](float v) -> float {
        return std::round(v * pxScale) / pxScale;
    };

    const D2D1_COLOR_F iosWhite = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f);
    const D2D1_COLOR_F iosSecondary = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f);

    const float colW = std::max(60.0f, leftR - leftL);
    const float colCx = snapPx(0.5f * (leftL + leftR));

    // Upper: Digital clock auto-fitted from stable reference "20:48" to span colW cleanly
    wchar_t timeBuf[16];
    _snwprintf_s(timeBuf, _TRUNCATE, L"%02u:%02u", st.wHour, st.wMinute);
    constexpr float kBaseClockSize = 44.0f;
    IDWriteTextFormat* refClockFmt = GetWidgetFmt(renderer, fonts.displayFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, kBaseClockSize);
    const float refClockW = MeasureInkWidth(dwrite, refClockFmt, L"20:48", 5, fonts.tabularFigures.Get());
    const float clockSize = (refClockW > 1.0f)
        ? std::clamp(kBaseClockSize * (colW / refClockW), 36.0f, 45.5f)
        : 42.0f;
    IDWriteTextFormat* clockFmt = GetWidgetFmt(renderer, fonts.displayFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, clockSize);
    const float clockTop = snapPx(midY - 44.5f);
    DrawInkText(
        dc, dwrite, clockFmt,
        timeBuf, static_cast<UINT32>(wcslen(timeBuf)),
        colCx, InkHAlign::Center, clockTop, InkVAlign::Top,
        renderer.Brush(iosWhite).Get(), fonts.tabularFigures.Get()
    );

    // Lower: Symmetric 2x2 iOS current weather block [midY+4.0 .. midY+44.5]
    //   Left rail:  City + arrow (top), temperature (bottom)
    //   Right axis: Weather icon (top) & condition label (bottom) share exact center axis
    const float wxTop = snapPx(midY + 4.0f);
    const float wxBot = snapPx(midY + 44.5f);
    const float iconCy = snapPx(wxTop + 11.0f);
    constexpr float kHeroIconScale = 1.10f;
    constexpr float kIconHalfW = 9.0f;
    constexpr float kCitySize = 12.8f;
    constexpr float kTempSize = 28.0f;
    constexpr float kCondSize = 12.2f;
    constexpr float kArrowGap = 3.8f;
    constexpr float kArrowSize = 6.6f;

    IDWriteTextFormat* cityFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, kCitySize);
    IDWriteTextFormat* tempFmt = GetWidgetFmt(renderer, fonts.displayFamily, DWRITE_FONT_WEIGHT_NORMAL, kTempSize);
    IDWriteTextFormat* condFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, kCondSize);

    if (weather && weather->ready) {
        const auto& w = *weather;
        const std::wstring displayCity = w.city.empty() ? L"本地" : w.city;

        // 1. Bottom-Left: Temperature flush to leftL & wxBot
        const std::wstring tempStr = FormatIosTemp(w.tempC);
        const InkMetrics tempInk = DrawInkText(
            dc, dwrite, tempFmt,
            tempStr.c_str(), static_cast<UINT32>(tempStr.size()),
            leftL, InkHAlign::Left, wxBot, InkVAlign::Bottom,
            renderer.Brush(iosWhite).Get(), fonts.tabularFigures.Get()
        );

        // 2. Shared right-stack center axis anchored cleanly inside leftR
        float condW = 0.0f;
        if (!w.conditionText.empty()) {
            const float maxCondW = std::max(18.0f, colW - tempInk.width() - 8.0f);
            const float rawCondW = MeasureInkWidth(
                dwrite, condFmt,
                w.conditionText.c_str(), static_cast<UINT32>(w.conditionText.size())
            );
            if (rawCondW > maxCondW) {
                const float fitted = std::max(9.2f, kCondSize * maxCondW / rawCondW);
                condFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, fitted);
                condW = MeasureInkWidth(
                    dwrite, condFmt,
                    w.conditionText.c_str(), static_cast<UINT32>(w.conditionText.size())
                );
            } else {
                condW = rawCondW;
            }
        }
        const float rightStackHalfW = std::max(kIconHalfW, condW * 0.5f);
        const float rightAxisCx = snapPx(leftR - rightStackHalfW);

        // 3. Top-Right: SF Symbols multicolor weather icon centered on rightAxisCx
        DrawIosWeatherIcon(renderer, roundCap, w.condition, rightAxisCx, iconCy, 1.0f, kHeroIconScale);

        // 4. Bottom-Right: Condition label centered on the exact same rightAxisCx, flush to wxBot
        if (!w.conditionText.empty()) {
            DrawInkText(
                dc, dwrite, condFmt,
                w.conditionText.c_str(), static_cast<UINT32>(w.conditionText.size()),
                rightAxisCx, InkHAlign::Center, wxBot, InkVAlign::Bottom,
                renderer.Brush(iosSecondary).Get()
            );
        }

        // 5. Top-Left: City + location arrow flush to leftL & wxTop
        const float maxCityW = (rightAxisCx - rightStackHalfW - 6.0f) - leftL - (w.autoLocated ? (kArrowGap + kArrowSize) : 0.0f);
        const float rawCityW = MeasureInkWidth(dwrite, cityFmt, displayCity.c_str(), static_cast<UINT32>(displayCity.size()));
        if (rawCityW > maxCityW && maxCityW > 12.0f) {
            const float fitted = std::max(10.2f, kCitySize * maxCityW / rawCityW);
            cityFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, fitted);
        }
        const InkMetrics cityInk = DrawInkText(
            dc, dwrite, cityFmt,
            displayCity.c_str(), static_cast<UINT32>(displayCity.size()),
            leftL, InkHAlign::Left, wxTop, InkVAlign::Top,
            renderer.Brush(iosWhite).Get()
        );
        if (w.autoLocated) {
            const float cityInkCy = wxTop + cityInk.height() * 0.5f;
            DrawIosLocationArrow(renderer, leftL + cityInk.width() + kArrowGap, cityInkCy, kArrowSize, 1.0f);
        }
    } else {
        const float syncW = MeasureInkWidth(dwrite, condFmt, L"同步中", 3);
        const float rightStackHalfW = std::max(kIconHalfW, syncW * 0.5f);
        const float rightAxisCx = snapPx(leftR - rightStackHalfW);

        DrawInkText(
            dc, dwrite, cityFmt, L"天气", 2,
            leftL, InkHAlign::Left, wxTop, InkVAlign::Top,
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.48f)).Get()
        );
        DrawIosWeatherIcon(renderer, roundCap, WeatherCondition::Overcast, rightAxisCx, iconCy, 0.40f, kHeroIconScale);
        DrawInkText(
            dc, dwrite, tempFmt, L"--\u00B0", 3,
            leftL, InkHAlign::Left, wxBot, InkVAlign::Bottom,
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.36f)).Get(), fonts.tabularFigures.Get()
        );
        DrawInkText(
            dc, dwrite, condFmt, L"同步中", 3,
            rightAxisCx, InkHAlign::Center, wxBot, InkVAlign::Bottom,
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.44f)).Get()
        );
    }
}

void DrawFiveDayForecast(
    Renderer& renderer,
    ID2D1StrokeStyle* roundCap,
    const SYSTEMTIME& st,
    const WeatherSnapshot* weather,
    float L,
    float R,
    float totalH,
    float midY,
    float pxScale
) {
    if (R - L < 140.0f) {
        return;
    }

    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    auto snapPx = [pxScale](float v) -> float {
        return std::round(v * pxScale) / pxScale;
    };

    const D2D1_COLOR_F iosWhite = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f);
    const D2D1_COLOR_F iosLowTemp = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.52f);
    const D2D1_COLOR_F iosTrack = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f);
    const D2D1_COLOR_F iosGrayHint = D2D1::ColorF(142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 0.72f);

    const float rowStep = std::min(23.0f, (totalH - 12.0f) / 4.6f);
    IDWriteTextFormat* dayFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.2f);
    IDWriteTextFormat* fTempFmt = GetWidgetFmt(renderer, fonts.displayFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.2f);

    if (!weather || !weather->ready || weather->dailyCount <= 0) {
        DrawInkText(
            dc, dwrite, dayFmt, L"天气同步中\u2026", 6,
            0.5f * (L + R), InkHAlign::Center, midY, InkVAlign::Center,
            renderer.Brush(iosGrayHint).Get()
        );
        return;
    }

    const auto& w = *weather;
    const int count = std::min(w.dailyCount, kMaxForecastDays);
    float gMin = static_cast<float>(w.daily[0].lowC);
    float gMax = static_cast<float>(w.daily[0].highC);
    float maxLowW = 0.0f;
    float maxHighW = 0.0f;

    std::wstring lowStrs[kMaxForecastDays];
    std::wstring highStrs[kMaxForecastDays];
    for (int i = 0; i < count; ++i) {
        const auto& d = w.daily[static_cast<size_t>(i)];
        gMin = std::min(gMin, static_cast<float>(d.lowC));
        gMax = std::max(gMax, static_cast<float>(d.highC));
        lowStrs[i] = FormatIosTemp(d.lowC);
        highStrs[i] = FormatIosTemp(d.highC);
        maxLowW = std::max(maxLowW, MeasureInkWidth(dwrite, fTempFmt, lowStrs[i].c_str(), static_cast<UINT32>(lowStrs[i].size()), fonts.tabularFigures.Get()));
        maxHighW = std::max(maxHighW, MeasureInkWidth(dwrite, fTempFmt, highStrs[i].c_str(), static_cast<UINT32>(highStrs[i].size()), fonts.tabularFigures.Get()));
    }
    if (gMax - gMin < 1.0f) {
        gMax = gMin + 1.0f;
    }

    // Equal 7.5 DIP visual rhythm across all 5 forecast columns
    constexpr float kColGap = 7.5f;
    constexpr float kIconScale = 0.68f;
    constexpr float kIconHalfW = 6.0f;
    const float dayColW = std::max(22.0f, MeasureInkWidth(dwrite, dayFmt, L"今天", 2));
    const float lowColW = std::clamp(maxLowW, 18.0f, 26.0f);
    const float highColW = std::clamp(maxHighW, 18.0f, 26.0f);

    const float iconCx = snapPx(L + dayColW + kColGap + kIconHalfW);
    const float lowRightX = snapPx(iconCx + kIconHalfW + kColGap + lowColW);
    const float barL = snapPx(lowRightX + kColGap);
    const float barR = snapPx(R - highColW - kColGap);
    const float barH = snapPx(3.8f);
    const float barRadius = barH * 0.5f;

    const float dayRefCy = MeasureReferenceInkCenterY(dwrite, dayFmt, L"今天周日", 4);
    const float tempRefCy = MeasureReferenceInkCenterY(dwrite, fTempFmt, L"\u221208\u00B0", 4, fonts.tabularFigures.Get());

    auto mapX = [&](float t) {
        return barL + (t - gMin) / (gMax - gMin) * (barR - barL);
    };

    static constexpr const wchar_t* kFcDays[7] = {
        L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"
    };

    for (int i = 0; i < count; ++i) {
        const auto& day = w.daily[static_cast<size_t>(i)];
        const float cy = snapPx(midY + (static_cast<float>(i) - 0.5f * static_cast<float>(count - 1)) * rowStep);
        const bool isToday = (day.year == st.wYear && day.month == st.wMonth && day.day == st.wDay);
        const wchar_t* label = isToday ? L"今天" : kFcDays[std::clamp(day.weekday, 0, 6)];

        DrawInkText(
            dc, dwrite, dayFmt,
            label, static_cast<UINT32>(wcslen(label)),
            L, InkHAlign::Left, cy, InkVAlign::Center,
            renderer.Brush(iosWhite).Get(), nullptr, dayRefCy
        );

        DrawIosWeatherIcon(renderer, roundCap, day.condition, iconCx, cy, 1.0f, kIconScale);

        DrawInkText(
            dc, dwrite, fTempFmt,
            lowStrs[i].c_str(), static_cast<UINT32>(lowStrs[i].size()),
            lowRightX, InkHAlign::Right, cy, InkVAlign::Center,
            renderer.Brush(iosLowTemp).Get(), fonts.tabularFigures.Get(), tempRefCy
        );

        if (barR > barL + barH) {
            const float barTop = snapPx(cy - barRadius);
            const float barBot = barTop + barH;
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(barL, barTop, barR, barBot), barRadius, barRadius),
                renderer.Brush(iosTrack).Get()
            );

            const float loF = static_cast<float>(day.lowC);
            const float hiF = static_cast<float>(day.highC);
            float segL = mapX(loF);
            float segR = mapX(hiF);
            if (segR < segL) {
                std::swap(segL, segR);
            }
            if (segR - segL < barH) {
                const float mid = 0.5f * (segL + segR);
                segL = mid - barRadius;
                segR = mid + barRadius;
            }
            if (segL < barL) {
                segR += (barL - segL);
                segL = barL;
            }
            if (segR > barR) {
                segL -= (segR - barR);
                segR = barR;
            }
            segL = std::clamp(segL, barL, barR);
            segR = std::clamp(segR, barL, barR);

            D2D1_GRADIENT_STOP stops[3] = {
                { 0.0f, IosTempColor(loF) },
                { 0.5f, IosTempColor(0.5f * (loF + hiF)) },
                { 1.0f, IosTempColor(hiF) }
            };
            Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
            Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> segBr;
            if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 3, &coll)) &&
                SUCCEEDED(dc->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(segL, cy), D2D1::Point2F(segR, cy)),
                    coll.Get(), &segBr))) {
                dc->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(segL, barTop, segR, barBot), barRadius, barRadius),
                    segBr.Get()
                );
            }
        }

        DrawInkText(
            dc, dwrite, fTempFmt,
            highStrs[i].c_str(), static_cast<UINT32>(highStrs[i].size()),
            R, InkHAlign::Right, cy, InkVAlign::Center,
            renderer.Brush(iosWhite).Get(), fonts.tabularFigures.Get(), tempRefCy
        );
    }
}

void DrawEmbeddedCalendar(
    Renderer& renderer,
    const SYSTEMTIME& st,
    const std::vector<ReminderItem>* scheduledReminders,
    float boxLeft,
    float boxTop,
    float boxSize,
    float pxScale
) {
    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    auto snapPx = [pxScale](float v) -> float {
        return std::round(v * pxScale) / pxScale;
    };

    const D2D1_COLOR_F iosRed = D2D1::ColorF(255.0f / 255.0f, 69.0f / 255.0f, 58.0f / 255.0f, 1.0f);     // #FF453A
    const D2D1_COLOR_F iosGray = D2D1::ColorF(142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 1.0f);  // #8E8E93
    const D2D1_COLOR_F iosWhite = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f);

    // Strictly symmetric horizontal 7-column grid
    constexpr float kPadX = 4.5f;
    const float gridLeft = boxLeft + kPadX;
    const float gridW = boxSize - 2.0f * kPadX;
    const float cellW = gridW / 7.0f;

    // Header Row: "12月 | 冬月初十" left-aligned cleanly with Column 0 ('日')
    const float headerCy = snapPx(boxTop + 11.0f);
    const float headerLeft = snapPx(gridLeft + 0.5f * cellW - 4.4f);
    constexpr float kMonthFontSize = 11.0f;
    constexpr float kLunarFontSize = 10.2f;

    IDWriteTextFormat* monthFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_BOLD, kMonthFontSize);
    IDWriteTextFormat* lunarFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, kLunarFontSize);

    wchar_t monthBuf[16];
    _snwprintf_s(monthBuf, _TRUNCATE, L"%u月", st.wMonth);
    const InkMetrics monthInk = DrawInkText(
        dc, dwrite, monthFmt,
        monthBuf, static_cast<UINT32>(wcslen(monthBuf)),
        headerLeft, InkHAlign::Left, headerCy, InkVAlign::Center,
        renderer.Brush(iosRed).Get()
    );

    const std::wstring lunarStr = FormatChineseLunarDate(st.wYear, st.wMonth, st.wDay);
    if (!lunarStr.empty()) {
        const float divX = snapPx(headerLeft + monthInk.width() + 5.0f);
        dc->DrawLine(
            D2D1::Point2F(divX, headerCy - 4.4f),
            D2D1::Point2F(divX, headerCy + 4.4f),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f)).Get(),
            0.85f
        );

        DrawInkText(
            dc, dwrite, lunarFmt,
            lunarStr.c_str(), static_cast<UINT32>(lunarStr.size()),
            divX + 5.0f, InkHAlign::Left, headerCy, InkVAlign::Center,
            renderer.Brush(iosGray).Get()
        );
    }

    // Weekday Header Row: 日(gray) 一二三四五(white) 六(gray)
    constexpr float kWkFontSize = 8.8f;
    IDWriteTextFormat* wkFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_BOLD, kWkFontSize);
    const float wkRefCenterY = MeasureReferenceInkCenterY(dwrite, wkFmt, L"日六", 2);
    const float weekdayCy = snapPx(boxTop + 26.8f);
    static constexpr const wchar_t* kCalHeaders[7] = {
        L"日", L"一", L"二", L"三", L"四", L"五", L"六"
    };
    for (int col = 0; col < 7; ++col) {
        const float colCx = snapPx(gridLeft + (col + 0.5f) * cellW);
        const bool isWeekend = (col == 0 || col == 6);
        DrawInkText(
            dc, dwrite, wkFmt,
            kCalHeaders[col], 1,
            colCx, InkHAlign::Center, weekdayCy, InkVAlign::Center,
            renderer.Brush(isWeekend ? iosGray : iosWhite).Get(), nullptr, wkRefCenterY
        );
    }

    // Date Grid: adapt smoothly to 4, 5, or 6 week rows while preserving exact symmetry
    const int firstWd = FirstWeekdayOfMonth(st.wYear, st.wMonth);
    const int days = DaysInMonth(st.wYear, st.wMonth);
    const int numRows = std::clamp((firstWd + days + 6) / 7, 4, 6);

    float firstRowCy = boxTop + 43.0f;
    float rowStepY = 16.0f;
    float dayFontSize = 9.8f;
    float circleR = snapPx(7.35f);

    if (numRows == 6) {
        firstRowCy = boxTop + 41.0f;
        rowStepY = 13.6f;
        dayFontSize = 9.0f;
        circleR = snapPx(6.67f);
    } else if (numRows == 4) {
        firstRowCy = boxTop + 46.5f;
        rowStepY = 17.5f;
        dayFontSize = 9.8f;
        circleR = snapPx(7.35f);
    }

    IDWriteTextFormat* dayFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_BOLD, dayFontSize);
    const float dayRefCenterY = MeasureReferenceInkCenterY(dwrite, dayFmt, L"8", 1);

    for (int d = 1; d <= days; ++d) {
        const int idx = firstWd + (d - 1);
        const int row = idx / 7;
        const int col = idx % 7;
        if (row >= 6) {
            break;
        }

        const float cx = snapPx(gridLeft + (col + 0.5f) * cellW);
        const float cy = snapPx(firstRowCy + row * rowStepY);
        const bool isToday = (d == st.wDay);
        const bool isWeekend = (col == 0 || col == 6);

        if (isToday) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), circleR, circleR), renderer.Brush(iosRed).Get());
        } else if (scheduledReminders && !scheduledReminders->empty()) {
            wchar_t dayIso[16]{};
            _snwprintf_s(dayIso, _TRUNCATE, L"%04u-%02u-%02d", st.wYear, st.wMonth, d);
            for (const auto& rem : *scheduledReminders) {
                if (rem.dueDate == dayIso) {
                    const D2D1_COLOR_F amber = D2D1::ColorF(1.0f, 159.0f / 255.0f, 10.0f / 255.0f, 0.92f);
                    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 6.4f), 1.3f, 1.3f), renderer.Brush(amber).Get());
                    break;
                }
            }
        }

        wchar_t numBuf[8];
        _snwprintf_s(numBuf, _TRUNCATE, L"%d", d);
        const float opticalShift = (numBuf[0] == L'1') ? 0.18f : 0.0f;
        DrawInkText(
            dc, dwrite, dayFmt,
            numBuf, static_cast<UINT32>(wcslen(numBuf)),
            cx, InkHAlign::Center, cy, InkVAlign::Center,
            renderer.Brush(isToday ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) : (isWeekend ? iosGray : iosWhite)).Get(),
            nullptr, dayRefCenterY, opticalShift
        );
    }
}

void DrawMiniCalendarGlyph(
    Renderer& renderer,
    float cx,
    float cy,
    float r
) {
    auto* dc = renderer.DC();
    if (!dc) return;
    auto darkBr = renderer.Brush(D2D1::ColorF(0.08f, 0.08f, 0.08f, 0.92f));
    const float w = r * 0.68f;
    const float h = r * 0.60f;
    const D2D1_RECT_F calRc = D2D1::RectF(cx - w * 0.5f, cy - h * 0.45f, cx + w * 0.5f, cy + h * 0.55f);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(calRc, 0.9f, 0.9f), darkBr.Get(), 0.95f);
    dc->DrawLine(
        D2D1::Point2F(calRc.left + 0.3f, calRc.top + h * 0.32f),
        D2D1::Point2F(calRc.right - 0.3f, calRc.top + h * 0.32f),
        darkBr.Get(), 0.9f
    );
    // Tiny dot grid inside calendar icon
    for (int ry = 0; ry < 2; ++ry) {
        const float dy = calRc.top + h * (0.56f + ry * 0.24f);
        for (int rx = 0; rx < 3; ++rx) {
            const float dx = calRc.left + w * (0.27f + rx * 0.23f);
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), 0.48f, 0.48f), darkBr.Get());
        }
    }
}

void DrawFivePointStar(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    float cx,
    float cy,
    float outerR,
    float innerR,
    ID2D1Brush* brush
) {
    if (!factory || !dc || !brush) return;
    constexpr float kPi = 3.14159265f;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) {
        return;
    }
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    for (int i = 0; i < 10; ++i) {
        const float ang = -kPi * 0.5f + static_cast<float>(i) * (kPi / 5.0f);
        const float rad = (i % 2 == 0) ? outerR : innerR;
        const D2D1_POINT_2F pt = D2D1::Point2F(cx + std::cos(ang) * rad, cy + std::sin(ang) * rad);
        if (i == 0) sink->BeginFigure(pt, D2D1_FIGURE_BEGIN_FILLED);
        else sink->AddLine(pt);
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(sink->Close())) {
        dc->FillGeometry(geo.Get(), brush);
    }
}

void DrawSchedulePill(
    Renderer& renderer,
    const D2D1_RECT_F& pillRc,
    const std::wstring& title,
    const D2D1_COLOR_F& accent,
    const D2D1_COLOR_F& bgTint
) {
    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    if (!dc || !dwrite) return;

    const float h = pillRc.bottom - pillRc.top;
    const float r = h * 0.5f;
    dc->FillRoundedRectangle(D2D1::RoundedRect(pillRc, r, r), renderer.Brush(bgTint).Get());

    const float badgeR = 9.0f;
    const float badgeCx = pillRc.left + r;
    const float badgeCy = pillRc.top + r;
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(badgeCx, badgeCy), badgeR, badgeR), renderer.Brush(accent).Get());
    DrawMiniCalendarGlyph(renderer, badgeCx, badgeCy, badgeR);

    IDWriteTextFormat* txtFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f);
    if (txtFmt) {
        txtFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        txtFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{};
        trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        dwrite->CreateEllipsisTrimmingSign(txtFmt, &ellipsis);
        txtFmt->SetTrimming(&trim, ellipsis.Get());
        const D2D1_RECT_F txtRc = D2D1::RectF(badgeCx + badgeR + 5.0f, pillRc.top, pillRc.right - 7.0f, pillRc.bottom);
        dc->DrawTextW(
            title.c_str(), static_cast<UINT32>(title.size()), txtFmt, txtRc,
            renderer.Brush(accent).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP
        );
        DWRITE_TRIMMING noTrim{};
        noTrim.granularity = DWRITE_TRIMMING_GRANULARITY_NONE;
        txtFmt->SetTrimming(&noTrim, nullptr);
        txtFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
}

void DrawScheduleColumn(
    Renderer& renderer,
    const SYSTEMTIME& st,
    const UiRenderState& state,
    float schedL,
    float schedR,
    float boxTop,
    float boxSize,
    float pxScale
) {
    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    auto* factory = renderer.D2DFactory();
    const auto& fonts = renderer.Fonts();
    if (!dc || !dwrite || !factory || schedR - schedL < 70.0f) {
        return;
    }
    auto snapPx = [pxScale](float v) -> float {
        return std::round(v * pxScale) / pxScale;
    };

    const D2D1_COLOR_F iosGray = D2D1::ColorF(142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 1.0f);
    const D2D1_COLOR_F iosEmpty = D2D1::ColorF(142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 0.78f);
    const D2D1_COLOR_F iosAmber = D2D1::ColorF(1.0f, 159.0f / 255.0f, 10.0f / 255.0f, 1.0f);
    const D2D1_COLOR_F iosAmberBg = D2D1::ColorF(1.0f, 159.0f / 255.0f, 10.0f / 255.0f, 0.18f);
    const D2D1_COLOR_F iosRed = D2D1::ColorF(253.0f / 255.0f, 68.0f / 255.0f, 57.0f / 255.0f, 1.0f);
    const D2D1_COLOR_F iosWhite = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.97f);

    static constexpr const wchar_t* kWeekNames[7] = {
        L"日", L"一", L"二", L"三", L"四", L"五", L"六"
    };

    const bool hasScheduled = state.scheduledReminders && !state.scheduledReminders->empty();
    if (!hasScheduled) {
        const int wd = std::clamp(static_cast<int>(st.wDayOfWeek), 0, 6);
        wchar_t dateBuf[32];
        _snwprintf_s(dateBuf, _TRUNCATE, L"%u月%u日 星期%s", st.wMonth, st.wDay, kWeekNames[wd]);

        const float headerCy = snapPx(boxTop + 11.0f);
        IDWriteTextFormat* hdrFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.8f);
        DrawInkText(
            dc, dwrite, hdrFmt,
            dateBuf, static_cast<UINT32>(wcslen(dateBuf)),
            schedL, InkHAlign::Left, headerCy, InkVAlign::Center,
            renderer.Brush(iosGray).Get()
        );

        const float bodyTop = boxTop + 26.0f;
        const float bodyBot = boxTop + boxSize - 6.0f;
        IDWriteTextFormat* emptyFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 12.2f);
        DrawInkText(
            dc, dwrite, emptyFmt,
            L"无日程", 3,
            schedL, InkHAlign::Left, snapPx(0.5f * (bodyTop + bodyBot)), InkVAlign::Center,
            renderer.Brush(iosEmpty).Get()
        );
        return;
    }

    // Group dated reminders in chronological order (up to 2 date groups matching 1:1 iOS Calendar image)
    struct DateGroup {
        std::wstring dueDate;
        int count = 0;
        std::wstring firstTitle;
    };
    std::vector<DateGroup> groups;
    for (const auto& rem : *state.scheduledReminders) {
        if (rem.dueDate.empty()) continue;
        if (!groups.empty() && groups.back().dueDate == rem.dueDate) {
            ++groups.back().count;
        } else if (groups.size() < 2) {
            groups.push_back(DateGroup{ rem.dueDate, 1, rem.title });
        }
    }

    IDWriteTextFormat* hdrFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.6f);
    IDWriteTextFormat* multiFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_BOLD, 11.8f);

    float groupTop = snapPx(boxTop + 5.0f);
    for (const auto& g : groups) {
        int yy = 0, mm = 0, dd = 0, wd = 0;
        wchar_t dateBuf[32]{};
        if (ReminderService::ParseIsoDate(g.dueDate, yy, mm, dd, wd)) {
            _snwprintf_s(dateBuf, _TRUNCATE, L"%d月%d日 星期%s", mm, dd, kWeekNames[wd]);
        } else {
            wcscpy_s(dateBuf, g.dueDate.c_str());
        }

        DrawInkText(
            dc, dwrite, hdrFmt,
            dateBuf, static_cast<UINT32>(wcslen(dateBuf)),
            schedL, InkHAlign::Left, snapPx(groupTop + 6.0f), InkVAlign::Center,
            renderer.Brush(iosGray).Get()
        );

        const float rowTop = snapPx(groupTop + 17.5f);
        if (g.count >= 2) {
            // 1:1 uploaded image top half: overlapping amber calendar circle + red star circle + white "N个全天日程"
            constexpr float kBadgeR = 8.5f;
            const float cy = rowTop + 11.0f;
            const float c1x = schedL + kBadgeR;
            const float c2x = c1x + 9.5f;

            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(c1x, cy), kBadgeR, kBadgeR), renderer.Brush(iosAmber).Get());
            DrawMiniCalendarGlyph(renderer, c1x, cy, kBadgeR);

            // Thin dark halo ring around the front red circle for crisp iOS overlap separation
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(c2x, cy), kBadgeR + 0.9f, kBadgeR + 0.9f),
                renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.95f)).Get());
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(c2x, cy), kBadgeR, kBadgeR), renderer.Brush(iosRed).Get());
            DrawFivePointStar(factory, dc, c2x, cy + 0.1f, 4.3f, 1.9f,
                renderer.Brush(D2D1::ColorF(0.08f, 0.08f, 0.08f, 0.94f)).Get());

            wchar_t cntBuf[32]{};
            _snwprintf_s(cntBuf, _TRUNCATE, L"%d个全天日程", g.count);
            if (multiFmt) {
                multiFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                multiFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                dc->DrawTextW(
                    cntBuf, static_cast<UINT32>(wcslen(cntBuf)), multiFmt,
                    D2D1::RectF(c2x + kBadgeR + 5.5f, rowTop, schedR, rowTop + 22.0f),
                    renderer.Brush(iosWhite).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
                multiFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
        } else {
            // 1:1 uploaded image bottom half: amber-tinted capsule + amber calendar badge + bold amber title
            DrawSchedulePill(renderer, D2D1::RectF(schedL, rowTop, schedR, rowTop + 22.0f), g.firstTitle, iosAmber, iosAmberBg);
        }

        groupTop = snapPx(groupTop + 52.0f);
    }
}

} // namespace

void DrawClockPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state
) {
    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    auto* factory = renderer.D2DFactory();
    if (!dc || !dwrite || !factory) {
        return;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    const float x = contentRect.left;
    const float availW = contentRect.right - contentRect.left;
    const float totalH = contentRect.bottom - contentRect.top;
    const float midY = (contentRect.top + contentRect.bottom) * 0.5f;
    const float pxScale = std::max(renderer.Dpi() / 96.0f, 0.5f);
    auto snapPx = [pxScale](float v) -> float {
        return std::round(v * pxScale) / pxScale;
    };

    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();
    const float boxSize = std::min(118.0f, std::max(96.0f, totalH - 2.0f));
    const float boxTop = midY - boxSize * 0.5f;
    const float divTop = snapPx(midY - 45.0f);
    const float divBot = snapPx(midY + 45.0f);
    const D2D1_COLOR_F divColor = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f);

    if (availW >= 520.0f) {
        // Expanded 4-column iOS architectural grid (NO divider between paired Calendar and Schedule):
        //   Col 1 [x+4 .. x+118]           (114 DIP): Clock + 2x2 Current Weather
        //   Col 2 [x+142 .. x+306]         (164 DIP): 5-day Forecast Bars
        //   Col 3 [x+324 .. x+442]         (118 DIP): Embedded 1:1 iOS Calendar
        //   Col 4 [x+450 .. right-4]       (114 DIP): Paired Schedule ("日程" / "无日程")
        const float leftL = x + 4.0f;
        const float leftR = x + 118.0f;
        const float div1X = snapPx(leftR + 12.0f);
        const float fcL = snapPx(div1X + 12.0f);
        const float fcR = snapPx(fcL + 164.0f);
        const float div2X = snapPx(fcR + 12.0f);
        const float boxLeft = snapPx(div2X + 6.0f);
        const float schedL = snapPx(boxLeft + boxSize + 8.0f);
        const float schedR = snapPx(contentRect.right - 4.0f);

        auto divBr = renderer.Brush(divColor);
        dc->DrawLine(D2D1::Point2F(div1X, divTop), D2D1::Point2F(div1X, divBot), divBr.Get(), 0.85f);
        dc->DrawLine(D2D1::Point2F(div2X, divTop), D2D1::Point2F(div2X, divBot), divBr.Get(), 0.85f);

        DrawClockAndWeatherColumn(renderer, roundCap, st, state.weather, leftL, leftR, midY, pxScale);
        DrawFiveDayForecast(renderer, roundCap, st, state.weather, fcL, fcR, totalH, midY, pxScale);
        DrawEmbeddedCalendar(renderer, st, state.scheduledReminders, boxLeft, boxTop, boxSize, pxScale);
        DrawScheduleColumn(renderer, st, state, schedL, schedR, boxTop, boxSize, pxScale);
        return;
    }

    // Fallback 3-column symmetric layout if contentRect is narrower than 520 DIP
    const float boxRight = contentRect.right - 2.0f;
    const float boxLeft = boxRight - boxSize;
    const float leftL = x + 4.0f;
    const float leftR = x + 118.0f;
    const float div1X = snapPx(leftR + 12.0f);
    const float fcL = snapPx(div1X + 12.0f);
    const float div2X = snapPx(boxLeft - 5.5f);
    const float fcR = snapPx(div2X - 11.5f);

    if (fcR - fcL >= 140.0f) {
        auto divBr = renderer.Brush(divColor);
        dc->DrawLine(D2D1::Point2F(div1X, divTop), D2D1::Point2F(div1X, divBot), divBr.Get(), 0.85f);
        dc->DrawLine(D2D1::Point2F(div2X, divTop), D2D1::Point2F(div2X, divBot), divBr.Get(), 0.85f);
    }

    DrawClockAndWeatherColumn(renderer, roundCap, st, state.weather, leftL, leftR, midY, pxScale);
    DrawFiveDayForecast(renderer, roundCap, st, state.weather, fcL, fcR, totalH, midY, pxScale);
    DrawEmbeddedCalendar(renderer, st, state.scheduledReminders, boxLeft, boxTop, boxSize, pxScale);
}

} // namespace yland
