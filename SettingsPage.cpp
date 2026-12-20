#include "ui/Pages.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace yland {

namespace {

constexpr float kRowH = 33.0f;
constexpr float kRowGap = 6.5f;
constexpr float kRowStep = kRowH + kRowGap; // 39.5 DIP
constexpr float kPadY = 4.0f;
constexpr int kSettingsRowCount = 4;        // 4 rows x 2 columns = 8 settings (extensible)

float TotalSettingsContentHeight() {
    return 2.0f * kPadY + kSettingsRowCount * kRowH + (kSettingsRowCount - 1) * kRowGap;
}

void EmitClippedHit(
    std::vector<HitTarget>& outHits,
    HitId id,
    const D2D1_RECT_F& rect,
    const D2D1_RECT_F& clipBounds
) {
    const D2D1_RECT_F clipped = D2D1::RectF(
        std::max(rect.left, clipBounds.left),
        std::max(rect.top, clipBounds.top + 2.0f),
        std::min(rect.right, clipBounds.right),
        std::min(rect.bottom, clipBounds.bottom - 2.0f)
    );
    if (clipped.right - clipped.left >= 8.0f && clipped.bottom - clipped.top >= 8.0f) {
        outHits.push_back(HitTarget{ id, clipped, false });
    }
}

Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> CreateAdaptiveVignetteBrush(
    ID2D1DeviceContext* dc,
    float top,
    float bottom,
    float topFadeAlpha,    // 1.0 = full fade-out at top edge, 0.0 = no fade
    float bottomFadeAlpha  // 1.0 = full fade-out at bottom edge, 0.0 = no fade
) {
    const float span = std::max(bottom - top, 1.0f);
    const float f = std::clamp(9.0f / span, 0.03f, 0.14f);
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
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brush;
    dc->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, top), D2D1::Point2F(0.0f, bottom)),
        coll.Get(),
        &brush
    );
    return brush;
}

void DrawVectorChevron(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    float cx,
    float cy,
    int dir, // -1 = left (<), +1 = right (>)
    ID2D1Brush* brush,
    ID2D1StrokeStyle* strokeStyle
) {
    constexpr float kHalfH = 3.6f;
    constexpr float kHalfW = 2.1f;
    const float tipX = cx + (dir < 0 ? -kHalfW : kHalfW);
    const float tailX = cx + (dir < 0 ? kHalfW : -kHalfW);

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        sink->BeginFigure(D2D1::Point2F(tailX, cy - kHalfH), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(D2D1::Point2F(tipX, cy));
        sink->AddLine(D2D1::Point2F(tailX, cy + kHalfH));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sink->Close())) {
            dc->DrawGeometry(geo.Get(), brush, 1.45f, strokeStyle);
        }
    }
}

