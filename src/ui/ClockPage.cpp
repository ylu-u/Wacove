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

bool DecodeChineseLunarDate(
    int year,
    int month,
    int day,
    int& outMonth,
    int& outDay,
    bool& outIsLeap,
    int& outMonthDays
) {
    if (year < 2021 || year > 2060) {
        return false;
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
    int foundDim = 30;
    for (int m = 1; m <= monthsInYear; ++m) {
        const int dim = ((packed >> (m - 1)) & 1u) ? 30 : 29;
        if (remDays < dim) {
            foundM = m;
            lunarDay = remDays + 1;
            foundDim = dim;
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
    outMonth = std::clamp(monthNum, 1, 12);
    outDay = std::clamp(lunarDay, 1, 30);
    outIsLeap = isLeap;
    outMonthDays = foundDim;
    return true;
}

std::wstring FormatChineseLunarDate(int year, int month, int day) {
    static int s_cachedY = 0;
    static int s_cachedM = 0;
    static int s_cachedD = 0;
    static std::wstring s_cachedStr;
    if (year == s_cachedY && month == s_cachedM && day == s_cachedD && !s_cachedStr.empty()) {
        return s_cachedStr;
    }

    int monthNum = 1, lunarDay = 1, monthDays = 30;
    bool isLeap = false;
    if (!DecodeChineseLunarDate(year, month, day, monthNum, lunarDay, isLeap, monthDays)) {
        return {};
    }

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

// Built-in zero-allocation offline Holiday Engine (2021..2060):
// Combines exact Lunar festivals (including dynamic 29/30-day 除夕), astronomical Solar Terms (清明 / 冬至),
// statutory Chinese holidays, and major international holidays.
int GetBuiltInHolidays(int year, int month, int day, const wchar_t* outNames[2]) {
    int count = 0;
    auto push = [&](const wchar_t* name) {
        if (count < 2) {
            outNames[count++] = name;
        }
    };

    // 1. Traditional Chinese Lunar festivals
    int lm = 0, ld = 0, ldim = 30;
    bool leap = false;
    if (DecodeChineseLunarDate(year, month, day, lm, ld, leap, ldim) && !leap) {
        if (lm == 12 && ld == ldim)      push(L"除夕");
        else if (lm == 1 && ld == 1)     push(L"春节");
        else if (lm == 1 && ld == 15)    push(L"元宵节");
        else if (lm == 2 && ld == 2)     push(L"龙抬头");
        else if (lm == 5 && ld == 5)     push(L"端午节");
        else if (lm == 7 && ld == 7)     push(L"七夕节");
        else if (lm == 7 && ld == 15)    push(L"中元节");
        else if (lm == 8 && ld == 15)    push(L"中秋节");
        else if (lm == 9 && ld == 9)     push(L"重阳节");
        else if (lm == 12 && ld == 8)    push(L"腊八节");
        else if (lm == 12 && ld == 23)   push(L"小年");
    }

    // 2. Astronomical Solar-Term festivals (exact 21st-century 2000..2099 formula)
    if (year >= 2000 && year <= 2099) {
        const int yy = year - 2000;
        if (month == 4) {
            const int qmDay = static_cast<int>(yy * 0.2422 + 4.81) - (yy / 4);
            if (day == qmDay) push(L"清明节");
        } else if (month == 12) {
            const int dzDay = static_cast<int>(yy * 0.2422 + 21.94) - (yy / 4);
            if (day == dzDay) push(L"冬至");
        }
    }

    // 3. Gregorian statutory & popular holidays
    if (month == 1 && day == 1)        push(L"元旦");
    else if (month == 2 && day == 14)  push(L"情人节");
    else if (month == 3 && day == 8)   push(L"妇女节");
    else if (month == 4 && day == 1)   push(L"愚人节");
    else if (month == 5 && day == 1)   push(L"劳动节");
    else if (month == 5 && day == 4)   push(L"青年节");
    else if (month == 6 && day == 1)   push(L"儿童节");
    else if (month == 8 && day == 1)   push(L"建军节");
    else if (month == 9 && day == 10)  push(L"教师节");
    else if (month == 10 && day == 1)  push(L"国庆节");
    else if (month == 10 && day == 31) push(L"万圣夜");
    else if (month == 12 && day == 24) push(L"平安夜");
    else if (month == 12 && day == 25) push(L"圣诞节");

    // 4. Nth-weekday floating holidays (Mother's Day, Father's Day, Thanksgiving)
    if (month == 5 || month == 6 || month == 11) {
        const int wd0 = FirstWeekdayOfMonth(year, month); // 0=Sun..6=Sat
        const int wd = (wd0 + day - 1) % 7;
        const int nth = (day - 1) / 7 + 1;
        if (month == 5 && wd == 0 && nth == 2)      push(L"母亲节");
        else if (month == 6 && wd == 0 && nth == 3) push(L"父亲节");
        else if (month == 11 && wd == 4 && nth == 4) push(L"感恩节");
    }

    return count;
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
    const UiRenderState& state,
    float boxLeft,
    float boxTop,
    float boxW,
    float boxH,
    float pxScale,
    std::vector<HitTarget>& outHits
) {
    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();
    auto snapPx = [pxScale](float v) -> float {
        return std::round(v * pxScale) / pxScale;
    };

    const D2D1_COLOR_F iosRed     = D2D1::ColorF(1.0f, 69.0f / 255.0f, 58.0f / 255.0f, 1.0f);            // #FF453A
    const D2D1_COLOR_F iosAmber   = D2D1::ColorF(1.0f, 159.0f / 255.0f, 10.0f / 255.0f, 0.96f);          // #FF9F0A
    const D2D1_COLOR_F iosDoneDot = D2D1::ColorF(152.0f / 255.0f, 152.0f / 255.0f, 157.0f / 255.0f, 0.68f);
    const D2D1_COLOR_F iosGray    = D2D1::ColorF(142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 1.0f); // #8E8E93
    const D2D1_COLOR_F iosWhite   = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f);

    const int firstWd = FirstWeekdayOfMonth(st.wYear, st.wMonth);
    const int days = DaysInMonth(st.wYear, st.wMonth);
    const int numRows = std::clamp((firstWd + days + 6) / 7, 4, 6);
    const int selectedDay = (state.selectedCalendarDay >= 1 && state.selectedCalendarDay <= days)
        ? state.selectedCalendarDay
        : static_cast<int>(st.wDay);

    // Strictly symmetric 7-column iOS calendar grid (126 DIP -> 17.0 DIP per column)
    constexpr float kPadX = 3.5f;
    const float gridLeft = boxLeft + kPadX;
    const float gridW = boxW - 2.0f * kPadX;
    const float cellW = gridW / 7.0f;

    // Header Row: "12月 | 腊月初七" (updates live to show the selected day's Lunar date!)
    const float headerCy = snapPx(boxTop + 7.2f);
    const float headerLeft = snapPx(gridLeft + 0.5f * cellW - 4.8f);
    constexpr float kMonthFontSize = 10.8f;
    constexpr float kLunarFontSize = 10.0f;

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

    const std::wstring lunarStr = FormatChineseLunarDate(st.wYear, st.wMonth, selectedDay);
    if (!lunarStr.empty()) {
        const float divX = snapPx(headerLeft + monthInk.width() + 5.0f);
        dc->DrawLine(
            D2D1::Point2F(divX, headerCy - 4.3f),
            D2D1::Point2F(divX, headerCy + 4.3f),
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
    constexpr float kWkFontSize = 8.6f;
    IDWriteTextFormat* wkFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_BOLD, kWkFontSize);
    const float wkRefCenterY = MeasureReferenceInkCenterY(dwrite, wkFmt, L"日六", 2);
    const float weekdayCy = snapPx(boxTop + 20.2f);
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

    // Date Grid: generous Apple-calibrated row pitch so digits and underlines/capsules breathe cleanly
    float firstRowCy = boxTop + 34.2f;
    float rowStepY = 18.8f;
    float dayFontSize = 9.5f;
    float circleR = snapPx(6.45f);

    if (numRows == 6) {
        firstRowCy = boxTop + 33.2f;
        rowStepY = 15.8f;
        dayFontSize = 8.8f;
        circleR = snapPx(5.70f);
    } else if (numRows == 4) {
        firstRowCy = boxTop + 37.2f;
        rowStepY = 20.6f;
        dayFontSize = 9.7f;
        circleR = snapPx(6.80f);
    }
    (void)boxH;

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
        const bool isToday = (d == static_cast<int>(st.wDay));
        const bool isSelected = (d == selectedDay);
        const bool isHovered = (state.hoveredCalendarDay == d);
        const bool isWeekend = (col == 0 || col == 6);

        // Emit clickable hit cell for every day of the current month
        const D2D1_RECT_F cellHit = D2D1::RectF(
            cx - cellW * 0.5f, cy - rowStepY * 0.48f,
            cx + cellW * 0.5f, cy + rowStepY * 0.52f
        );
        outHits.push_back(HitTarget{ HitId::CalendarDay, cellHit, false, d });

        // Selection / Today / Hover circle backdrop
        if (isToday && isSelected) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), circleR, circleR), renderer.Brush(iosRed).Get());
        } else if (isSelected) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), circleR, circleR),
                            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f)).Get());
        } else if (isHovered) {
            const D2D1_COLOR_F hovCol = isToday
                ? D2D1::ColorF(1.0f, 69.0f / 255.0f, 58.0f / 255.0f, 0.18f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f);
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), circleR, circleR), renderer.Brush(hovCol).Get());
        }

        // Check Lunar 初一 ("农历月出": 1st day of a Lunar month -> airy iOS thin red horizontal line beneath date)
        int lm = 0, ld = 0, ldim = 30;
        bool leap = false;
        const bool isLunarNewMonth = DecodeChineseLunarDate(st.wYear, st.wMonth, d, lm, ld, leap, ldim) && (ld == 1);

        // Collect all schedule colors on day d for single-capsule multi-color splicing (一个胶囊形状内拼接多色)
        D2D1_COLOR_F dotColors[4]{};
        int dotCount = 0;
        if (state.scheduledReminders) {
            const wchar_t* hols[2]{};
            const int hCnt = GetBuiltInHolidays(st.wYear, st.wMonth, d, hols);
            for (int h = 0; h < hCnt && dotCount < 4; ++h) {
                dotColors[dotCount++] = iosRed;
            }
            if (!state.scheduledReminders->empty()) {
                wchar_t dayIso[16]{};
                _snwprintf_s(dayIso, _TRUNCATE, L"%04u-%02u-%02d", st.wYear, st.wMonth, d);
                for (const auto& rem : *state.scheduledReminders) {
                    if (rem.dueDate == dayIso && dotCount < 4) {
                        const bool isDone = (rem.completed || rem.completing);
                        dotColors[dotCount++] = isDone ? iosDoneDot : iosAmber;
                    }
                }
            }
        }

        if (isLunarNewMonth) {
            float lineY = 0.0f;
            if (isSelected) {
                lineY = snapPx(cy + circleR + (numRows == 6 ? 1.35f : 1.75f));
            } else {
                lineY = snapPx(cy + (numRows == 6 ? 5.10f : (numRows == 4 ? 6.35f : 5.95f)));
            }
            const float halfLineW = (numRows == 6) ? 3.25f : 3.60f;
            dc->DrawLine(
                D2D1::Point2F(cx - halfLineW, lineY),
                D2D1::Point2F(cx + halfLineW, lineY),
                renderer.Brush(iosRed).Get(),
                1.05f,
                roundCap
            );
        }

        if (dotCount > 0) {
            float dotY = 0.0f;
            if (isSelected) {
                const float extra = isLunarNewMonth ? (numRows == 6 ? 3.0f : 3.5f) : (numRows == 6 ? 1.55f : 1.95f);
                dotY = snapPx(cy + circleR + extra);
            } else if (isLunarNewMonth) {
                dotY = snapPx(cy + (numRows == 6 ? 6.95f : (numRows == 4 ? 8.35f : 7.85f)));
            } else {
                dotY = snapPx(cy + (numRows == 6 ? 5.75f : (numRows == 4 ? 7.15f : 6.75f)));
            }

            if (dotCount == 1) {
                const float rDot = (numRows == 6) ? 1.12f : 1.20f;
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, dotY), rDot, rDot),
                                renderer.Brush(dotColors[0]).Get());
            } else {
                // Single unified horizontal capsule (Pill) with multiple schedule colors spliced seamlessly inside!
                const float capH = (numRows == 6) ? 2.15f : 2.30f;
                const float capR = capH * 0.5f;
                const float capW = (dotCount == 2) ? 5.5f : ((dotCount == 3) ? 7.3f : 8.8f);
                const D2D1_RECT_F capRc = D2D1::RectF(cx - capW * 0.5f, dotY - capR, cx + capW * 0.5f, dotY + capR);

                const float eps = std::clamp(0.45f / std::max(capW * pxScale, 4.0f), 0.008f, 0.045f);
                D2D1_GRADIENT_STOP stops[16]{};
                UINT32 stopCnt = 0;
                for (int k = 0; k < dotCount; ++k) {
                    const float p0 = static_cast<float>(k) / static_cast<float>(dotCount);
                    const float p1 = static_cast<float>(k + 1) / static_cast<float>(dotCount);
                    const D2D1_COLOR_F segCol = dotColors[k];

                    if (k == 0) {
                        stops[stopCnt++] = { 0.0f, segCol };
                    } else {
                        const D2D1_COLOR_F prev = dotColors[k - 1];
                        const bool sameColor = (std::fabs(prev.r - segCol.r) + std::fabs(prev.g - segCol.g) + std::fabs(prev.b - segCol.b) < 0.04f);
                        if (sameColor) {
                            // Subtle micro-seam inside capsule when two adjacent events share the exact same color
                            stops[stopCnt++] = { std::max(0.0f, p0 - eps * 1.4f), prev };
                            stops[stopCnt++] = { p0, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.52f) };
                            stops[stopCnt++] = { std::min(1.0f, p0 + eps * 1.4f), segCol };
                        } else {
                            stops[stopCnt++] = { std::max(0.0f, p0 - eps), prev };
                            stops[stopCnt++] = { std::min(1.0f, p0 + eps), segCol };
                        }
                    }

                    if (k + 1 == dotCount) {
                        stops[stopCnt++] = { 1.0f, segCol };
                    } else {
                        (void)p1;
                    }
                }

                Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopColl;
                Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> capBrush;
                if (SUCCEEDED(dc->CreateGradientStopCollection(stops, stopCnt, &stopColl)) &&
                    SUCCEEDED(dc->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(
                            D2D1::Point2F(capRc.left, dotY),
                            D2D1::Point2F(capRc.right, dotY)),
                        stopColl.Get(), &capBrush))) {
                    dc->FillRoundedRectangle(D2D1::RoundedRect(capRc, capR, capR), capBrush.Get());
                } else {
                    dc->FillRoundedRectangle(D2D1::RoundedRect(capRc, capR, capR), renderer.Brush(dotColors[0]).Get());
                }
            }
        }

        wchar_t numBuf[8];
        _snwprintf_s(numBuf, _TRUNCATE, L"%d", d);
        const float opticalShift = (numBuf[0] == L'1') ? 0.18f : 0.0f;
        D2D1_COLOR_F digitCol = isWeekend ? iosGray : iosWhite;
        if (isToday && isSelected) {
            digitCol = D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
        } else if (isSelected) {
            digitCol = D2D1::ColorF(0.07f, 0.07f, 0.08f, 0.98f);
        } else if (isToday) {
            digitCol = iosRed;
        }

        DrawInkText(
            dc, dwrite, dayFmt,
            numBuf, static_cast<UINT32>(wcslen(numBuf)),
            cx, InkHAlign::Center, cy, InkVAlign::Center,
            renderer.Brush(digitCol).Get(),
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
    auto darkBr = renderer.Brush(D2D1::ColorF(0.07f, 0.07f, 0.07f, 0.95f));
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();

    // Enlarged crisp iOS calendar glyph inside amber circle (~1.08r x 0.96r)
    const float w = r * 1.08f;
    const float h = r * 0.96f;
    const D2D1_RECT_F calRc = D2D1::RectF(cx - w * 0.5f, cy - h * 0.44f, cx + w * 0.5f, cy + h * 0.56f);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(calRc, 1.45f, 1.45f), darkBr.Get(), 1.15f);

    // Top calendar binding pins
    dc->DrawLine(D2D1::Point2F(cx - w * 0.24f, calRc.top - 0.95f),
                 D2D1::Point2F(cx - w * 0.24f, calRc.top + 0.65f), darkBr.Get(), 1.10f, roundCap);
    dc->DrawLine(D2D1::Point2F(cx + w * 0.24f, calRc.top - 0.95f),
                 D2D1::Point2F(cx + w * 0.24f, calRc.top + 0.65f), darkBr.Get(), 1.10f, roundCap);

    // Header separator bar
    dc->DrawLine(
        D2D1::Point2F(calRc.left + 0.4f, calRc.top + h * 0.31f),
        D2D1::Point2F(calRc.right - 0.4f, calRc.top + h * 0.31f),
        darkBr.Get(), 1.02f
    );
    // Crisp 3x2 date dot matrix
    for (int ry = 0; ry < 2; ++ry) {
        const float dy = calRc.top + h * (0.54f + ry * 0.24f);
        for (int rx = 0; rx < 3; ++rx) {
            const float dx = calRc.left + w * (0.25f + rx * 0.25f);
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), 0.64f, 0.64f), darkBr.Get());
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

