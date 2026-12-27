#include "ui/Pages.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace yland {

namespace {

constexpr float kBlockH = 116.0f;
constexpr float kRowH = 26.0f;
constexpr float kRowGap = 2.0f;
constexpr float kPadY = 2.0f;

constexpr D2D1_COLOR_F kIosRed = { 253.0f / 255.0f, 68.0f / 255.0f, 57.0f / 255.0f, 1.0f };
constexpr D2D1_COLOR_F kIosGray = { 142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 1.0f };
constexpr D2D1_COLOR_F kIosAmber = { 1.0f, 166.0f / 255.0f, 62.0f / 255.0f, 1.0f };
constexpr D2D1_COLOR_F kIosGreen = { 50.0f / 255.0f, 215.0f / 255.0f, 75.0f / 255.0f, 1.0f };

int PositiveModInt(int v, int m) {
    const int r = v % m;
    return (r < 0) ? (r + m) : r;
}

std::wstring FormatCountdown(uint64_t remainingMs) {
    // Round up partial seconds so countdown shows "00:01" until it hits 0 ("计时器" alert)
    const uint64_t totalSec = (remainingMs + 999ull) / 1000ull;
    const uint64_t h = totalSec / 3600ull;
    const uint64_t m = (totalSec % 3600ull) / 60ull;
    const uint64_t s = totalSec % 60ull;
    wchar_t buf[32]{};
    if (h > 0) {
        _snwprintf_s(buf, _TRUNCATE, L"%llu:%02llu:%02llu", h, m, s);
    } else {
        _snwprintf_s(buf, _TRUNCATE, L"%02llu:%02llu", m, s);
    }
    return buf;
}

void DrawSmallRoundedPlayGlyph(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    float cx,
    float cy,
    float size,
    ID2D1Brush* brush
) {
    if (!factory || !dc || !brush) return;
    const float h = size;
    const float w = size * 0.86f;
    const float ox = cx + size * 0.08f; // optical centering for right-pointing triangle
    const D2D1_POINT_2F p0 = D2D1::Point2F(ox - w * 0.5f, cy - h * 0.5f);
    const D2D1_POINT_2F p1 = D2D1::Point2F(ox + w * 0.5f, cy);
    const D2D1_POINT_2F p2 = D2D1::Point2F(ox - w * 0.5f, cy + h * 0.5f);

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        // Slightly rounded corners via quadratic join
        const D2D1_POINT_2F pts[3] = { p0, p1, p2 };
        const float r = std::max(0.9f, size * 0.14f);
        auto norm = [](D2D1_POINT_2F a, D2D1_POINT_2F b) {
            const float dx = b.x - a.x, dy = b.y - a.y;
            const float l = std::max(std::sqrt(dx * dx + dy * dy), 1e-4f);
            return D2D1::Point2F(dx / l, dy / l);
        };
        for (int i = 0; i < 3; ++i) {
            const D2D1_POINT_2F prev = pts[(i + 2) % 3];
            const D2D1_POINT_2F curr = pts[i];
            const D2D1_POINT_2F next = pts[(i + 1) % 3];
            const D2D1_POINT_2F u1 = norm(curr, prev);
            const D2D1_POINT_2F u2 = norm(curr, next);
            const D2D1_POINT_2F a = D2D1::Point2F(curr.x + u1.x * r, curr.y + u1.y * r);
            const D2D1_POINT_2F b = D2D1::Point2F(curr.x + u2.x * r, curr.y + u2.y * r);
            if (i == 0) sink->BeginFigure(a, D2D1_FIGURE_BEGIN_FILLED);
            else sink->AddLine(a);
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(curr, b));
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(sink->Close())) {
            dc->FillGeometry(geo.Get(), brush);
        }
    }
}

void DrawSmallPauseGlyph(
    ID2D1DeviceContext* dc,
    float cx,
    float cy,
    float h,
    ID2D1Brush* brush
) {
    if (!dc || !brush) return;
    const float barW = h * 0.27f;
    const float gap = h * 0.26f;
    const float r = barW * 0.42f;
    const float y0 = cy - h * 0.5f;
    const float y1 = cy + h * 0.5f;
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - gap * 0.5f - barW, y0, cx - gap * 0.5f, y1), r, r), brush);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + gap * 0.5f, y0, cx + gap * 0.5f + barW, y1), r, r), brush);
}

void DrawCloseCrossGlyph(
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    float halfSpan,
    float strokeW,
    ID2D1Brush* brush
) {
    if (!dc || !brush) return;
    dc->DrawLine(D2D1::Point2F(cx - halfSpan, cy - halfSpan), D2D1::Point2F(cx + halfSpan, cy + halfSpan), brush, strokeW, roundCap);
    dc->DrawLine(D2D1::Point2F(cx + halfSpan, cy - halfSpan), D2D1::Point2F(cx - halfSpan, cy + halfSpan), brush, strokeW, roundCap);
}

void DrawRestartArrowGlyph(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    float r,
    float strokeW,
    ID2D1Brush* brush
) {
    if (!factory || !dc || !brush) return;
    constexpr float kDeg = 3.14159265f / 180.0f;
    // Balanced SF Symbols arrow.clockwise: open loop from ~3:00 around 6/9 up into 12:00,
    // with a compact, optically centered chevron arrowhead leaving generous inner breathing room.
    const float acy = cy + r * 0.10f;
    const float a0 = -86.0f * kDeg;
    const float a1 = -2.0f * kDeg;
    const D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(a0) * r, acy + std::sin(a0) * r);
    const D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(a1) * r, acy + std::sin(a1) * r);
    const D2D1_POINT_2F apex = D2D1::Point2F(p0.x + r * 0.14f, p0.y);

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        sink->BeginFigure(apex, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(p0);
        sink->AddArc(D2D1::ArcSegment(
            p1, D2D1::SizeF(r, r), 0.0f,
            D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sink->Close())) {
            dc->DrawGeometry(geo.Get(), brush, strokeW, roundCap);
        }
    }

    const float headW = r * 0.34f;
    const float headH = r * 0.33f;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> headGeo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> hSink;
    if (SUCCEEDED(factory->CreatePathGeometry(&headGeo)) && SUCCEEDED(headGeo->Open(&hSink))) {
        hSink->BeginFigure(D2D1::Point2F(apex.x - headW, apex.y - headH), D2D1_FIGURE_BEGIN_HOLLOW);
        hSink->AddLine(apex);
        hSink->AddLine(D2D1::Point2F(apex.x - headW, apex.y + headH));
        hSink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(hSink->Close())) {
            dc->DrawGeometry(headGeo.Get(), brush, strokeW, roundCap);
        }
    }
}

float SmoothstepF(float e0, float e1, float v);
Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> CreateVignetteBrush(
    ID2D1DeviceContext* dc,
    float top,
    float bottom,
    float topFadeAlpha,
    float bottomFadeAlpha
);