// Authentic 1:1 iOS Dark Mode UISwitch (iOS System Blue #0A84FF) with premultiplied color glide
// and signature inward jelly thumb elongation while pressed.
void DrawIosSwitch(
    Renderer& renderer,
    const D2D1_RECT_F& trackRect,
    float pos,
    float press,
    bool hovered
) {
    auto* dc = renderer.DC();
    const float trackH = trackRect.bottom - trackRect.top;
    const float trackR = trackH * 0.5f;
    const float t = std::clamp(pos, 0.0f, 1.0f);

    // Premultiplied RGBA blend prevents mid-transition white wash-out
    const float offA = hovered ? 0.21f : 0.15f;
    const float onA = hovered ? 1.00f : 0.96f;
    constexpr float kOnR = 10.0f / 255.0f;  // #0A84FF iOS System Blue
    constexpr float kOnG = 132.0f / 255.0f;
    constexpr float kOnB = 1.0f;

    const float pR = (1.0f * offA) * (1.0f - t) + (kOnR * onA) * t;
    const float pG = (1.0f * offA) * (1.0f - t) + (kOnG * onA) * t;
    const float pB = (1.0f * offA) * (1.0f - t) + (kOnB * onA) * t;
    const float outA = offA * (1.0f - t) + onA * t;
    const float invA = (outA > 1e-4f) ? (1.0f / outA) : 0.0f;

    const D2D1_COLOR_F trackColor = D2D1::ColorF(
        std::clamp(pR * invA, 0.0f, 1.0f),
        std::clamp(pG * invA, 0.0f, 1.0f),
        std::clamp(pB * invA, 0.0f, 1.0f),
        std::clamp(outA, 0.0f, 1.0f)
    );

    auto trackBrush = renderer.Brush(trackColor);
    dc->FillRoundedRectangle(D2D1::RoundedRect(trackRect, trackR, trackR), trackBrush.Get());

    const float rimA = 0.09f * (1.0f - t);
    if (rimA > 0.005f) {
        const D2D1_RECT_F rimRect = D2D1::RectF(
            trackRect.left + 0.375f,
            trackRect.top + 0.375f,
            trackRect.right - 0.375f,
            trackRect.bottom - 0.375f
        );
        auto rimBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, rimA));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(rimRect, trackR - 0.375f, trackR - 0.375f), rimBrush.Get(), 0.75f);
    }

    constexpr float kInset = 2.0f;
    const float thumbH = std::max(4.0f, trackH - 2.0f * kInset);
    const float thumbR = thumbH * 0.5f;
    const float stretch = 4.2f * std::clamp(press, 0.0f, 1.0f);
    const float thumbW = thumbH + stretch;

    const float xOff = trackRect.left + kInset;
    const float xOn = trackRect.right - kInset - thumbW;
    const float rawLeft = xOff + (xOn - xOff) * std::clamp(pos, -0.06f, 1.06f);
    const float thumbLeft = std::clamp(rawLeft, trackRect.left + 1.2f, trackRect.right - 1.2f - thumbW);
    const float thumbTop = trackRect.top + kInset;

    const D2D1_RECT_F shadowRect = D2D1::RectF(
        thumbLeft,
        thumbTop + 1.0f,
        thumbLeft + thumbW,
        thumbTop + thumbH + 1.0f
    );
    auto shadowBrush = renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.26f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(shadowRect, thumbR, thumbR), shadowBrush.Get());

    const D2D1_RECT_F thumbRect = D2D1::RectF(
        thumbLeft,
        thumbTop,
        thumbLeft + thumbW,
        thumbTop + thumbH
    );
    auto thumbBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(thumbRect, thumbR, thumbR), thumbBrush.Get());
}