enum class ScheduleEntryKind {
    Holiday = 0,
    ActiveReminder = 1,
    CompletedReminder = 2
};

struct ScheduleEntry {
    ScheduleEntryKind kind = ScheduleEntryKind::ActiveReminder;
    std::wstring title;
};

void DrawMiniCheckGlyph(
    Renderer& renderer,
    float cx,
    float cy,
    float r,
    float alpha = 1.0f
) {
    auto* dc = renderer.DC();
    if (!dc) return;
    auto br = renderer.Brush(D2D1::ColorF(0.08f, 0.08f, 0.09f, 0.90f * alpha));
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();
    const float s = r / 8.5f;
    dc->DrawLine(D2D1::Point2F(cx - 3.0f * s, cy + 0.2f * s),
                 D2D1::Point2F(cx - 0.8f * s, cy + 2.4f * s), br.Get(), 1.55f * s, roundCap);
    dc->DrawLine(D2D1::Point2F(cx - 0.8f * s, cy + 2.4f * s),
                 D2D1::Point2F(cx + 3.3f * s, cy - 2.3f * s), br.Get(), 1.55f * s, roundCap);
}

void DrawEntryBadgeCircle(
    Renderer& renderer,
    ScheduleEntryKind kind,
    float cx,
    float cy,
    float r,
    float alpha = 1.0f
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    if (!dc || !factory) return;

    if (kind == ScheduleEntryKind::Holiday) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r),
                        renderer.Brush(D2D1::ColorF(253.0f / 255.0f, 68.0f / 255.0f, 57.0f / 255.0f, alpha)).Get());
        DrawFivePointStar(factory, dc, cx, cy + 0.1f, r * 0.50f, r * 0.22f,
                          renderer.Brush(D2D1::ColorF(0.07f, 0.07f, 0.07f, 0.95f * alpha)).Get());
    } else if (kind == ScheduleEntryKind::CompletedReminder) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r),
                        renderer.Brush(D2D1::ColorF(148.0f / 255.0f, 148.0f / 255.0f, 154.0f / 255.0f, 0.42f * alpha)).Get());
        DrawMiniCheckGlyph(renderer, cx, cy, r, alpha);
    } else {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r),
                        renderer.Brush(D2D1::ColorF(1.0f, 159.0f / 255.0f, 10.0f / 255.0f, alpha)).Get());
        DrawMiniCalendarGlyph(renderer, cx, cy, r);
    }
}