void DrawRightTimerModule(
    Renderer& renderer,
    const D2D1_RECT_F& rect,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits
) {
    if (alpha <= 0.01f || (rect.right - rect.left) < 120.0f) {
        return;
    }
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();
    if (!dc || !factory || !dwrite) {
        return;
    }

    const float tL = rect.left;
    const float tR = rect.right;
    const float tT = rect.top;
    const float tB = rect.bottom;
    const float w = tR - tL;

    // Skip intermediate offscreen layer allocation during steady full-opacity state
    const bool pushedModLayer = (alpha < 0.995f);
    if (pushedModLayer) {
        D2D1_LAYER_PARAMETERS1 modLp = D2D1::LayerParameters1(
            D2D1::RectF(tL - 4.0f, tT - 4.0f, tR + 4.0f, tB + 4.0f),
            nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(), alpha, nullptr, D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(modLp, nullptr);
    }

    const bool allowHits = (alpha > 0.45f);
    const float btnCy = tB - 13.5f;
    constexpr float kBtnR = 16.8f;
    const float cancelCx = tL + 28.0f;
    const float startCx = tR - 28.0f;

    if (state.timerState == TimerState::Idle || state.timerState == TimerState::Finished) {
        // ---- Setup mode: Image 1 3-column infinite cylindrical wheel picker ----
        const float wheelTop = tT;
        const float wheelBot = tB - kTimerWheelBottomInset;
        const float wheelCy = 0.5f * (wheelTop + wheelBot);
        const float wheelH = std::max(40.0f, wheelBot - wheelTop);
        const D2D1_RECT_F wheelClip = D2D1::RectF(tL, wheelTop, tR, wheelBot);

        // Shared iOS rounded horizontal selection highlight pill across all 3 columns
        constexpr float kPillH = 23.5f;
        const D2D1_RECT_F pillRc = D2D1::RectF(tL, wheelCy - kPillH * 0.5f, tR, wheelCy + kPillH * 0.5f);
        dc->FillRoundedRectangle(
            D2D1::RoundedRect(pillRc, kPillH * 0.5f, kPillH * 0.5f),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.125f)).Get()
        );

        struct ColSpec {
            int maxVal;
            const wchar_t* unit;
            HitId hit;
            float left;
            float right;
            float digitRight;
            float unitLeft;
        };
        const float c0W = w * kTimerCol0Frac;
        const float c1W = w * kTimerCol1Frac;
        const float c2W = w - c0W - c1W;
        const ColSpec cols[3] = {
            { 24, L"小时", HitId::TimerWheelHour, tL,             tL + c0W,       tL + c0W * 0.47f,             tL + c0W * 0.47f + 2.0f },
            { 60, L"分钟", HitId::TimerWheelMin,  tL + c0W,       tL + c0W + c1W, tL + c0W + c1W * 0.49f,       tL + c0W + c1W * 0.49f + 2.0f },
            { 60, L"秒",   HitId::TimerWheelSec,  tL + c0W + c1W, tR,             tL + c0W + c1W + c2W * 0.56f, tL + c0W + c1W + c2W * 0.56f + 2.0f }
        };

        auto mask = CreateVignetteBrush(dc, wheelTop, wheelBot, 0.85f, 0.85f);
        if (mask) {
            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                wheelClip, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(), 1.0f, mask.Get(), D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);
        } else {
            dc->PushAxisAlignedClip(wheelClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        }

        IDWriteTextFormat* numFmt = renderer.GetWidgetTextFormat(fonts.displayFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.5f);
        IDWriteTextFormat* unitFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.6f);
        if (numFmt) {
            numFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            numFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            numFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        if (unitFmt) {
            unitFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            unitFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            unitFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }

        for (int c = 0; c < 3; ++c) {
            const auto& cs = cols[c];
            if (allowHits) {
                outHits.push_back(HitTarget{ cs.hit, D2D1::RectF(cs.left, wheelTop, cs.right, wheelBot), false, c });
            }

            const float pos = state.timerWheelPos[c];
            const int baseIdx = static_cast<int>(std::floor(pos));
            const float frac = pos - static_cast<float>(baseIdx);

            // 3D cylindrical drum projection across visible neighbor rows
            for (int off = -2; off <= 3; ++off) {
                const float d = static_cast<float>(off) - frac; // signed distance in rows from center
                if (std::fabs(d) > 2.65f) continue;

                const float theta = d * 0.48f;
                const float cosT = std::cos(theta);
                const float rowY = wheelCy + std::sin(theta) * (wheelH * 0.56f);
                const float scaleY = std::max(0.25f, cosT);
                const float scaleX = 0.88f + 0.12f * cosT;
                const float distAbs = std::fabs(d);
                const float rowAlpha = std::pow(std::clamp(std::cos(theta * 1.05f), 0.0f, 1.0f), 1.55f) *
                                       ((distAbs < 0.45f) ? 0.98f : (0.72f - 0.14f * std::min(distAbs, 2.0f)));
                if (rowAlpha <= 0.02f || !numFmt) continue;

                const int dispVal = PositiveModInt(baseIdx + off, cs.maxVal);
                wchar_t vBuf[8]{};
                _snwprintf_s(vBuf, _TRUNCATE, L"%d", dispVal);

                D2D1_MATRIX_3X2_F prev{};
                dc->GetTransform(&prev);
                const float anchorX = cs.digitRight;
                dc->SetTransform(
                    D2D1::Matrix3x2F::Scale(scaleX, scaleY, D2D1::Point2F(anchorX, rowY)) * prev
                );
                DrawTextWithTypography(
                    dc, dwrite, vBuf, numFmt, fonts.tabularFigures.Get(),
                    D2D1::RectF(cs.left, rowY - 11.0f, cs.digitRight, rowY + 11.0f),
                    renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, rowAlpha)).Get()
                );
                dc->SetTransform(prev);
            }

            // Stationary unit label ("小时" / "分钟" / "秒") inside the center pill band
            if (unitFmt) {
                dc->DrawTextW(
                    cs.unit, static_cast<UINT32>(wcslen(cs.unit)), unitFmt,
                    D2D1::RectF(cs.unitLeft, wheelCy - 11.0f, cs.right, wheelCy + 11.0f),
                    renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f)).Get(),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
            }
        }

        if (numFmt) {
            numFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            numFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
        if (unitFmt) {
            unitFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }

        if (mask) dc->PopLayer();
        else dc->PopAxisAlignedClip();

        // Bottom circular buttons (exact Image 1: muted charcoal '×', dark emerald green '▶')
        const bool canStart = (state.timerSetupTotalMs > 0);
        const bool cancelHov = (state.hoveredHit == HitId::TimerCancel);
        const bool cancelPress = (state.pressedHit == HitId::TimerCancel);
        const bool startHov = (state.hoveredHit == HitId::TimerStartPause);
        const bool startPress = (state.pressedHit == HitId::TimerStartPause);

        {
            const float s = cancelPress ? 0.90f : (cancelHov ? 1.06f : 1.0f);
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(cancelCx, btnCy)) * prev);
            const bool isZero = (state.timerSetupTotalMs == 0);
            dc->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(cancelCx, btnCy), kBtnR, kBtnR),
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, isZero ? 0.08f : (cancelHov ? 0.20f : 0.14f))).Get()
            );
            DrawCloseCrossGlyph(
                dc, roundCap, cancelCx, btnCy, 5.2f, 1.85f,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, isZero ? 0.30f : 0.72f)).Get()
            );
            dc->SetTransform(prev);
            if (allowHits && !isZero) {
                outHits.push_back(HitTarget{
                    HitId::TimerCancel,
                    D2D1::RectF(cancelCx - kBtnR - 2.0f, btnCy - kBtnR - 2.0f, cancelCx + kBtnR + 2.0f, btnCy + kBtnR + 2.0f),
                    true, -1
                });
            }
        }
        {
            const float s = (startPress && canStart) ? 0.90f : ((startHov && canStart) ? 1.06f : 1.0f);
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(startCx, btnCy)) * prev);
            dc->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(startCx, btnCy), kBtnR, kBtnR),
                renderer.Brush(D2D1::ColorF(kIosGreen.r, kIosGreen.g, kIosGreen.b, canStart ? (startHov ? 0.30f : 0.22f) : 0.10f)).Get()
            );
            DrawSmallRoundedPlayGlyph(
                factory, dc, startCx, btnCy, 13.5f,
                renderer.Brush(D2D1::ColorF(kIosGreen.r, kIosGreen.g, kIosGreen.b, canStart ? 0.98f : 0.35f)).Get()
            );
            dc->SetTransform(prev);
            if (allowHits && canStart) {
                outHits.push_back(HitTarget{
                    HitId::TimerStartPause,
                    D2D1::RectF(startCx - kBtnR - 2.0f, btnCy - kBtnR - 2.0f, startCx + kBtnR + 2.0f, btnCy + kBtnR + 2.0f),
                    true, -1
                });
            }
        }
    } else {
        // ---- Active countdown mode (Running / Paused) ----
        const bool isPaused = (state.timerState == TimerState::Paused);
        const float dispCy = tT + 37.0f;
        const float ringCx = tL + 30.0f;
        constexpr float kBigRingR = 20.5f;
        DrawIosTimerRing(renderer, ringCx, dispCy, kBigRingR, 4.1f, state.timerRemainingFrac, isPaused, 1.0f);

        const std::wstring cdStr = FormatCountdown(state.timerRemainingMs);
        const float cdFontSize = (cdStr.size() > 5) ? 18.5f : 25.0f;
        if (IDWriteTextFormat* cdFmt = renderer.GetWidgetTextFormat(fonts.displayFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, cdFontSize)) {
            cdFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            cdFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            cdFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DrawTextWithTypography(
                dc, dwrite, cdStr, cdFmt, fonts.tabularFigures.Get(),
                D2D1::RectF(ringCx + kBigRingR + 7.5f, dispCy - 19.0f, tR - 4.0f, dispCy + 19.0f),
                renderer.Brush(isPaused
                    ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.62f)
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f)).Get()
            );
            cdFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            cdFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }

        // Bottom controls: Cancel '×' & Pause (amber) / Resume (green)
        const bool cancelHov = (state.hoveredHit == HitId::TimerCancel);
        const bool cancelPress = (state.pressedHit == HitId::TimerCancel);
        const bool toggleHov = (state.hoveredHit == HitId::TimerStartPause);
        const bool togglePress = (state.pressedHit == HitId::TimerStartPause);

        {
            const float s = cancelPress ? 0.90f : (cancelHov ? 1.06f : 1.0f);
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(cancelCx, btnCy)) * prev);
            dc->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(cancelCx, btnCy), kBtnR, kBtnR),
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, cancelHov ? 0.24f : 0.16f)).Get()
            );
            DrawCloseCrossGlyph(dc, roundCap, cancelCx, btnCy, 5.2f, 1.85f, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f)).Get());
            dc->SetTransform(prev);
            if (allowHits) {
                outHits.push_back(HitTarget{
                    HitId::TimerCancel,
                    D2D1::RectF(cancelCx - kBtnR - 2.0f, btnCy - kBtnR - 2.0f, cancelCx + kBtnR + 2.0f, btnCy + kBtnR + 2.0f),
                    true, -1
                });
            }
        }
        {
            const float s = togglePress ? 0.90f : (toggleHov ? 1.06f : 1.0f);
            const D2D1_COLOR_F accent = isPaused ? kIosGreen : kIosAmber;
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(startCx, btnCy)) * prev);
            dc->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(startCx, btnCy), kBtnR, kBtnR),
                renderer.Brush(D2D1::ColorF(accent.r, accent.g, accent.b, toggleHov ? 0.30f : 0.22f)).Get()
            );
            if (isPaused) {
                DrawSmallRoundedPlayGlyph(factory, dc, startCx, btnCy, 13.5f, renderer.Brush(accent).Get());
            } else {
                DrawSmallPauseGlyph(dc, startCx, btnCy, 13.2f, renderer.Brush(accent).Get());
            }
            dc->SetTransform(prev);
            if (allowHits) {
                outHits.push_back(HitTarget{
                    HitId::TimerStartPause,
                    D2D1::RectF(startCx - kBtnR - 2.0f, btnCy - kBtnR - 2.0f, startCx + kBtnR + 2.0f, btnCy + kBtnR + 2.0f),
                    true, -1
                });
            }
        }
    }

    if (pushedModLayer) {
        dc->PopLayer();
    }
}