void DrawStepperRow(
    Renderer& renderer,
    const D2D1_RECT_F& rowRect,
    const D2D1_RECT_F& clipBounds,
    const wchar_t* label,
    const wchar_t* valueText,
    HitId prevId,
    HitId nextId,
    bool canPrev,
    bool canNext,
    const UiRenderState& state,
    ID2D1StrokeStyle* strokeStyle,
    std::vector<HitTarget>& outHits
) {
    auto* dc = renderer.DC();
    const auto& fonts = renderer.Fonts();

    auto rowBg = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.065f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(rowRect, 9.5f, 9.5f), rowBg.Get());

    constexpr float kCapW = 92.0f;
    constexpr float kCapH = 22.0f;
    const float cy = (rowRect.top + rowRect.bottom) * 0.5f;
    const D2D1_RECT_F capRect = D2D1::RectF(
        rowRect.right - 7.0f - kCapW,
        cy - kCapH * 0.5f,
        rowRect.right - 7.0f,
        cy + kCapH * 0.5f
    );

    const D2D1_RECT_F labelRect = D2D1::RectF(rowRect.left + 11.0f, rowRect.top, capRect.left - 6.0f, rowRect.bottom);
    auto labelBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f));
    dc->DrawTextW(label, static_cast<UINT32>(wcslen(label)), fonts.settingsLabel.Get(), labelRect, labelBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

    const bool anyHover = (state.hoveredHit == prevId || state.hoveredHit == nextId);
    auto capBg = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, anyHover ? 0.13f : 0.095f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(capRect, 7.0f, 7.0f), capBg.Get());

    constexpr float kArrowZoneW = 24.0f;
    const D2D1_RECT_F prevHit = D2D1::RectF(capRect.left, rowRect.top, capRect.left + kArrowZoneW, rowRect.bottom);
    const D2D1_RECT_F nextHit = D2D1::RectF(capRect.left + kArrowZoneW, rowRect.top, capRect.right + 4.0f, rowRect.bottom);
    if (canPrev) {
        EmitClippedHit(outHits, prevId, prevHit, clipBounds);
    }
    if (canNext) {
        EmitClippedHit(outHits, nextId, nextHit, clipBounds);
    }

    const float prevAlpha = !canPrev ? 0.22f : ((state.hoveredHit == prevId) ? 1.0f : 0.62f);
    auto prevBrush = renderer.Brush(
        (canPrev && state.hoveredHit == prevId)
            ? D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, 1.0f)
            : D2D1::ColorF(1.0f, 1.0f, 1.0f, prevAlpha)
    );
    DrawVectorChevron(renderer.D2DFactory(), dc, capRect.left + 11.5f, cy, -1, prevBrush.Get(), strokeStyle);

    const float nextAlpha = !canNext ? 0.22f : ((state.hoveredHit == nextId) ? 1.0f : 0.62f);
    auto nextBrush = renderer.Brush(
        (canNext && state.hoveredHit == nextId)
            ? D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, 1.0f)
            : D2D1::ColorF(1.0f, 1.0f, 1.0f, nextAlpha)
    );
    DrawVectorChevron(renderer.D2DFactory(), dc, capRect.right - 11.5f, cy, 1, nextBrush.Get(), strokeStyle);

    const D2D1_RECT_F valRect = D2D1::RectF(capRect.left + 18.0f, capRect.top, capRect.right - 18.0f, capRect.bottom);
    auto valBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f));
    dc->DrawTextW(valueText, static_cast<UINT32>(wcslen(valueText)), fonts.settingsValue.Get(), valRect, valBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void DrawFontScaleRow(
    Renderer& renderer,
    const D2D1_RECT_F& rowRect,
    const D2D1_RECT_F& clipBounds,
    const UiRenderState& state,
    ID2D1StrokeStyle* strokeStyle,
    std::vector<HitTarget>& outHits
) {
    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();

    auto rowBg = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.065f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(rowRect, 9.5f, 9.5f), rowBg.Get());

    constexpr float kCapW = 92.0f;
    constexpr float kCapH = 22.0f;
    const float cy = (rowRect.top + rowRect.bottom) * 0.5f;
    const D2D1_RECT_F capRect = D2D1::RectF(
        rowRect.right - 7.0f - kCapW,
        cy - kCapH * 0.5f,
        rowRect.right - 7.0f,
        cy + kCapH * 0.5f
    );

    const D2D1_RECT_F labelRect = D2D1::RectF(rowRect.left + 11.0f, rowRect.top, capRect.left - 6.0f, rowRect.bottom);
    auto labelBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f));
    const wchar_t* label = L"字体大小";
    dc->DrawTextW(label, static_cast<UINT32>(wcslen(label)), fonts.settingsLabel.Get(), labelRect, labelBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

    if (state.editingFontScale) {
        // Active inline edit mode: deep dark inset + crisp #0A84FF focus ring
        auto insetBg = renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.48f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(capRect, 7.0f, 7.0f), insetBg.Get());

        auto ringBrush = renderer.Brush(D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, 0.92f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(capRect, 7.0f, 7.0f), ringBrush.Get(), 1.25f);

        EmitClippedHit(outHits, HitId::SetFontSizeEdit, capRect, clipBounds);

        // Measure digits and '%' cleanly for centered selection highlight & caret
        Microsoft::WRL::ComPtr<IDWriteTextLayout> numLayout;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> pctLayout;
        float numW = 0.0f;
        float pctW = 0.0f;

        if (!state.fontScaleEditText.empty() && SUCCEEDED(dwrite->CreateTextLayout(
            state.fontScaleEditText.c_str(),
            static_cast<UINT32>(state.fontScaleEditText.size()),
            fonts.settingsValue.Get(),
            kCapW,
            kCapH,
            &numLayout
        )) && numLayout) {
            numLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            if (fonts.tabularFigures) {
                numLayout->SetTypography(fonts.tabularFigures.Get(), DWRITE_TEXT_RANGE{ 0, static_cast<UINT32>(state.fontScaleEditText.size()) });
            }
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(numLayout->GetMetrics(&tm))) {
                numW = tm.widthIncludingTrailingWhitespace;
            }
        }

        if (SUCCEEDED(dwrite->CreateTextLayout(L"%", 1, fonts.settingsValue.Get(), 24.0f, kCapH, &pctLayout)) && pctLayout) {
            pctLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(pctLayout->GetMetrics(&tm))) {
                pctW = tm.widthIncludingTrailingWhitespace;
            }
        }

        const float gapPct = 2.0f;
        const float totalW = numW + gapPct + pctW;
        const float startX = (capRect.left + capRect.right) * 0.5f - totalW * 0.5f;

        if (state.fontScaleSelectAll && numW > 0.5f) {
            const D2D1_RECT_F selRect = D2D1::RectF(
                startX - 2.5f,
                cy - 7.2f,
                startX + numW + 2.5f,
                cy + 7.2f
            );
            auto selBrush = renderer.Brush(D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, 0.46f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(selRect, 3.5f, 3.5f), selBrush.Get());
        }

        if (numLayout) {
            auto numBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
            dc->DrawTextLayout(D2D1::Point2F(startX, capRect.top), numLayout.Get(), numBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        if (!state.fontScaleSelectAll && state.caretVisible) {
            const float caretX = startX + numW + 0.8f;
            auto caretBrush = renderer.Brush(D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, 1.0f));
            dc->DrawLine(
                D2D1::Point2F(caretX, cy - 6.5f),
                D2D1::Point2F(caretX, cy + 6.5f),
                caretBrush.Get(),
                1.35f
            );
        }

        if (pctLayout) {
            auto pctBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.46f));
            dc->DrawTextLayout(D2D1::Point2F(startX + numW + gapPct, capRect.top), pctLayout.Get(), pctBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        return;
    }

    // Normal mode: < [100%] >
    const bool anyHover = (state.hoveredHit == HitId::SetScalePrev ||
                           state.hoveredHit == HitId::SetScaleNext ||
                           state.hoveredHit == HitId::SetFontSizeEdit);
    auto capBg = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, anyHover ? 0.13f : 0.095f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(capRect, 7.0f, 7.0f), capBg.Get());

    constexpr float kArrowZoneW = 21.0f;
    const D2D1_RECT_F prevHit = D2D1::RectF(capRect.left, rowRect.top, capRect.left + kArrowZoneW, rowRect.bottom);
    const D2D1_RECT_F editHit = D2D1::RectF(capRect.left + kArrowZoneW, rowRect.top, capRect.right - kArrowZoneW, rowRect.bottom);
    const D2D1_RECT_F nextHit = D2D1::RectF(capRect.right - kArrowZoneW, rowRect.top, capRect.right + 4.0f, rowRect.bottom);

    const bool canPrev = state.fontScalePercent > 75;
    const bool canNext = state.fontScalePercent < 135;
    if (canPrev) {
        EmitClippedHit(outHits, HitId::SetScalePrev, prevHit, clipBounds);
    }
    EmitClippedHit(outHits, HitId::SetFontSizeEdit, editHit, clipBounds);
    if (canNext) {
        EmitClippedHit(outHits, HitId::SetScaleNext, nextHit, clipBounds);
    }

    // Subtle iOS blue hover hint behind center "100%" to indicate direct click-to-type
    if (state.hoveredHit == HitId::SetFontSizeEdit) {
        const D2D1_RECT_F pillRc = D2D1::RectF(
            capRect.left + 20.0f,
            capRect.top + 2.0f,
            capRect.right - 20.0f,
            capRect.bottom - 2.0f
        );
        auto editHoverBg = renderer.Brush(D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, 0.22f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(pillRc, 4.5f, 4.5f), editHoverBg.Get());
    }

    const float prevAlpha = !canPrev ? 0.22f : ((state.hoveredHit == HitId::SetScalePrev) ? 1.0f : 0.62f);
    auto prevBrush = renderer.Brush(
        (canPrev && state.hoveredHit == HitId::SetScalePrev)
            ? D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, 1.0f)
            : D2D1::ColorF(1.0f, 1.0f, 1.0f, prevAlpha)
    );
    DrawVectorChevron(renderer.D2DFactory(), dc, capRect.left + 10.5f, cy, -1, prevBrush.Get(), strokeStyle);

    const float nextAlpha = !canNext ? 0.22f : ((state.hoveredHit == HitId::SetScaleNext) ? 1.0f : 0.62f);
    auto nextBrush = renderer.Brush(
        (canNext && state.hoveredHit == HitId::SetScaleNext)
            ? D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, 1.0f)
            : D2D1::ColorF(1.0f, 1.0f, 1.0f, nextAlpha)
    );
    DrawVectorChevron(renderer.D2DFactory(), dc, capRect.right - 10.5f, cy, 1, nextBrush.Get(), strokeStyle);

    wchar_t pctBuf[16];
    _snwprintf_s(pctBuf, _TRUNCATE, L"%d%%", state.fontScalePercent);
    const D2D1_RECT_F valRect = D2D1::RectF(capRect.left + 18.0f, capRect.top, capRect.right - 18.0f, capRect.bottom);
    auto valBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f));
    DrawTextWithTypography(
        dc, dwrite, pctBuf,
        fonts.settingsValue.Get(), fonts.tabularFigures.Get(),
        valRect, valBrush.Get()
    );
}