void DrawScheduleEntryPill(
    Renderer& renderer,
    const D2D1_RECT_F& pillRc,
    const ScheduleEntry& entry,
    float alpha = 1.0f
) {
    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    if (!dc || !dwrite || alpha <= 0.01f) return;

    D2D1_COLOR_F bgTint{};
    D2D1_COLOR_F textColor{};
    bool strikethrough = false;

    switch (entry.kind) {
    case ScheduleEntryKind::Holiday:
        bgTint = D2D1::ColorF(253.0f / 255.0f, 68.0f / 255.0f, 57.0f / 255.0f, 0.21f * alpha);
        textColor = D2D1::ColorF(1.0f, 96.0f / 255.0f, 86.0f / 255.0f, alpha);
        break;
    case ScheduleEntryKind::CompletedReminder:
        // Authentic iOS dimmed completed schedule pill
        bgTint = D2D1::ColorF(142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 0.14f * alpha);
        textColor = D2D1::ColorF(235.0f / 255.0f, 235.0f / 255.0f, 245.0f / 255.0f, 0.44f * alpha);
        strikethrough = true;
        break;
    case ScheduleEntryKind::ActiveReminder:
    default:
        bgTint = D2D1::ColorF(1.0f, 159.0f / 255.0f, 10.0f / 255.0f, 0.18f * alpha);
        textColor = D2D1::ColorF(1.0f, 159.0f / 255.0f, 10.0f / 255.0f, alpha);
        break;
    }

    const float h = pillRc.bottom - pillRc.top;
    const float r = h * 0.5f;
    dc->FillRoundedRectangle(D2D1::RoundedRect(pillRc, r, r), renderer.Brush(bgTint).Get());

    const float badgeR = std::min(8.7f, r - 1.8f);
    const float badgeCx = pillRc.left + r;
    const float badgeCy = pillRc.top + r;
    DrawEntryBadgeCircle(renderer, entry.kind, badgeCx, badgeCy, badgeR, alpha);

    IDWriteTextFormat* txtFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.3f);
    if (txtFmt) {
        txtFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        txtFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{};
        trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        dwrite->CreateEllipsisTrimmingSign(txtFmt, &ellipsis);
        txtFmt->SetTrimming(&trim, ellipsis.Get());

        const D2D1_RECT_F txtRc = D2D1::RectF(badgeCx + badgeR + 4.8f, pillRc.top, pillRc.right - 6.5f, pillRc.bottom);
        dc->DrawTextW(
            entry.title.c_str(), static_cast<UINT32>(entry.title.size()), txtFmt, txtRc,
            renderer.Brush(textColor).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP
        );

        if (strikethrough && !entry.title.empty()) {
            const float availTxtW = std::max(1.0f, txtRc.right - txtRc.left);
            const float rawW = MeasureInkWidth(dwrite, txtFmt, entry.title.c_str(), static_cast<UINT32>(entry.title.size()));
            const float strikeW = std::min(availTxtW, rawW);
            if (strikeW > 2.0f) {
                const float midY = (pillRc.top + pillRc.bottom) * 0.5f + 0.3f;
                dc->DrawLine(
                    D2D1::Point2F(txtRc.left, midY),
                    D2D1::Point2F(txtRc.left + strikeW, midY),
                    renderer.Brush(D2D1::ColorF(235.0f / 255.0f, 235.0f / 255.0f, 245.0f / 255.0f, 0.36f * alpha)).Get(),
                    0.95f
                );
            }
        }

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
    float boxH,
    float pxScale,
    std::vector<HitTarget>& outHits,
    int* outExpandedItemCount
) {
    if (outExpandedItemCount) {
        *outExpandedItemCount = 0;
    }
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

    const D2D1_COLOR_F iosGray  = D2D1::ColorF(142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 1.0f);
    const D2D1_COLOR_F iosEmpty = D2D1::ColorF(142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 0.78f);
    const D2D1_COLOR_F iosWhite = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f);
    const D2D1_COLOR_F iosDone  = D2D1::ColorF(180.0f / 255.0f, 180.0f / 255.0f, 186.0f / 255.0f, 0.56f);

    static constexpr const wchar_t* kWeekNames[7] = {
        L"日", L"一", L"二", L"三", L"四", L"五", L"六"
    };

    const int daysInMonth = DaysInMonth(st.wYear, st.wMonth);
    const int anchorDay = (state.selectedCalendarDay >= 1 && state.selectedCalendarDay <= daysInMonth)
        ? state.selectedCalendarDay
        : static_cast<int>(st.wDay);
    wchar_t anchorIsoBuf[16]{};
    _snwprintf_s(anchorIsoBuf, _TRUNCATE, L"%04u-%02u-%02d", st.wYear, st.wMonth, anchorDay);
    const std::wstring anchorIso(anchorIsoBuf);

    struct DateGroup {
        std::wstring dueDate;
        std::vector<ScheduleEntry> entries;
        bool hasHoliday = false;
        bool hasActive = false;
        bool allCompleted = true;
    };
    std::vector<DateGroup> allGroups;

    auto findOrInsertGroup = [&](const std::wstring& iso) -> DateGroup& {
        for (auto& g : allGroups) {
            if (g.dueDate == iso) return g;
        }
        allGroups.push_back(DateGroup{ iso });
        return allGroups.back();
    };

    if (state.scheduledReminders) {
        // 1. Scan built-in holidays starting from anchorDate (clicked date) .. +75 days ahead
        SYSTEMTIME stAnchor = st;
        stAnchor.wDay = static_cast<WORD>(anchorDay);
        FILETIME ftBase{};
        if (SystemTimeToFileTime(&stAnchor, &ftBase)) {
            ULARGE_INTEGER uBase{ ftBase.dwLowDateTime, ftBase.dwHighDateTime };
            for (int off = 0; off <= 75; ++off) {
                ULARGE_INTEGER uCur{};
                uCur.QuadPart = uBase.QuadPart + static_cast<ULONGLONG>(off) * 864000000000ULL;
                FILETIME ftCur{ uCur.LowPart, uCur.HighPart };
                SYSTEMTIME stCur{};
                if (!FileTimeToSystemTime(&ftCur, &stCur)) continue;

                const wchar_t* hols[2]{};
                const int hCnt = GetBuiltInHolidays(stCur.wYear, stCur.wMonth, stCur.wDay, hols);
                if (hCnt > 0) {
                    wchar_t isoBuf[16]{};
                    _snwprintf_s(isoBuf, _TRUNCATE, L"%04u-%02u-%02u", stCur.wYear, stCur.wMonth, stCur.wDay);
                    DateGroup& g = findOrInsertGroup(isoBuf);
                    for (int h = 0; h < hCnt; ++h) {
                        g.entries.push_back(ScheduleEntry{ ScheduleEntryKind::Holiday, hols[h] });
                    }
                    g.hasHoliday = true;
                    g.allCompleted = false;
                }
            }
        }

        // 2. Merge all reminders (both active and completed!) on or after anchorIso
        for (const auto& rem : *state.scheduledReminders) {
            if (rem.dueDate.empty() || rem.dueDate < anchorIso) continue;
            DateGroup& g = findOrInsertGroup(rem.dueDate);
            // If this reminder lies beyond +75 days, ensure any coinciding holiday on that date is included first
            if (!g.hasHoliday && g.entries.empty()) {
                int yy = 0, mm = 0, dd = 0, wd = 0;
                if (ReminderService::ParseIsoDate(rem.dueDate, yy, mm, dd, wd)) {
                    const wchar_t* hols[2]{};
                    const int hCnt = GetBuiltInHolidays(yy, mm, dd, hols);
                    for (int h = 0; h < hCnt; ++h) {
                        g.entries.push_back(ScheduleEntry{ ScheduleEntryKind::Holiday, hols[h] });
                        g.hasHoliday = true;
                        g.allCompleted = false;
                    }
                }
            }
            const bool isDone = (rem.completed || rem.completing);
            g.entries.push_back(ScheduleEntry{
                isDone ? ScheduleEntryKind::CompletedReminder : ScheduleEntryKind::ActiveReminder,
                rem.title
            });
            if (!isDone) {
                g.hasActive = true;
                g.allCompleted = false;
            }
        }

        // Order entries on each date so when both Reminder and Holiday exist:
        //   entries[0] = Reminder (back-left circle in collapsed overlap, Row 0 when unstacked)
        //   entries[1] = Holiday  (front-right circle in collapsed overlap, Row 1 when unstacked)
        // ensuring ZERO color/icon swap when the two overlapping circles physically separate!
        for (auto& g : allGroups) {
            if (g.entries.size() >= 2 && g.hasHoliday && !g.entries.empty() &&
                g.entries[0].kind == ScheduleEntryKind::Holiday) {
                for (size_t k = 1; k < g.entries.size(); ++k) {
                    if (g.entries[k].kind != ScheduleEntryKind::Holiday) {
                        std::swap(g.entries[0], g.entries[k]);
                        break;
                    }
                }
            }
        }
    }

    std::sort(allGroups.begin(), allGroups.end(), [](const DateGroup& a, const DateGroup& b) {
        return a.dueDate < b.dueDate;
    });
    if (allGroups.size() > 2) {
        allGroups.resize(2);
    }

    if (allGroups.empty()) {
        int yy = 0, mm = 0, dd = 0, wd = 0;
        wchar_t dateBuf[32]{};
        if (ReminderService::ParseIsoDate(anchorIso, yy, mm, dd, wd)) {
            _snwprintf_s(dateBuf, _TRUNCATE, L"%d月%d日 星期%s", mm, dd, kWeekNames[wd]);
        } else {
            _snwprintf_s(dateBuf, _TRUNCATE, L"%u月%d日", st.wMonth, anchorDay);
        }

        const float headerCy = snapPx(boxTop + 10.0f);
        IDWriteTextFormat* hdrFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.8f);
        DrawInkText(
            dc, dwrite, hdrFmt,
            dateBuf, static_cast<UINT32>(wcslen(dateBuf)),
            schedL, InkHAlign::Left, headerCy, InkVAlign::Center,
            renderer.Brush(iosGray).Get()
        );

        const float bodyTop = boxTop + 26.0f;
        const float bodyBot = boxTop + boxH - 6.0f;
        IDWriteTextFormat* emptyFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 12.2f);
        DrawInkText(
            dc, dwrite, emptyFmt,
            L"无日程", 3,
            schedL, InkHAlign::Left, snapPx(0.5f * (bodyTop + bodyBot)), InkVAlign::Center,
            renderer.Brush(iosEmpty).Get()
        );
        return;
    }

    int expandedIdx = -1;
    if (!state.expandedScheduleIso.empty() && state.scheduleExpandMix > 0.002f) {
        for (size_t i = 0; i < allGroups.size(); ++i) {
            if (allGroups[i].dueDate == state.expandedScheduleIso && allGroups[i].entries.size() >= 2) {
                expandedIdx = static_cast<int>(i);
                break;
            }
        }
    }
    const float expMix = (expandedIdx >= 0) ? std::clamp(state.scheduleExpandMix, 0.0f, 1.0f) : 0.0f;

    IDWriteTextFormat* hdrFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.6f);
    IDWriteTextFormat* multiFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_BOLD, 11.6f);

    for (size_t i = 0; i < allGroups.size(); ++i) {
        const auto& g = allGroups[i];
        const bool isThisExpanded = (static_cast<int>(i) == expandedIdx);
        const float baseGroupTop = snapPx(boxTop + 4.0f + static_cast<float>(i) * 53.0f);

        float groupAlpha = 1.0f;
        float groupTop = baseGroupTop;
        if (expandedIdx >= 0) {
            if (isThisExpanded) {
                // Linearly glide clicked group header straight to top of Schedule column
                groupTop = baseGroupTop + (snapPx(boxTop + 4.0f) - baseGroupTop) * expMix;
            } else {
                // Non-selected group linearly fades out & shifts cleanly out of the way
                groupAlpha = std::clamp(1.0f - expMix * 2.2f, 0.0f, 1.0f);
                groupTop = baseGroupTop + ((static_cast<int>(i) < expandedIdx) ? -14.0f : 18.0f) * expMix;
            }
        }
        if (groupAlpha <= 0.01f) {
            continue;
        }

        int yy = 0, mm = 0, dd = 0, wd = 0;
        wchar_t dateBuf[32]{};
        if (ReminderService::ParseIsoDate(g.dueDate, yy, mm, dd, wd)) {
            _snwprintf_s(dateBuf, _TRUNCATE, L"%d月%d日 星期%s", mm, dd, kWeekNames[wd]);
        } else {
            wcscpy_s(dateBuf, g.dueDate.c_str());
        }

        const float hdrCy = snapPx(groupTop + 6.0f);
        DrawInkText(
            dc, dwrite, hdrFmt,
            dateBuf, static_cast<UINT32>(wcslen(dateBuf)),
            schedL, InkHAlign::Left, hdrCy, InkVAlign::Center,
            renderer.Brush(D2D1::ColorF(iosGray.r, iosGray.g, iosGray.b, groupAlpha)).Get()
        );

        const float rowTop = snapPx(groupTop + 17.5f);
        const size_t totalEvents = g.entries.size();

        if (totalEvents == 1) {
            DrawScheduleEntryPill(
                renderer,
                D2D1::RectF(schedL, rowTop, schedR, rowTop + 22.0f),
                g.entries[0],
                groupAlpha
            );
            continue;
        }

        // Multi-event day (totalEvents >= 2): direct physical 2D displacement unstacking (zero chevron clutter!)
        const float t = isThisExpanded ? expMix : 0.0f;
        if (isThisExpanded && outExpandedItemCount) {
            *outExpandedItemCount = static_cast<int>(totalEvents);
        }

        // Hit targets: collapsed stack expands; expanded header or items fold smoothly back
        const int encodedDate = (yy * 10000) + (mm * 100) + dd;
        if (!isThisExpanded || t < 0.5f) {
            outHits.push_back(HitTarget{
                HitId::ScheduleGroupExpand,
                D2D1::RectF(schedL - 2.0f, rowTop - 2.0f, schedR + 2.0f, rowTop + 24.0f),
                false,
                encodedDate
            });
        } else {
            outHits.push_back(HitTarget{
                HitId::ScheduleGroupCollapse,
                D2D1::RectF(schedL - 2.0f, groupTop - 2.0f, schedR + 2.0f, rowTop),
                false,
                static_cast<int>(i)
            });
        }

        constexpr float kPillH   = 21.0f;
        constexpr float kPillR   = kPillH * 0.5f; // 10.5f
        constexpr float kBadgeR  = 8.6f;
        constexpr float kExpStep = 24.8f;

        // Summary text ("2个全天日程") glides gently right & dissolves as the overlapping badges peel apart
        const float summaryAlpha = groupAlpha * std::clamp(1.0f - t * 2.3f, 0.0f, 1.0f);
        if (summaryAlpha > 0.01f && multiFmt) {
            const float c1x = schedL + kBadgeR;
            const float c2x = c1x + 9.5f;
            wchar_t cntBuf[32]{};
            _snwprintf_s(cntBuf, _TRUNCATE, g.allCompleted ? L"%zu个已完成" : L"%zu个全天日程", totalEvents);
            const D2D1_COLOR_F cntCol = g.allCompleted
                ? D2D1::ColorF(iosDone.r, iosDone.g, iosDone.b, iosDone.a * summaryAlpha)
                : D2D1::ColorF(iosWhite.r, iosWhite.g, iosWhite.b, iosWhite.a * summaryAlpha);

            multiFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            multiFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            dc->DrawTextW(
                cntBuf, static_cast<UINT32>(wcslen(cntBuf)), multiFmt,
                D2D1::RectF(c2x + kBadgeR + 5.5f + 7.0f * t, rowTop, schedR, rowTop + kPillH),
                renderer.Brush(cntCol).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP
            );
            multiFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }

        // Clip vertical unstacking region cleanly inside Schedule column
        const D2D1_RECT_F listClip = D2D1::RectF(schedL - 2.0f, rowTop - 2.0f, schedR + 2.0f, boxTop + boxH + 1.0f);
        dc->PushAxisAlignedClip(listClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        // Draw order guarantees physical layering:
        //   1) Items k = N-1 .. 2 emerge from behind the front badge (c2x)
        //   2) Item 0 (back-left badge at c1x)
        //   3) Item 1 (front-right badge at c2x, drawn on top with dark overlap halo that fades as it slides down-left!)
        std::vector<size_t> drawOrder;
        drawOrder.reserve(totalEvents);
        for (size_t k = totalEvents; k > 2; --k) {
            drawOrder.push_back(k - 1);
        }
        drawOrder.push_back(0);
        drawOrder.push_back(1);

        for (size_t k : drawOrder) {
            // Hidden 3rd+ items stay invisible at t==0 behind badge 1 and materialize smoothly as they slide out
            const float itemVis = (k < 2)
                ? groupAlpha
                : (groupAlpha * std::clamp(t * 2.6f, 0.0f, 1.0f));
            if (itemVis <= 0.01f) continue;

            const float startBadgeCx = (k == 0) ? (schedL + kBadgeR) : (schedL + kBadgeR + 9.5f);
            const float endBadgeCx   = schedL + kPillR;
            const float curBadgeCx   = startBadgeCx + (endBadgeCx - startBadgeCx) * t;

            const float curTop     = rowTop + (static_cast<float>(k) * kExpStep - state.scheduleScrollY * t) * t;
            const float curBot     = curTop + kPillH;
            const float curBadgeCy = curTop + kPillR;

            if (curBot < listClip.top || curTop > listClip.bottom) {
                continue;
            }

            // Unfurling capsule: stretches continuously from circular badge bounds out to full pill width [schedL .. schedR]
            if (t > 0.015f) {
                const float pillL = (curBadgeCx - kBadgeR) + (schedL - (curBadgeCx - kBadgeR)) * t;
                const float pillR = (curBadgeCx + kBadgeR) + (schedR - (curBadgeCx + kBadgeR)) * t;
                const float capAlpha = itemVis * std::clamp(t * 1.35f, 0.0f, 1.0f);

                const auto& entry = g.entries[k];
                D2D1_COLOR_F bgTint{};
                D2D1_COLOR_F textColor{};
                bool strikethrough = false;
                switch (entry.kind) {
                case ScheduleEntryKind::Holiday:
                    bgTint = D2D1::ColorF(253.0f / 255.0f, 68.0f / 255.0f, 57.0f / 255.0f, 0.21f * capAlpha);
                    textColor = D2D1::ColorF(1.0f, 96.0f / 255.0f, 86.0f / 255.0f, capAlpha);
                    break;
                case ScheduleEntryKind::CompletedReminder:
                    bgTint = D2D1::ColorF(142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 0.14f * capAlpha);
                    textColor = D2D1::ColorF(235.0f / 255.0f, 235.0f / 255.0f, 245.0f / 255.0f, 0.44f * capAlpha);
                    strikethrough = true;
                    break;
                case ScheduleEntryKind::ActiveReminder:
                default:
                    bgTint = D2D1::ColorF(1.0f, 159.0f / 255.0f, 10.0f / 255.0f, 0.18f * capAlpha);
                    textColor = D2D1::ColorF(1.0f, 159.0f / 255.0f, 10.0f / 255.0f, capAlpha);
                    break;
                }

                const D2D1_RECT_F curPillRc = D2D1::RectF(pillL, curTop, pillR, curBot);
                dc->FillRoundedRectangle(D2D1::RoundedRect(curPillRc, kPillR, kPillR), renderer.Brush(bgTint).Get());

                const float txtReveal = itemVis * std::clamp((t - 0.16f) / 0.72f, 0.0f, 1.0f);
                const float txtL = curBadgeCx + kBadgeR + 4.8f;
                const float txtR = pillR - 6.0f;
                if (txtReveal > 0.01f && txtR - txtL > 8.0f) {
                    IDWriteTextFormat* txtFmt = GetWidgetFmt(renderer, fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.3f);
                    if (txtFmt) {
                        txtFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        txtFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                        DWRITE_TRIMMING trim{};
                        trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
                        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
                        dwrite->CreateEllipsisTrimmingSign(txtFmt, &ellipsis);
                        txtFmt->SetTrimming(&trim, ellipsis.Get());

                        D2D1_COLOR_F revTxtCol = textColor;
                        revTxtCol.a *= (txtReveal / std::max(capAlpha, 0.01f));
                        const D2D1_RECT_F txtRc = D2D1::RectF(txtL, curTop, txtR, curBot);
                        dc->DrawTextW(
                            entry.title.c_str(), static_cast<UINT32>(entry.title.size()), txtFmt, txtRc,
                            renderer.Brush(revTxtCol).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP
                        );

                        if (strikethrough && !entry.title.empty()) {
                            const float rawW = MeasureInkWidth(dwrite, txtFmt, entry.title.c_str(), static_cast<UINT32>(entry.title.size()));
                            const float strikeW = std::min(txtR - txtL, rawW);
                            if (strikeW > 2.0f) {
                                const float midY = (curTop + curBot) * 0.5f + 0.3f;
                                dc->DrawLine(
                                    D2D1::Point2F(txtL, midY),
                                    D2D1::Point2F(txtL + strikeW, midY),
                                    renderer.Brush(D2D1::ColorF(235.0f / 255.0f, 235.0f / 255.0f, 245.0f / 255.0f, 0.36f * txtReveal)).Get(),
                                    0.95f
                                );
                            }
                        }

                        DWRITE_TRIMMING noTrim{};
                        noTrim.granularity = DWRITE_TRIMMING_GRANULARITY_NONE;
                        txtFmt->SetTrimming(&noTrim, nullptr);
                        txtFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                    }
                }
            }

            // Dark overlap separator halo around front badge (k == 1) while overlapping badge 0, fading smoothly as they separate
            if (k == 1 && t < 0.85f) {
                const float haloAlpha = itemVis * std::clamp(1.0f - t * 1.45f, 0.0f, 1.0f);
                dc->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(curBadgeCx, curBadgeCy), kBadgeR + 0.9f, kBadgeR + 0.9f),
                    renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.95f * haloAlpha)).Get()
                );
            }

            // Physical badge circle itself (continuous from t=0 stack to t=1 pill icon!)
            DrawEntryBadgeCircle(renderer, g.entries[k].kind, curBadgeCx, curBadgeCy, kBadgeR, itemVis);

            if (isThisExpanded && t >= 0.5f) {
                const D2D1_RECT_F clippedHit = D2D1::RectF(
                    schedL, std::max(curTop, listClip.top),
                    schedR, std::min(curBot, listClip.bottom)
                );
                if (clippedHit.bottom - clippedHit.top >= 6.0f) {
                    outHits.push_back(HitTarget{ HitId::ScheduleGroupCollapse, clippedHit, false, static_cast<int>(i) });
                }
            }
        }

        dc->PopAxisAlignedClip();
    }
}

} // namespace