float SmoothstepF(float e0, float e1, float v) {
    const float u = std::clamp((v - e0) / std::max(e1 - e0, 1e-4f), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> CreateVignetteBrush(
    ID2D1DeviceContext* dc,
    float top,
    float bottom,
    float topFadeAlpha,
    float bottomFadeAlpha
) {
    const float span = std::max(bottom - top, 1.0f);
    const float f = std::clamp(9.0f / span, 0.04f, 0.16f);
    D2D1_GRADIENT_STOP stops[4] = {
        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f - std::clamp(topFadeAlpha, 0.0f, 1.0f)) },
        { f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) },
        { 1.0f - f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) },
        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f - std::clamp(bottomFadeAlpha, 0.0f, 1.0f)) }
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(dc->CreateGradientStopCollection(stops, 4, &coll))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> br;
    dc->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, top), D2D1::Point2F(0.0f, bottom)),
        coll.Get(), &br
    );
    return br;
}

void DrawExclamationBadge(
    Renderer& renderer,
    float cx,
    float cy,
    float r
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    if (!dc || !factory) return;

    D2D1_GRADIENT_STOP stops[3] = {
        { 0.0f,  D2D1::ColorF(255.0f / 255.0f, 84.0f / 255.0f, 72.0f / 255.0f, 1.0f) },
        { 0.55f, kIosRed },
        { 1.0f,  D2D1::ColorF(235.0f / 255.0f, 50.0f / 255.0f, 40.0f / 255.0f, 1.0f) }
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> gradBr;
    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 3, &coll)) &&
        SUCCEEDED(dc->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, cy - r), D2D1::Point2F(cx, cy + r)),
            coll.Get(), &gradBr))) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), gradBr.Get());
    } else {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), renderer.Brush(kIosRed).Get());
    }

    auto whiteBr = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f));
    constexpr float kTopY = -5.1f;
    constexpr float kTopR = 2.45f;
    constexpr float kBotY = 0.7f;
    constexpr float kBotR = 1.45f;

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> stem;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&stem)) && SUCCEEDED(stem->Open(&sink))) {
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        sink->BeginFigure(D2D1::Point2F(cx - kTopR, cy + kTopY), D2D1_FIGURE_BEGIN_FILLED);
        D2D1_ARC_SEGMENT topArc{};
        topArc.point = D2D1::Point2F(cx + kTopR, cy + kTopY);
        topArc.size = D2D1::SizeF(kTopR, kTopR);
        topArc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
        topArc.arcSize = D2D1_ARC_SIZE_SMALL;
        sink->AddArc(topArc);
        sink->AddLine(D2D1::Point2F(cx + kBotR, cy + kBotY));
        D2D1_ARC_SEGMENT botArc{};
        botArc.point = D2D1::Point2F(cx - kBotR, cy + kBotY);
        botArc.size = D2D1::SizeF(kBotR, kBotR);
        botArc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
        botArc.arcSize = D2D1_ARC_SIZE_SMALL;
        sink->AddArc(botArc);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(sink->Close())) {
            dc->FillGeometry(stem.Get(), whiteBr.Get());
        }
    }

    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 5.85f), 2.15f, 2.15f), whiteBr.Get());
}