void DrawSwitchRow(
    Renderer& renderer,
    const D2D1_RECT_F& rowRect,
    const D2D1_RECT_F& clipBounds,
    const wchar_t* label,
    HitId hitId,
    int switchIdx,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
) {
    auto* dc = renderer.DC();
    const auto& fonts = renderer.Fonts();

    const bool hovered = (state.hoveredHit == hitId);
    auto rowBg = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, hovered ? 0.085f : 0.065f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(rowRect, 9.5f, 9.5f), rowBg.Get());

    EmitClippedHit(outHits, hitId, rowRect, clipBounds);

    constexpr float kSwitchW = 36.0f;
    constexpr float kSwitchH = 21.0f;
    const float cy = (rowRect.top + rowRect.bottom) * 0.5f;
    const D2D1_RECT_F trackRect = D2D1::RectF(
        rowRect.right - 9.0f - kSwitchW,
        cy - kSwitchH * 0.5f,
        rowRect.right - 9.0f,
        cy + kSwitchH * 0.5f
    );

    const D2D1_RECT_F labelRect = D2D1::RectF(rowRect.left + 11.0f, rowRect.top, trackRect.left - 8.0f, rowRect.bottom);
    auto labelBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f));
    dc->DrawTextW(label, static_cast<UINT32>(wcslen(label)), fonts.settingsLabel.Get(), labelRect, labelBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

    DrawIosSwitch(renderer, trackRect, state.switchPos[switchIdx], state.switchPress[switchIdx], hovered);
}

} // namespace

