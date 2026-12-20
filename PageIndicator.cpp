#include "ui/Pages.h"

#include <algorithm>
#include <cmath>

namespace yland {

void DrawTextWithTypography(
    ID2D1DeviceContext* dc,
    IDWriteFactory* dwrite,
    const std::wstring& text,
    IDWriteTextFormat* format,
    IDWriteTypography* typography,
    const D2D1_RECT_F& rect,
    ID2D1Brush* brush
) {
    if (!dc || !dwrite || !format || !brush || text.empty()) {
        return;
    }
    const float maxW = std::max(1.0f, rect.right - rect.left);
    const float maxH = std::max(1.0f, rect.bottom - rect.top);
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(
        text.c_str(),
        static_cast<UINT32>(text.size()),
        format,
        maxW,
        maxH,
        &layout))) {
        return;
    }
    if (typography) {
        DWRITE_TEXT_RANGE range{ 0, static_cast<UINT32>(text.size()) };
        layout->SetTypography(typography, range);
    }
    dc->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void DrawPageIndicator(
    Renderer& renderer,
    const D2D1_RECT_F& expRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
) {
    auto* dc = renderer.DC();
    if (!dc) {
        return;
    }

    static constexpr int kPageCount = 5;
    static constexpr HitId kDotIds[kPageCount] = {
        HitId::Tab0, HitId::Tab1, HitId::Tab2, HitId::Tab3, HitId::Tab4
    };

    const float centerX = (expRect.left + expRect.right) * 0.5f;
    const float cy = expRect.bottom - 8.5f;
    const float gap = 6.0f;

    float dotW[kPageCount]{};
    float dotH[kPageCount]{};
    float dotActive[kPageCount]{};
    float dotAlpha[kPageCount]{};

    float totalW = 0.0f;
    for (int i = 0; i < kPageCount; ++i) {
        const float dist = std::fabs(static_cast<float>(i) - state.pageOffset);
        const float activeLin = std::clamp(1.0f - dist, 0.0f, 1.0f);
        // Smoothstep for fluid spring-driven pill morphing
        const float s = activeLin * activeLin * (3.0f - 2.0f * activeLin);

        // Progressive scale & opacity falloff by distance from active page
        const float farDist = std::max(0.0f, dist - 1.0f);
        const float scaleFalloff = std::clamp(1.0f - farDist * 0.24f, 0.56f, 1.0f);
        const bool hovered = (state.hoveredHit == kDotIds[i]);

        const float h = (4.2f * scaleFalloff) + (0.5f * s) + (hovered ? 0.7f : 0.0f);
        const float w = h + 12.0f * s;

        const float inactiveAlpha = std::clamp(0.40f * std::pow(0.62f, farDist), 0.14f, 0.42f);
        const float alpha = std::clamp(
            inactiveAlpha * (1.0f - s) + 0.94f * s + (hovered ? 0.22f : 0.0f),
            0.14f,
            1.0f
        );

        dotW[i] = w;
        dotH[i] = h;
        dotActive[i] = s;
        dotAlpha[i] = alpha;
        totalW += w;
    }
    totalW += gap * (kPageCount - 1);

    float curX = centerX - totalW * 0.5f;
    for (int i = 0; i < kPageCount; ++i) {
        const float w = dotW[i];
        const float h = dotH[i];
        const float r = h * 0.5f;

        D2D1_RECT_F dotRect = D2D1::RectF(curX, cy - r, curX + w, cy + r);

        // Generous clickable hit box around each floating dot
        D2D1_RECT_F hitRect = D2D1::RectF(
            curX - gap * 0.5f,
            cy - 9.0f,
            curX + w + gap * 0.5f,
            cy + 9.0f
        );
        outHits.push_back(HitTarget{ kDotIds[i], hitRect, false });

        if (dotActive[i] > 0.04f) {
            D2D1_GRADIENT_STOP stops[2]{};
            stops[0].position = 0.0f;
            stops[0].color = D2D1::ColorF(1.0f, 1.0f, 1.0f, dotAlpha[i]);
            stops[1].position = 1.0f;
            stops[1].color = D2D1::ColorF(0.88f, 0.91f, 0.96f, dotAlpha[i] * 0.68f);

            Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopCollection;
            Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> gradBrush;
            if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &stopCollection)) &&
                SUCCEEDED(dc->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(dotRect.left, dotRect.top),
                        D2D1::Point2F(dotRect.right, dotRect.bottom)
                    ),
                    stopCollection.Get(),
                    &gradBrush))) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(dotRect, r, r), gradBrush.Get());
            } else {
                auto fallbackBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, dotAlpha[i]));
                dc->FillRoundedRectangle(D2D1::RoundedRect(dotRect, r, r), fallbackBrush.Get());
            }
        } else {
            auto dotBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, dotAlpha[i]));
            dc->FillRoundedRectangle(D2D1::RoundedRect(dotRect, r, r), dotBrush.Get());
        }

        curX += w + gap;
    }
}

} // namespace yland
