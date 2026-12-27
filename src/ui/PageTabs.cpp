#include "ui/Pages.h"

#include <algorithm>
#include <cmath>

namespace yland {

namespace {

constexpr float kGeoTol = 0.02f;

// 1:1 vector replica of the Apple Music app glyph (double beamed eighth notes)
// traced directly from the uploaded reference silhouette with balanced 12px-equivalent stems.
Microsoft::WRL::ComPtr<ID2D1PathGeometry> BuildMusicNoteIcon(
    ID2D1Factory1* factory
) {
    if (!factory) {
        return nullptr;
    }

    constexpr float kCenterX = 122.0f;
    constexpr float kCenterY = 124.5f;
    constexpr float kTargetH = 14.0f;
    constexpr float kScale = kTargetH / 173.0f;
    auto pt = [](float x, float y) -> D2D1_POINT_2F {
        return D2D1::Point2F((x - kCenterX) * kScale, (y - kCenterY) * kScale);
    };

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) {
        return nullptr;
    }
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);

    // Clockwise outer contour: left outer stem -> slanted top beam -> right outer stem
    sink->BeginFigure(pt(91.0f, 64.0f), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddBezier(D2D1::BezierSegment(pt(91.0f, 58.0f), pt(93.8f, 55.2f), pt(99.8f, 54.1f)));
    sink->AddLine(pt(180.8f, 39.0f));
    sink->AddBezier(D2D1::BezierSegment(pt(186.2f, 38.0f), pt(189.0f, 40.2f), pt(189.0f, 45.8f)));
    sink->AddLine(pt(189.0f, 168.0f));

    // Helper: Apple Music teardrop-bean notehead connected to [stemRight - 12 .. stemRight]
    auto addNotehead = [&](float dx, float dy) {
        sink->AddBezier(D2D1::BezierSegment(
            pt(189.0f + dx, 182.8f + dy),
            pt(178.5f + dx, 193.2f + dy),
            pt(163.0f + dx, 193.2f + dy)
        ));
        sink->AddBezier(D2D1::BezierSegment(
            pt(149.0f + dx, 193.2f + dy),
            pt(141.0f + dx, 184.8f + dy),
            pt(141.0f + dx, 173.2f + dy)
        ));
        sink->AddBezier(D2D1::BezierSegment(
            pt(141.0f + dx, 161.5f + dy),
            pt(148.5f + dx, 154.6f + dy),
            pt(161.5f + dx, 152.2f + dy)
        ));
        sink->AddBezier(D2D1::BezierSegment(
            pt(172.0f + dx, 150.2f + dy),
            pt(177.0f + dx, 148.2f + dy),
            pt(177.0f + dx, 141.0f + dy)
        ));
    };

    // Right notehead -> right inner stem -> beam inner fillets -> left inner stem
    addNotehead(0.0f, 0.0f);
    sink->AddLine(pt(177.0f, 86.2f));
    sink->AddBezier(D2D1::BezierSegment(pt(177.0f, 81.2f), pt(174.4f, 79.8f), pt(169.4f, 80.7f)));
    sink->AddLine(pt(110.6f, 91.6f));
    sink->AddBezier(D2D1::BezierSegment(pt(105.6f, 92.5f), pt(103.0f, 95.0f), pt(103.0f, 100.4f)));
    sink->AddLine(pt(103.0f, 186.0f));

    // Left notehead (exact translated silhouette) -> left outer stem back to start
    addNotehead(-86.0f, 18.0f);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);