float ComputeSettingsMaxScrollY(float viewportH) {
    return std::max(0.0f, TotalSettingsContentHeight() - std::max(viewportH, 1.0f));
}

void DrawSettingsPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
) {
    auto* dc = renderer.DC();
    const auto& fonts = renderer.Fonts();
    if (!dc || !fonts.settingsLabel || !fonts.settingsValue) {
        return;
    }

    const float viewportH = contentRect.bottom - contentRect.top;
    if (viewportH <= 20.0f) {
        return;
    }

    const float totalContentH = TotalSettingsContentHeight();
    const float maxScrollY = ComputeSettingsMaxScrollY(viewportH);
    const float scrollY = std::clamp(state.settingsScrollY, 0.0f, std::max(maxScrollY, 0.0f));

    ID2D1StrokeStyle* roundStroke = renderer.RoundStrokeStyle();

    // Reserve 5.5 DIP on right edge for auto-fading 2.5px iOS micro-scrollbar
    const float gridRight = contentRect.right - 5.5f;
    const float divX = (contentRect.left + gridRight) * 0.5f;
    constexpr float kColGap = 11.0f;

    const float leftL = contentRect.left;
    const float leftR = divX - kColGap;
    const float rightL = divX + kColGap;
    const float rightR = gridRight;

    const float topFade = (maxScrollY > 0.5f) ? std::clamp(scrollY / 10.0f, 0.0f, 1.0f) : 0.0f;
    const float bottomFade = (maxScrollY > 0.5f) ? std::clamp((maxScrollY - scrollY) / 10.0f, 0.0f, 1.0f) : 0.0f;

    auto vignetteBrush = CreateAdaptiveVignetteBrush(dc, contentRect.top, contentRect.bottom, topFade, bottomFade);
    if (vignetteBrush) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            contentRect,
            nullptr,
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(),
            1.0f,
            vignetteBrush.Get(),
            D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
    } else {
        dc->PushAxisAlignedClip(contentRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }

    const float baseTop = contentRect.top + kPadY - scrollY;

    // Subtle vertical divider spanning scrollable content height
    auto divBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f));
    dc->DrawLine(
        D2D1::Point2F(divX, baseTop + 4.0f),
        D2D1::Point2F(divX, baseTop + (totalContentH - 2.0f * kPadY) - 4.0f),
        divBrush.Get(),
        1.0f
    );

    auto rowRectAt = [&](float l, float r, int row) -> D2D1_RECT_F {
        const float y0 = baseTop + row * kRowStep;
        return D2D1::RectF(l, y0, r, y0 + kRowH);
    };

    auto rowVisible = [&](int row) -> bool {
        const float y0 = baseTop + row * kRowStep;
        return (y0 + kRowH >= contentRect.top - 2.0f) && (y0 <= contentRect.bottom + 2.0f);
    };

    // Row 0: Font Family | Auto-Start
    if (rowVisible(0)) {
        const wchar_t* fontName = (state.hasPingFangFont && state.usePingFang) ? L"苹方" : L"默认";
        DrawStepperRow(
            renderer, rowRectAt(leftL, leftR, 0), contentRect,
            L"文本字体", fontName,
            HitId::SetFontPrev, HitId::SetFontNext,
            state.hasPingFangFont, state.hasPingFangFont,
            state, roundStroke, outHits
        );
        DrawSwitchRow(
            renderer, rowRectAt(rightL, rightR, 0), contentRect,
            L"开机自启", HitId::SetToggleAutoStart, 1,
            state, outHits
        );
    }

    // Row 1: Font Weight | Hover Expand
    if (rowVisible(1)) {
        static constexpr const wchar_t* kWeightNames[5] = {
            L"细体", L"常规", L"适中", L"中粗", L"粗体"
        };
        const int wTier = std::clamp(state.fontWeightTier, 0, 4);
        DrawStepperRow(
            renderer, rowRectAt(leftL, leftR, 1), contentRect,
            L"文本字重", kWeightNames[wTier],
            HitId::SetWeightPrev, HitId::SetWeightNext,
            wTier > 0, wTier < 4,
            state, roundStroke, outHits
        );
        DrawSwitchRow(
            renderer, rowRectAt(rightL, rightR, 1), contentRect,
            L"悬停展开", HitId::SetToggleHoverExpand, 2,
            state, outHits
        );
    }

    // Row 2: Font Scale (%) with inline direct edit | Hide in Fullscreen
    if (rowVisible(2)) {
        DrawFontScaleRow(
            renderer, rowRectAt(leftL, leftR, 2), contentRect,
            state, roundStroke, outHits
        );
        DrawSwitchRow(
            renderer, rowRectAt(rightL, rightR, 2), contentRect,
            L"全屏避让", HitId::SetToggleFullscreenHide, 3,
            state, outHits
        );
    }

    // Row 3: Lyrics Translation | Cover Ambient Glow
    if (rowVisible(3)) {
        DrawSwitchRow(
            renderer, rowRectAt(leftL, leftR, 3), contentRect,
            L"双语译文", HitId::SetToggleTranslation, 0,
            state, outHits
        );
        DrawSwitchRow(
            renderer, rowRectAt(rightL, rightR, 3), contentRect,
            L"封面流光", HitId::SetToggleCoverGlow, 4,
            state, outHits
        );
    }

    if (vignetteBrush) {
        dc->PopLayer();
    } else {
        dc->PopAxisAlignedClip();
    }

    // Auto-fading 2.5px iOS capsule micro-scrollbar on right edge
    if (maxScrollY > 0.5f && state.settingsScrollbarAlpha > 0.01f) {
        const float trackTop = contentRect.top + 4.0f;
        const float trackBottom = contentRect.bottom - 4.0f;
        const float trackSpan = std::max(trackBottom - trackTop, 1.0f);
        const float thumbH = std::clamp(trackSpan * (viewportH / totalContentH), 22.0f, trackSpan);
        const float ratio = std::clamp(scrollY / maxScrollY, 0.0f, 1.0f);
        const float thumbTop = trackTop + (trackSpan - thumbH) * ratio;

        const D2D1_RECT_F sbRect = D2D1::RectF(
            contentRect.right - 2.6f,
            thumbTop,
            contentRect.right - 0.1f,
            thumbTop + thumbH
        );
        auto sbBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f * state.settingsScrollbarAlpha));
        dc->FillRoundedRectangle(D2D1::RoundedRect(sbRect, 1.25f, 1.25f), sbBrush.Get());
    }
}

} // namespace yland