void DrawIosInfoIcon(
    Renderer& renderer,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    bool active,
    bool hovered,
    bool rowHovered
) {
    auto* dc = renderer.DC();
    if (!dc) return;

    constexpr float r = 6.2f;
    if (active) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), renderer.Brush(kIosRed).Get());
        auto whiteBr = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 2.65f), 0.95f, 0.95f), whiteBr.Get());
        dc->DrawLine(D2D1::Point2F(cx, cy - 0.5f), D2D1::Point2F(cx, cy + 3.05f), whiteBr.Get(), 1.45f, roundCap);
    } else {
        const D2D1_COLOR_F col = hovered
            ? D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.92f)
            : (rowHovered
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.58f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.26f));
        auto br = renderer.Brush(col);
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), br.Get(), 1.25f);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 2.6f), 0.85f, 0.85f), br.Get());
        dc->DrawLine(D2D1::Point2F(cx, cy - 0.45f), D2D1::Point2F(cx, cy + 2.9f), br.Get(), 1.30f, roundCap);
    }
}

void DrawChevron(
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    int dir,
    ID2D1Brush* brush
) {
    if (!dc || !brush) return;
    const float dx = (dir < 0) ? -2.2f : 2.2f;
    dc->DrawLine(D2D1::Point2F(cx - dx, cy - 3.6f), D2D1::Point2F(cx + dx, cy), brush, 1.45f, roundCap);
    dc->DrawLine(D2D1::Point2F(cx + dx, cy), D2D1::Point2F(cx - dx, cy + 3.6f), brush, 1.45f, roundCap);
}

float MeasureSingleLineWidth(IDWriteFactory* dwrite, IDWriteTextFormat* fmt, const std::wstring& text) {
    if (!dwrite || !fmt || text.empty()) {
        return 0.0f;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), fmt, 2048.0f, 32.0f, &layout)) || !layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS tm{};
    return SUCCEEDED(layout->GetMetrics(&tm)) ? tm.widthIncludingTrailingWhitespace : 0.0f;
}

Microsoft::WRL::ComPtr<ID2D1StrokeStyle> CreateDashedCircleStroke(ID2D1Factory1* factory) {
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> style;
    if (!factory) {
        return style;
    }
    const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND,
        10.0f,
        D2D1_DASH_STYLE_CUSTOM,
        0.0f
    );
    const float dashes[] = { 1.45f, 1.85f };
    factory->CreateStrokeStyle(props, dashes, 2, &style);
    return style;
}

} // namespace

float ComputeRemindersMaxScrollY(size_t activeItemCount, float viewportH) {
    const size_t totalRows = activeItemCount + 1;
    const float totalH = 2.0f * kPadY +
                         static_cast<float>(totalRows) * kRowH +
                         static_cast<float>(totalRows - 1) * kRowGap;
    return std::max(0.0f, totalH - std::max(1.0f, viewportH));
}

void DrawRemindersPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits,
    D2D1_POINT_2F* outCaretDip
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();
    if (!dc || !factory || !dwrite) {
        return;
    }

    const float x = contentRect.left;
    const float totalH = contentRect.bottom - contentRect.top;
    const float y = contentRect.top + std::max(0.0f, (totalH - kBlockH) * 0.5f);

    // Left-anchored iOS medium widget module [x+4 .. x+292]; inspector blooms right into [x+302 .. right-2]
    DrawExclamationBadge(renderer, x + 20.5f, y + 20.5f, 14.5f);

    const std::wstring countStr = std::to_wstring(std::max(0, state.activeReminderCount));
    if (IDWriteTextFormat* countFmt = renderer.GetWidgetTextFormat(fonts.displayFamily, DWRITE_FONT_WEIGHT_BOLD, 28.0f)) {
        countFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        countFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_FAR);
        DrawTextWithTypography(
            dc, dwrite, countStr, countFmt, fonts.tabularFigures.Get(),
            D2D1::RectF(x + 5.0f, y + 52.0f, x + 86.0f, y + 89.0f),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f)).Get()
        );
        countFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    if (IDWriteTextFormat* labelFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_BOLD, 15.5f)) {
        labelFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        labelFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        dc->DrawTextW(
            L"提醒事项", 4, labelFmt,
            D2D1::RectF(x + 5.0f, y + 92.0f, x + 88.0f, y + 115.0f),
            renderer.Brush(kIosRed).Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP
        );
    }

    const float listLeft = x + 94.0f;
    const float listRight = std::min(contentRect.right - 4.0f, x + 292.0f);
    const float listTop = y + 2.0f;
    const float listBot = y + 114.0f;
    const float listH = std::max(1.0f, listBot - listTop);
    const D2D1_RECT_F listClipRc = D2D1::RectF(listLeft, listTop, listRight, listBot);

    const size_t activeCount = state.activeReminders ? state.activeReminders->size() : 0;
    const float maxScrollY = ComputeRemindersMaxScrollY(activeCount, listH);
    const float scrollY = std::clamp(state.remindersScrollY, 0.0f, maxScrollY);

    const float topFade = (maxScrollY > 0.5f) ? std::clamp(scrollY / 10.0f, 0.0f, 1.0f) : 0.0f;
    const float botFade = (maxScrollY > 0.5f) ? std::clamp((maxScrollY - scrollY) / 10.0f, 0.0f, 1.0f) : 0.0f;
    auto mask = CreateVignetteBrush(dc, listTop, listBot, topFade, botFade);
    if (mask) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            listClipRc, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(), 1.0f, mask.Get(), D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
    } else {
        dc->PushAxisAlignedClip(listClipRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }

    IDWriteTextFormat* rowFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 12.4f);
    IDWriteTextFormat* tagFmt = renderer.GetWidgetTextFormat(fonts.displayFamily, DWRITE_FONT_WEIGHT_MEDIUM, 9.8f);
    const float checkCx = listLeft + 10.0f;
    const float textLeft = listLeft + 27.0f;
    constexpr float kRingR = 7.3f;
    constexpr float kRingStroke = 2.15f;

    const ReminderItem* inspectedItem = nullptr;
    int inspectedIdx = -1;
    float inspectedAnchorY = y + kBlockH * 0.5f;

    for (size_t i = 0; i < activeCount; ++i) {
        const auto& item = (*state.activeReminders)[i];
        const float rowTop = listTop + kPadY + static_cast<float>(i) * (kRowH + kRowGap) - scrollY;
        const float rowBot = rowTop + kRowH;
        const float rowCy = 0.5f * (rowTop + rowBot);

        const bool isInspected = (state.infoReminderId != 0 && item.id == state.infoReminderId);
        if (isInspected) {
            inspectedItem = &item;
            inspectedIdx = static_cast<int>(i);
            inspectedAnchorY = std::clamp(rowCy, listTop + 12.0f, listBot - 12.0f);
        }

        if (rowBot < listTop - 2.0f || rowTop > listBot + 2.0f) {
            continue;
        }

        const bool checkHovered = (state.hoveredHit == HitId::ReminderCheck && state.hoveredReminderIndex == static_cast<int>(i));
        const bool infoHovered = (state.hoveredHit == HitId::ReminderInfo && state.hoveredReminderIndex == static_cast<int>(i));
        const bool rowHovered = checkHovered || infoHovered;

        if (item.completing) {
            const float elapsed = (state.frameTickMs >= item.completeStartMs)
                ? static_cast<float>(state.frameTickMs - item.completeStartMs)
                : 0.0f;
            const float p = std::clamp(elapsed / 220.0f, 0.0f, 1.0f);
            const float ease = p * p * (3.0f - 2.0f * p);
            dc->DrawEllipse(
                D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), kRingR, kRingR),
                renderer.Brush(kIosRed).Get(), kRingStroke
            );
            const float dotR = 4.45f * ease;
            if (dotR > 0.1f) {
                dc->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), dotR, dotR),
                    renderer.Brush(kIosRed).Get()
                );
            }
        } else {
            if (checkHovered) {
                dc->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), kRingR, kRingR),
                    renderer.Brush(D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.12f)).Get()
                );
            }
            const D2D1_COLOR_F ringCol = checkHovered
                ? D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.88f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f);
            dc->DrawEllipse(
                D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), kRingR, kRingR),
                renderer.Brush(ringCol).Get(), kRingStroke
            );
        }

        const float infoCx = listRight - 10.0f;
        float textRight = listRight - 22.0f;
        std::wstring shortDate;
        if (!item.completing && !item.dueDate.empty()) {
            shortDate = ReminderService::FormatShortDateLabel(item.dueDate);
            if (!shortDate.empty() && tagFmt) {
                const float tagW = MeasureSingleLineWidth(dwrite, tagFmt, shortDate);
                textRight = infoCx - 11.0f - tagW - 4.0f;
                tagFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                tagFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                DrawTextWithTypography(
                    dc, dwrite, shortDate, tagFmt, fonts.tabularFigures.Get(),
                    D2D1::RectF(infoCx - 11.0f - tagW - 2.0f, rowTop, infoCx - 10.0f, rowBot),
                    renderer.Brush(D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.82f)).Get()
                );
                tagFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                tagFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
        }

        if (rowFmt && textRight > textLeft + 8.0f) {
            rowFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            rowFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            rowFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

            DWRITE_TRIMMING trim{};
            trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
            dwrite->CreateEllipsisTrimmingSign(rowFmt, &ellipsis);
            rowFmt->SetTrimming(&trim, ellipsis.Get());

            const D2D1_RECT_F textRc = D2D1::RectF(textLeft, rowTop, textRight, rowBot);
            const float txtAlpha = item.completing ? 0.42f : 0.94f;
            dc->DrawTextW(
                item.title.c_str(), static_cast<UINT32>(item.title.size()),
                rowFmt, textRc,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, txtAlpha)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP
            );

            if (item.completing) {
                const float maxLineW = textRight - textLeft;
                const float drawnW = std::min(maxLineW, MeasureSingleLineWidth(dwrite, rowFmt, item.title));
                if (drawnW > 1.0f) {
                    dc->DrawLine(
                        D2D1::Point2F(textLeft, rowCy),
                        D2D1::Point2F(textLeft + drawnW, rowCy),
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.48f)).Get(),
                        1.15f, roundCap
                    );
                }
            }

            DWRITE_TRIMMING noTrim{};
            noTrim.granularity = DWRITE_TRIMMING_GRANULARITY_NONE;
            rowFmt->SetTrimming(&noTrim, nullptr);
            rowFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }

        if (!item.completing) {
            DrawIosInfoIcon(renderer, roundCap, infoCx, rowCy, isInspected && state.reminderInfoMix > 0.1f, infoHovered, rowHovered);
        }

        if (rowCy >= listTop + 2.0f && rowCy <= listBot - 2.0f) {
            constexpr float kCheckHitR = 11.0f;
            outHits.push_back(HitTarget{
                HitId::ReminderCheck,
                D2D1::RectF(checkCx - kCheckHitR, rowCy - kCheckHitR, checkCx + kCheckHitR, rowCy + kCheckHitR),
                true,
                static_cast<int>(i)
            });
            if (!item.completing) {
                constexpr float kInfoHitR = 10.5f;
                outHits.push_back(HitTarget{
                    HitId::ReminderInfo,
                    D2D1::RectF(infoCx - kInfoHitR, rowCy - kInfoHitR, infoCx + kInfoHitR, rowCy + kInfoHitR),
                    true,
                    static_cast<int>(i)
                });
            }
        }
    }

    // Bottom "Create New Reminder" row with thickened iOS hollow dashed circle + higher-contrast input bubble
    {
        const float rowTop = listTop + kPadY + static_cast<float>(activeCount) * (kRowH + kRowGap) - scrollY;
        const float rowBot = rowTop + kRowH;
        if (rowBot >= listTop - 2.0f && rowTop <= listBot + 2.0f) {
            const float rowCy = 0.5f * (rowTop + rowBot);
            const bool newHovered = (state.hoveredHit == HitId::ReminderNewRow);

            if (state.editingReminder) {
                const D2D1_ROUNDED_RECT bubble = D2D1::RoundedRect(
                    D2D1::RectF(listLeft + 0.5f, rowTop + 1.0f, listRight - 0.5f, rowBot - 1.0f),
                    6.5f, 6.5f
                );
                dc->FillRoundedRectangle(bubble, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.105f)).Get());
                dc->DrawRoundedRectangle(bubble, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f)).Get(), 0.85f);
            }

            const D2D1_COLOR_F dashCol = state.editingReminder
                ? D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.98f)
                : (newHovered
                    ? D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.85f)
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f));
            auto dashedStroke = CreateDashedCircleStroke(factory);
            dc->DrawEllipse(
                D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), kRingR, kRingR),
                renderer.Brush(dashCol).Get(), 1.95f, dashedStroke.Get()
            );

            const float inputRight = listRight - 7.0f;
            const float inputW = std::max(10.0f, inputRight - textLeft);

            if (rowFmt) {
                rowFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                rowFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                rowFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

                if (!state.editingReminder) {
                    const float phAlpha = newHovered ? 0.58f : 0.36f;
                    dc->DrawTextW(
                        L"新建提醒事项", 6, rowFmt,
                        D2D1::RectF(textLeft, rowTop, inputRight, rowBot),
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, phAlpha)).Get(),
                        D2D1_DRAW_TEXT_OPTIONS_CLIP
                    );
                } else {
                    const float baseW = MeasureSingleLineWidth(dwrite, rowFmt, state.reminderEditText);
                    const float compW = MeasureSingleLineWidth(dwrite, rowFmt, state.reminderImeComp);
                    const float totalTextW = baseW + compW;
                    const float scrollX = std::max(0.0f, totalTextW - (inputW - 2.0f));
                    const float drawX = textLeft - scrollX;

                    dc->PushAxisAlignedClip(D2D1::RectF(textLeft, rowTop, inputRight + 2.0f, rowBot), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

                    if (!state.reminderEditText.empty()) {
                        dc->DrawTextW(
                            state.reminderEditText.c_str(), static_cast<UINT32>(state.reminderEditText.size()),
                            rowFmt, D2D1::RectF(drawX, rowTop, drawX + baseW + 8.0f, rowBot),
                            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f)).Get(),
                            D2D1_DRAW_TEXT_OPTIONS_NONE
                        );
                    }
                    if (!state.reminderImeComp.empty()) {
                        const float compX = drawX + baseW;
                        dc->DrawTextW(
                            state.reminderImeComp.c_str(), static_cast<UINT32>(state.reminderImeComp.size()),
                            rowFmt, D2D1::RectF(compX, rowTop, compX + compW + 8.0f, rowBot),
                            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.85f)).Get(),
                            D2D1_DRAW_TEXT_OPTIONS_NONE
                        );
                        dc->DrawLine(
                            D2D1::Point2F(compX, rowCy + 8.2f),
                            D2D1::Point2F(compX + compW, rowCy + 8.2f),
                            renderer.Brush(kIosRed).Get(), 1.2f
                        );
                    }

                    const float caretX = std::clamp(drawX + totalTextW + 0.5f, textLeft, inputRight);
                    if (state.caretVisible) {
                        dc->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(caretX, rowCy - 7.0f, caretX + 1.5f, rowCy + 7.0f), 0.75f, 0.75f),
                            renderer.Brush(kIosRed).Get()
                        );
                    }
                    if (outCaretDip) {
                        *outCaretDip = D2D1::Point2F(caretX, rowCy - 8.0f);
                    }

                    dc->PopAxisAlignedClip();
                }

                rowFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }

            const float hitTop = std::max(rowTop, listTop);
            const float hitBot = std::min(rowBot, listBot);
            if (hitBot - hitTop >= 8.0f) {
                outHits.push_back(HitTarget{
                    HitId::ReminderNewRow,
                    D2D1::RectF(listLeft, hitTop, listRight, hitBot),
                    false,
                    -1
                });
            }
        }
    }

    if (mask) {
        dc->PopLayer();
    } else {
        dc->PopAxisAlignedClip();
    }

    // Spring-animated in-place Info Inspector card (blooms smoothly to the right of the checklist)
    const float infoMix = std::clamp(state.reminderInfoMix, 0.0f, 1.0f);
    const float timerFade = 1.0f - SmoothstepF(0.0f, 0.45f, infoMix);
    if (timerFade > 0.01f && (contentRect.right - (listRight + 10.0f)) >= 120.0f) {
        dc->DrawLine(
            D2D1::Point2F(listRight + 5.0f, y + 6.0f),
            D2D1::Point2F(listRight + 5.0f, y + 110.0f),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f * timerFade)).Get(),
            0.85f
        );
        DrawRightTimerModule(
            renderer,
            D2D1::RectF(x + kTimerModuleLeftOffset, y + 2.0f, contentRect.right - 2.0f, y + 114.0f),
            state,
            timerFade,
            outHits
        );
    }

    if (inspectedItem && infoMix > 0.008f) {
        const float cardL = listRight + 10.0f;
        const float cardR = contentRect.right - 2.0f;
        const float cardT = y + 2.0f;
        const float cardB = y + 114.0f;
        if (cardR - cardL >= 100.0f) {
            const float t = SmoothstepF(0.0f, 1.0f, infoMix);
            const float cardScale = 0.82f + 0.18f * t;
            const float cardDx = -(1.0f - t) * 14.0f;

            D2D1_MATRIX_3X2_F savedCard{};
            dc->GetTransform(&savedCard);
            dc->SetTransform(
                D2D1::Matrix3x2F::Scale(cardScale, cardScale, D2D1::Point2F(cardL, inspectedAnchorY)) *
                D2D1::Matrix3x2F::Translation(cardDx, 0.0f) *
                savedCard
            );

            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                D2D1::RectF(cardL - 4.0f, cardT - 4.0f, cardR + 4.0f, cardB + 4.0f),
                nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(), t, nullptr, D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);

            const D2D1_ROUNDED_RECT cardRr = D2D1::RoundedRect(D2D1::RectF(cardL, cardT, cardR, cardB), 12.5f, 12.5f);
            dc->FillRoundedRectangle(cardRr, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.075f)).Get());
            dc->DrawRoundedRectangle(cardRr, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f)).Get(), 0.85f);

            const float padX = 9.0f;
            const float inL = cardL + padX;
            const float inR = cardR - padX;
            const bool allowHits = (infoMix > 0.35f);

            // Header: "日程日期" + optional "清除"
            if (IDWriteTextFormat* hdrFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.2f)) {
                hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                dc->DrawTextW(
                    L"日程日期", 4, hdrFmt,
                    D2D1::RectF(inL, cardT + 6.0f, inR - 30.0f, cardT + 22.0f),
                    renderer.Brush(kIosGray).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
                if (!inspectedItem->dueDate.empty()) {
                    const D2D1_RECT_F clrRc = D2D1::RectF(inR - 30.0f, cardT + 6.0f, inR, cardT + 22.0f);
                    const bool clrHov = (state.hoveredHit == HitId::ReminderDateClear);
                    hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    dc->DrawTextW(
                        L"清除", 2, hdrFmt, clrRc,
                        renderer.Brush(D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, clrHov ? 1.0f : 0.82f)).Get(),
                        D2D1_DRAW_TEXT_OPTIONS_CLIP
                    );
                    hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    if (allowHits) {
                        outHits.push_back(HitTarget{ HitId::ReminderDateClear, clrRc, false, inspectedIdx });
                    }
                }
                hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }

            // 3 Quick Date Chips: 今天 / 明天 / 后天
            const std::wstring isoToday = ReminderService::FormatIsoDateOffset(0);
            const std::wstring isoTomorrow = ReminderService::FormatIsoDateOffset(1);
            const std::wstring isoDayAfter = ReminderService::FormatIsoDateOffset(2);
            struct ChipDef {
                const wchar_t* label;
                HitId id;
                bool selected;
            };
            const ChipDef chips[3] = {
                { L"今天", HitId::ReminderDateToday,    inspectedItem->dueDate == isoToday },
                { L"明天", HitId::ReminderDateTomorrow, inspectedItem->dueDate == isoTomorrow },
                { L"后天", HitId::ReminderDateDayAfter, inspectedItem->dueDate == isoDayAfter }
            };
            constexpr float kChipGap = 4.0f;
            const float chipW = ((inR - inL) - 2.0f * kChipGap) / 3.0f;
            IDWriteTextFormat* chipFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.6f);
            for (int c = 0; c < 3; ++c) {
                const float cL = inL + static_cast<float>(c) * (chipW + kChipGap);
                const D2D1_RECT_F cRc = D2D1::RectF(cL, cardT + 26.0f, cL + chipW, cardT + 48.0f);
                const bool hov = (state.hoveredHit == chips[c].id);
                const D2D1_COLOR_F bg = chips[c].selected
                    ? kIosRed
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, hov ? 0.15f : 0.09f);
                dc->FillRoundedRectangle(D2D1::RoundedRect(cRc, 6.5f, 6.5f), renderer.Brush(bg).Get());
                if (chipFmt) {
                    chipFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    chipFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    dc->DrawTextW(
                        chips[c].label, static_cast<UINT32>(wcslen(chips[c].label)), chipFmt, cRc,
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, chips[c].selected ? 1.0f : 0.88f)).Get(),
                        D2D1_DRAW_TEXT_OPTIONS_CLIP
                    );
                    chipFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    chipFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                }
                if (allowHits) {
                    outHits.push_back(HitTarget{ chips[c].id, cRc, false, inspectedIdx });
                }
            }

            // Day Stepper: ‹ M月d日 周X ›
            const D2D1_RECT_F stepRc = D2D1::RectF(inL, cardT + 53.0f, inR, cardT + 77.0f);
            const float stepCy = 0.5f * (stepRc.top + stepRc.bottom);
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(stepRc, 7.0f, 7.0f),
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.07f)).Get()
            );
            const D2D1_RECT_F prevRc = D2D1::RectF(stepRc.left, stepRc.top, stepRc.left + 22.0f, stepRc.bottom);
            const D2D1_RECT_F nextRc = D2D1::RectF(stepRc.right - 22.0f, stepRc.top, stepRc.right, stepRc.bottom);
            const bool prevHov = (state.hoveredHit == HitId::ReminderDatePrev);
            const bool nextHov = (state.hoveredHit == HitId::ReminderDateNext);
            DrawChevron(dc, roundCap, 0.5f * (prevRc.left + prevRc.right), stepCy, -1,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, prevHov ? 0.98f : 0.62f)).Get());
            DrawChevron(dc, roundCap, 0.5f * (nextRc.left + nextRc.right), stepCy, 1,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, nextHov ? 0.98f : 0.62f)).Get());

            const std::wstring stepLabel = inspectedItem->dueDate.empty()
                ? L"未设日期"
                : ReminderService::FormatFriendlyDateLabel(inspectedItem->dueDate);
            if (IDWriteTextFormat* stFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 10.6f)) {
                stFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                stFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                dc->DrawTextW(
                    stepLabel.c_str(), static_cast<UINT32>(stepLabel.size()), stFmt,
                    D2D1::RectF(prevRc.right, stepRc.top, nextRc.left, stepRc.bottom),
                    renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, inspectedItem->dueDate.empty() ? 0.45f : 0.94f)).Get(),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
                stFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                stFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
            if (allowHits) {
                outHits.push_back(HitTarget{ HitId::ReminderDatePrev, prevRc, false, inspectedIdx });
                outHits.push_back(HitTarget{ HitId::ReminderDateNext, nextRc, false, inspectedIdx });
            }

            // Destructive Delete Pill
            const D2D1_RECT_F delRc = D2D1::RectF(inL, cardT + 83.0f, inR, cardT + 105.0f);
            const bool delHov = (state.hoveredHit == HitId::ReminderDelete);
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(delRc, 7.0f, 7.0f),
                renderer.Brush(D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, delHov ? 0.28f : 0.16f)).Get()
            );
            if (IDWriteTextFormat* delFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.2f)) {
                delFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                delFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                dc->DrawTextW(
                    L"删除提醒", 4, delFmt, delRc,
                    renderer.Brush(kIosRed).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
                delFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                delFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
            if (allowHits) {
                outHits.push_back(HitTarget{ HitId::ReminderDelete, delRc, false, inspectedIdx });
            }

            dc->PopLayer();
            dc->SetTransform(savedCard);
        }
    }
}