    return SUCCEEDED(sink->Close()) ? geo : nullptr;
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> BuildClockFillIcon(
    ID2D1Factory1* factory,
    ID2D1StrokeStyle* roundCap
) {
    if (!factory) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1EllipseGeometry> disc;
    if (FAILED(factory->CreateEllipseGeometry(
            D2D1::Ellipse(D2D1::Point2F(0.0f, 0.0f), 6.2f, 6.2f), &disc))) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> hands;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> hSink;
    if (FAILED(factory->CreatePathGeometry(&hands)) || FAILED(hands->Open(&hSink))) {
        return nullptr;
    }
    hSink->BeginFigure(D2D1::Point2F(0.0f, -3.65f), D2D1_FIGURE_BEGIN_HOLLOW);
    hSink->AddLine(D2D1::Point2F(0.0f, 0.0f));
    hSink->AddLine(D2D1::Point2F(2.75f, 1.60f));
    hSink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(hSink->Close())) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> cutout;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> cSink;
    if (FAILED(factory->CreatePathGeometry(&cutout)) || FAILED(cutout->Open(&cSink))) {
        return nullptr;
    }
    cSink->SetFillMode(D2D1_FILL_MODE_WINDING);
    if (FAILED(hands->Widen(1.42f, roundCap, nullptr, kGeoTol, cSink.Get())) || FAILED(cSink->Close())) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> out;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> oSink;
    if (FAILED(factory->CreatePathGeometry(&out)) || FAILED(out->Open(&oSink))) {
        return nullptr;
    }
    const HRESULT hr = disc->CombineWithGeometry(cutout.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, kGeoTol, oSink.Get());
    const HRESULT hrC = oSink->Close();
    return (SUCCEEDED(hr) && SUCCEEDED(hrC)) ? out : nullptr;
}

void DrawRemindersListIcon(
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    ID2D1Brush* brush
) {
    if (!dc || !brush) {
        return;
    }
    static constexpr float kRows[3] = { -3.9f, 0.0f, 3.9f };
    for (float ry : kRows) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(-4.85f, ry), 1.22f, 1.22f), brush);
        dc->DrawLine(D2D1::Point2F(-1.90f, ry), D2D1::Point2F(5.30f, ry), brush, 1.62f, roundCap);
    }
}

} // namespace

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

void DrawTopPageTabs(
    Renderer& renderer,
    const D2D1_RECT_F& expRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();
    if (!dc || !factory) {
        return;
    }

    static constexpr int kPageCount = 4;
    static constexpr HitId kTabIds[kPageCount] = {
        HitId::Tab0, HitId::Tab1, HitId::Tab2, HitId::Tab3
    };

    const float startCx = expRect.left + LayoutMetrics::kPagePadX + 8.5f;
    constexpr float kStepX = 26.0f;
    const float cy = 15.5f;

    auto musicGeo = BuildMusicNoteIcon(factory);
    auto clockGeo = BuildClockFillIcon(factory, roundCap);

    D2D1_MATRIX_3X2_F savedTf{};
    dc->GetTransform(&savedTf);

    for (int i = 0; i < kPageCount; ++i) {
        const float cx = startCx + static_cast<float>(i) * kStepX;
        const float dist = std::fabs(static_cast<float>(i) - state.pageOffset);
        const float activeLin = std::clamp(1.0f - dist, 0.0f, 1.0f);
        const float active = activeLin * activeLin * (3.0f - 2.0f * activeLin);
        const bool hovered = (state.hoveredHit == kTabIds[i]);
        const bool pressed = (state.pressedHit == kTabIds[i]);

        const float hoverBoost = hovered ? (0.22f * (1.0f - active)) : 0.0f;
        const float alpha = std::clamp(0.32f + 0.64f * active + hoverBoost, 0.28f, 1.0f);
        const float hoverScale = (hovered && !pressed) ? 0.05f : 0.0f;
        const float pressScale = pressed ? 0.90f : 1.0f;
        const float iconScale = (0.89f + 0.21f * active + hoverScale) * pressScale;

        const D2D1_RECT_F hitRect = D2D1::RectF(
            cx - kStepX * 0.5f,
            2.0f,
            cx + kStepX * 0.5f,
            LayoutMetrics::kPagePadTop
        );
        outHits.push_back(HitTarget{ kTabIds[i], hitRect, false });

        const D2D1_COLOR_F col = D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha);
        auto br = renderer.Brush(col);

        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(iconScale, iconScale) *
            D2D1::Matrix3x2F::Translation(cx, cy) *
            savedTf
        );

        switch (i) {
        case 0:
            if (musicGeo) {
                dc->FillGeometry(musicGeo.Get(), br.Get());
            }
            break;
        case 1:
            if (clockGeo) {
                dc->FillGeometry(clockGeo.Get(), br.Get());
            }
            break;
        case 2:
            DrawRemindersListIcon(dc, roundCap, br.Get());
            break;
        case 3:
            DrawIosTrayIcon(dc, factory, D2D1::RectF(-7.8f, -6.35f, 7.8f, 6.35f), col);
            break;
        default:
            break;
        }
    }

    dc->SetTransform(savedTf);
}

} // namespace yland