float ComputeScheduleExpandedMaxScrollY(size_t itemCount, float viewportH) {
    if (itemCount <= 1) return 0.0f;
    constexpr float kPillH   = 21.0f;
    constexpr float kExpStep = 24.8f;
    const float totalH = static_cast<float>(itemCount - 1) * kExpStep + kPillH + 4.0f;
    return std::max(0.0f, totalH - std::max(20.0f, viewportH));
}

void DrawClockPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits,
    int* outExpandedItemCount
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
    const float boxH = std::min(126.0f, std::max(102.0f, totalH + 6.0f));
    const float boxW = 126.0f;
    const float boxTop = midY - boxH * 0.5f - 0.5f;
    const float divTop = snapPx(midY - 45.0f);
    const float divBot = snapPx(midY + 45.0f);
    const D2D1_COLOR_F divColor = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f);

    if (availW >= 520.0f) {
        // Refined 4-column iOS architectural grid with wider 126 DIP Calendar & 120+ DIP Schedule:
        const float leftL = x + 3.0f;
        const float leftR = x + 115.0f;
        const float div1X = snapPx(leftR + 10.5f);
        const float fcL = snapPx(div1X + 10.5f);
        const float fcR = snapPx(fcL + 156.0f);
        const float div2X = snapPx(fcR + 10.5f);
        const float boxLeft = snapPx(div2X + 6.0f);
        const float schedL = snapPx(boxLeft + boxW + 8.5f);
        const float schedR = snapPx(contentRect.right - 3.0f);

        auto divBr = renderer.Brush(divColor);
        dc->DrawLine(D2D1::Point2F(div1X, divTop), D2D1::Point2F(div1X, divBot), divBr.Get(), 0.85f);
        dc->DrawLine(D2D1::Point2F(div2X, divTop), D2D1::Point2F(div2X, divBot), divBr.Get(), 0.85f);

        DrawClockAndWeatherColumn(renderer, roundCap, st, state.weather, leftL, leftR, midY, pxScale);
        DrawFiveDayForecast(renderer, roundCap, st, state.weather, fcL, fcR, totalH, midY, pxScale);
        DrawEmbeddedCalendar(renderer, st, state, boxLeft, boxTop, boxW, boxH, pxScale, outHits);
        DrawScheduleColumn(renderer, st, state, schedL, schedR, boxTop, boxH, pxScale, outHits, outExpandedItemCount);
        return;
    }

    // Fallback 3-column symmetric layout if contentRect is narrower than 520 DIP
    const float boxRight = contentRect.right - 2.0f;
    const float boxLeft = boxRight - boxW;
    const float leftL = x + 3.0f;
    const float leftR = x + 115.0f;
    const float div1X = snapPx(leftR + 10.5f);
    const float fcL = snapPx(div1X + 10.5f);
    const float div2X = snapPx(boxLeft - 5.5f);
    const float fcR = snapPx(div2X - 10.5f);

    if (fcR - fcL >= 136.0f) {
        auto divBr = renderer.Brush(divColor);
        dc->DrawLine(D2D1::Point2F(div1X, divTop), D2D1::Point2F(div1X, divBot), divBr.Get(), 0.85f);
        dc->DrawLine(D2D1::Point2F(div2X, divTop), D2D1::Point2F(div2X, divBot), divBr.Get(), 0.85f);
    }

    DrawClockAndWeatherColumn(renderer, roundCap, st, state.weather, leftL, leftR, midY, pxScale);
    DrawFiveDayForecast(renderer, roundCap, st, state.weather, fcL, fcR, totalH, midY, pxScale);
    DrawEmbeddedCalendar(renderer, st, state, boxLeft, boxTop, boxW, boxH, pxScale, outHits);
}

} // namespace yland