// 1:1 Image 3 dynamic iOS timer ring + rotating inner pill hand
void DrawIosTimerRing(
    Renderer& renderer,
    float cx,
    float cy,
    float radius,
    float strokeW,
    float remainingFraction,
    bool paused,
    float alpha
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();
    if (!dc || !factory || alpha <= 0.004f || radius <= 2.0f) {
        return;
    }

    const float frac = std::clamp(remainingFraction, 0.0f, 1.0f);
    const float dim = paused ? 0.62f : 1.0f;
    const D2D1_COLOR_F trackCol = D2D1::ColorF(kIosAmber.r, kIosAmber.g, kIosAmber.b, 0.28f * alpha * dim);
    const D2D1_COLOR_F activeCol = D2D1::ColorF(kIosAmber.r, kIosAmber.g, kIosAmber.b, 0.98f * alpha * dim);

    // Outer 360-deg dim amber track
    dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), renderer.Brush(trackCol).Get(), strokeW);

    // Bright clockwise remaining arc starting at 12 o'clock (-90 deg)
    constexpr float kDeg = 3.14159265f / 180.0f;
    const float sweepDeg = 360.0f * frac;
    auto activeBr = renderer.Brush(activeCol);
    if (sweepDeg >= 359.5f) {
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), activeBr.Get(), strokeW);
    } else if (sweepDeg > 0.5f) {
        const float a0 = -90.0f * kDeg;
        const float a1 = (-90.0f + sweepDeg) * kDeg;
        const D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(a0) * radius, cy + std::sin(a0) * radius);
        const D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(a1) * radius, cy + std::sin(a1) * radius);

        Microsoft::WRL::ComPtr<ID2D1PathGeometry> arcGeo;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&arcGeo)) && SUCCEEDED(arcGeo->Open(&sink))) {
            sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(
                p1, D2D1::SizeF(radius, radius), 0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE,
                (sweepDeg > 180.0f) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                dc->DrawGeometry(arcGeo.Get(), activeBr.Get(), strokeW, roundCap);
            }
        }
    }

    // Inner short rounded pill hand pointing toward current remaining progress angle
    const float endRad = (-90.0f + sweepDeg) * kDeg;
    const float cs = std::cos(endRad);
    const float sn = std::sin(endRad);
    const float innerR = radius * 0.23f;
    const float outerR = radius * 0.60f;
    dc->DrawLine(
        D2D1::Point2F(cx + cs * innerR, cy + sn * innerR),
        D2D1::Point2F(cx + cs * outerR, cy + sn * outerR),
        activeBr.Get(),
        std::max(1.4f, strokeW * 1.06f),
        roundCap
    );
}

// 1:1 Image 2 Dynamic Island timer-finished alert banner
void DrawTimerAlertBanner(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits
) {
    if (alpha <= 0.005f) {
        return;
    }
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    const auto& fonts = renderer.Fonts();
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();
    if (!dc || !factory) {
        return;
    }

    const float cy = 0.5f * (shapeRect.top + shapeRect.bottom);
    constexpr float kBtnR = 16.0f;
    constexpr float kGap = 6.5f;

    const float closeCx = shapeRect.right - 7.5f - kBtnR;
    const float restartCx = closeCx - (kBtnR * 2.0f) - kGap;

    // Left: crisp warm amber "计时器" label
    if (IDWriteTextFormat* lblFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 16.5f)) {
        lblFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        lblFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        dc->DrawTextW(
            L"计时器", 3, lblFmt,
            D2D1::RectF(shapeRect.left + 19.0f, shapeRect.top, restartCx - kBtnR - 10.0f, shapeRect.bottom),
            renderer.Brush(D2D1::ColorF(kIosAmber.r, kIosAmber.g, kIosAmber.b, 0.98f * alpha)).Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP
        );
        lblFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }

    // Right 1: Restart (dark amber-brown disc + clockwise amber arrow)
    {
        const bool hov = (state.hoveredHit == HitId::TimerAlertRestart);
        const bool press = (state.pressedHit == HitId::TimerAlertRestart);
        const float s = press ? 0.90f : (hov ? 1.06f : 1.0f);
        D2D1_MATRIX_3X2_F prev{};
        dc->GetTransform(&prev);
        dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(restartCx, cy)) * prev);
        dc->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(restartCx, cy), kBtnR, kBtnR),
            renderer.Brush(D2D1::ColorF(kIosAmber.r, kIosAmber.g, kIosAmber.b, (hov ? 0.36f : 0.25f) * alpha)).Get()
        );
        DrawRestartArrowGlyph(
            factory, dc, roundCap, restartCx, cy, 6.3f, 1.65f,
            renderer.Brush(D2D1::ColorF(kIosAmber.r, kIosAmber.g, kIosAmber.b, 0.98f * alpha)).Get()
        );
        dc->SetTransform(prev);
        outHits.push_back(HitTarget{
            HitId::TimerAlertRestart,
            D2D1::RectF(restartCx - kBtnR - 2.0f, cy - kBtnR - 2.0f, restartCx + kBtnR + 2.0f, cy + kBtnR + 2.0f),
            true, -1
        });
    }

    // Right 2: Dismiss (dark charcoal disc + white '×')
    {
        const bool hov = (state.hoveredHit == HitId::TimerAlertClose);
        const bool press = (state.pressedHit == HitId::TimerAlertClose);
        const float s = press ? 0.90f : (hov ? 1.06f : 1.0f);
        D2D1_MATRIX_3X2_F prev{};
        dc->GetTransform(&prev);
        dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(closeCx, cy)) * prev);
        dc->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(closeCx, cy), kBtnR, kBtnR),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (hov ? 0.26f : 0.17f) * alpha)).Get()
        );
        DrawCloseCrossGlyph(
            dc, roundCap, closeCx, cy, 5.2f, 1.95f,
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f * alpha)).Get()
        );
        dc->SetTransform(prev);
        outHits.push_back(HitTarget{
            HitId::TimerAlertClose,
            D2D1::RectF(closeCx - kBtnR - 2.0f, cy - kBtnR - 2.0f, closeCx + kBtnR + 2.0f, cy + kBtnR + 2.0f),
            true, -1
        });
    }
}

// Detached black Dynamic Island satellite orb with liquid metaball merge neck
void DrawTimerSatelliteOrb(
    Renderer& renderer,
    const NotchGeometryParams& shape,
    float rawOrbMix,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits
) {
    if (alpha <= 0.005f || rawOrbMix <= 0.01f) {
        return;
    }
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    if (!dc || !factory) {
        return;
    }

    const float mixC = std::clamp(rawOrbMix, 0.0f, 1.0f);
    const float orbBaseR = std::clamp(shape.height * 0.45f, 12.0f, 14.8f);
    const float orbR = orbBaseR * (0.86f + 0.14f * mixC) * (1.0f + 0.09f * state.timerOrbHover);
    const float orbCy = shape.height * 0.5f;
    const float mainRight = shape.centerX + shape.width * 0.5f;
    const float mergedCx = mainRight - orbBaseR + 2.0f;
    const float detachedCx = mainRight + shape.earRadius * 1.15f + 4.5f + orbBaseR;
    const float orbCx = mergedCx + (detachedCx - mergedCx) * rawOrbMix;

    auto blackBr = renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, alpha));

    // Smooth concave liquid bridge neck while emerging from or merging back into the main notch
    if (mixC > 0.03f && mixC < 0.78f && orbCx > mainRight - 2.0f) {
        const float pinch = 1.0f - SmoothstepF(0.32f, 0.78f, mixC);
        const float waistY = orbR * (0.34f + 0.52f * pinch);
        const float midX = 0.5f * (mainRight + orbCx);
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> bridge;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&bridge)) && SUCCEEDED(bridge->Open(&sink))) {
            sink->SetFillMode(D2D1_FILL_MODE_WINDING);
            sink->BeginFigure(D2D1::Point2F(mainRight - 4.0f, orbCy - orbR * 0.92f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                D2D1::Point2F(midX, orbCy - waistY),
                D2D1::Point2F(orbCx, orbCy - orbR * 0.96f)));
            sink->AddLine(D2D1::Point2F(orbCx, orbCy + orbR * 0.96f));
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                D2D1::Point2F(midX, orbCy + waistY),
                D2D1::Point2F(mainRight - 4.0f, orbCy + orbR * 0.92f)));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sink->Close())) {
                dc->FillGeometry(bridge.Get(), blackBr.Get());
            }
        }
    }

    // Pure black satellite circle
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(orbCx, orbCy), orbR, orbR), blackBr.Get());

    // Dynamic Image 3 amber timer ring + rotating hand centered inside the orb
    const float ringAlpha = alpha * SmoothstepF(0.16f, 0.72f, mixC);
    if (ringAlpha > 0.01f) {
        DrawIosTimerRing(
            renderer,
            orbCx, orbCy,
            orbR * 0.57f,
            std::max(1.8f, orbR * 0.15f),
            state.timerRemainingFrac,
            state.timerState == TimerState::Paused,
            ringAlpha
        );
    }

    if (mixC > 0.35f) {
        outHits.push_back(HitTarget{
            HitId::TimerOrb,
            D2D1::RectF(orbCx - orbR - 3.0f, orbCy - orbR - 3.0f, orbCx + orbR + 3.0f, orbCy + orbR + 3.0f),
            true, -1
        });
    }
}

} // namespace yland
