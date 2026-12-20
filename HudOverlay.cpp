#include "ui/Pages.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace yland {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kGeoTol = 0.02f;

float Smoothstep(float e0, float e1, float v) {
    const float u = std::clamp((v - e0) / std::max(e1 - e0, 1e-4f), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

float LerpF(float a, float b, float t) {
    return a + (b - a) * std::clamp(t, 0.0f, 1.0f);
}

D2D1_COLOR_F LerpColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t
    );
}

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

// Builds a mathematically tangent circular-arc filleted 6-vertex polygon for 1:1 SF Symbols speaker silhouette
Microsoft::WRL::ComPtr<ID2D1PathGeometry> BuildSfSpeakerGeometry(
    ID2D1Factory1* factory,
    float sx,
    float cy
) {
    if (!factory) {
        return nullptr;
    }

    // Calibrated 1:1 Apple SF Symbols speaker.fill silhouette (clockwise in Y-down space)
    constexpr size_t kN = 6;
    const std::array<D2D1_POINT_2F, kN> pts = {
        D2D1::Point2F(sx - 5.15f, cy - 2.55f), // top-left back
        D2D1::Point2F(sx - 1.75f, cy - 2.55f), // top waist (concave)
        D2D1::Point2F(sx + 3.45f, cy - 5.85f), // top-right horn lip
        D2D1::Point2F(sx + 3.45f, cy + 5.85f), // bottom-right horn lip
        D2D1::Point2F(sx - 1.75f, cy + 2.55f), // bottom waist (concave)
        D2D1::Point2F(sx - 5.15f, cy + 2.55f)  // bottom-left back
    };
    const std::array<float, kN> radii = { 1.25f, 0.85f, 1.05f, 1.05f, 0.85f, 1.25f };

    auto sub = [](D2D1_POINT_2F a, D2D1_POINT_2F b) { return D2D1::Point2F(a.x - b.x, a.y - b.y); };
    auto len = [](D2D1_POINT_2F v) { return std::sqrt(v.x * v.x + v.y * v.y); };

    std::array<D2D1_POINT_2F, kN> arcStart{};
    std::array<D2D1_POINT_2F, kN> arcEnd{};
    std::array<float, kN> arcR{};
    std::array<D2D1_SWEEP_DIRECTION, kN> sweep{};

    for (size_t i = 0; i < kN; ++i) {
        const D2D1_POINT_2F pPrev = pts[(i + kN - 1) % kN];
        const D2D1_POINT_2F pCurr = pts[i];
        const D2D1_POINT_2F pNext = pts[(i + 1) % kN];

        const D2D1_POINT_2F v1 = sub(pPrev, pCurr);
        const D2D1_POINT_2F v2 = sub(pNext, pCurr);
        const float l1 = std::max(len(v1), 1e-4f);
        const float l2 = std::max(len(v2), 1e-4f);
        const D2D1_POINT_2F u1 = D2D1::Point2F(v1.x / l1, v1.y / l1);
        const D2D1_POINT_2F u2 = D2D1::Point2F(v2.x / l2, v2.y / l2);

        const float dot = std::clamp(u1.x * u2.x + u1.y * u2.y, -0.9999f, 0.9999f);
        const float halfAng = std::acos(dot) * 0.5f;
        const float tanHalf = std::max(std::tan(halfAng), 1e-4f);

        float d = radii[i] / tanHalf;
        const float maxD = 0.46f * std::min(l1, l2);
        if (d > maxD) {
            d = maxD;
        }
        arcR[i] = d * tanHalf;
        arcStart[i] = D2D1::Point2F(pCurr.x + u1.x * d, pCurr.y + u1.y * d);
        arcEnd[i] = D2D1::Point2F(pCurr.x + u2.x * d, pCurr.y + u2.y * d);

        // Cross product of incoming edge (pCurr - pPrev) and outgoing edge (pNext - pCurr)
        // in Y-down screen coordinates: positive => clockwise turn (convex), negative => CCW (concave)
        const float cross = (-v1.x) * v2.y - (-v1.y) * v2.x;
        sweep[i] = (cross >= 0.0f) ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
    }

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) {
        return nullptr;
    }

    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    sink->BeginFigure(arcStart[0], D2D1_FIGURE_BEGIN_FILLED);
    for (size_t i = 0; i < kN; ++i) {
        if (i > 0) {
            sink->AddLine(arcStart[i]);
        }
        D2D1_ARC_SEGMENT arc{};
        arc.point = arcEnd[i];
        arc.size = D2D1::SizeF(arcR[i], arcR[i]);
        arc.rotationAngle = 0.0f;
        arc.sweepDirection = sweep[i];
        arc.arcSize = D2D1_ARC_SIZE_SMALL;
        sink->AddArc(arc);
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    return SUCCEEDED(sink->Close()) ? geo : nullptr;
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> BuildLineSegmentGeometry(
    ID2D1Factory1* factory,
    D2D1_POINT_2F p0,
    D2D1_POINT_2F p1
) {
    if (!factory) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) {
        return nullptr;
    }
    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLine(p1);
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    return SUCCEEDED(sink->Close()) ? geo : nullptr;
}

void DrawArcWave(
    ID2D1DeviceContext* dc,
    ID2D1Factory1* factory,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    float radius,
    float halfAngleRad,
    float strokeW,
    ID2D1Brush* brush
) {
    if (!dc || !factory || !brush || radius <= 0.5f) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> arcGeo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&arcGeo)) || FAILED(arcGeo->Open(&sink))) {
        return;
    }
    const D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(-halfAngleRad) * radius, cy + std::sin(-halfAngleRad) * radius);
    const D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(halfAngleRad) * radius, cy + std::sin(halfAngleRad) * radius);

    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    D2D1_ARC_SEGMENT seg{};
    seg.point = p1;
    seg.size = D2D1::SizeF(radius, radius);
    seg.rotationAngle = 0.0f;
    seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
    seg.arcSize = D2D1_ARC_SIZE_SMALL;
    sink->AddArc(seg);
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (SUCCEEDED(sink->Close())) {
        dc->DrawGeometry(arcGeo.Get(), brush, strokeW, roundCap);
    }
}

void DrawIosVolumeIcon(
    Renderer& renderer,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    float level,
    float muteMix,
    float shake,
    float iconScale,
    float alpha
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    if (!dc || !factory) {
        return;
    }

    const float muteT = std::clamp(muteMix, 0.0f, 1.0f);
    const D2D1_COLOR_F white = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * alpha);
    const D2D1_COLOR_F iosRed = D2D1::ColorF(1.0f, 69.0f / 255.0f, 58.0f / 255.0f, 0.98f * alpha); // #FF453A
    const D2D1_COLOR_F iconColor = LerpColor(white, iosRed, Smoothstep(0.06f, 0.72f, muteT));

    // Whisper-subtle crimson radial aura behind muted icon for OLED depth
    const float auraAlpha = Smoothstep(0.25f, 1.0f, muteT) * 0.16f * alpha;
    if (auraAlpha > 0.004f) {
        D2D1_GRADIENT_STOP stops[2] = {
            { 0.0f, D2D1::ColorF(1.0f, 69.0f / 255.0f, 58.0f / 255.0f, auraAlpha) },
            { 1.0f, D2D1::ColorF(1.0f, 69.0f / 255.0f, 58.0f / 255.0f, 0.0f) }
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
        Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> auraBr;
        if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &coll)) &&
            SUCCEEDED(dc->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), 12.5f, 12.5f),
                coll.Get(), &auraBr))) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 12.5f, 12.5f), auraBr.Get());
        }
    }

    D2D1_MATRIX_3X2_F saved{};
    dc->GetTransform(&saved);
    const float clampedScale = std::clamp(iconScale, 0.78f, 1.22f);
    if (std::fabs(shake) > 0.001f || std::fabs(clampedScale - 1.0f) > 0.001f) {
        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(clampedScale, clampedScale, D2D1::Point2F(cx, cy)) *
            D2D1::Matrix3x2F::Rotation(shake * 5.2f, D2D1::Point2F(cx, cy)) *
            saved
        );
    }

    // Optically re-center speaker smoothly as waves retract on mute (avoids lopsided look!)
    const float sx = LerpF(cx - 2.75f, cx + 0.45f, Smoothstep(0.05f, 0.85f, muteT));
    auto speakerGeo = BuildSfSpeakerGeometry(factory, sx, cy);

    // True SF Symbols diagonal slash (45 deg) with mathematically clean D2D boolean cutout
    const float slashProg = Smoothstep(0.14f, 0.88f, muteT);
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> slashFillGeo;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> speakerToDraw = speakerGeo;

    if (slashProg > 0.01f && speakerGeo) {
        const D2D1_POINT_2F p0 = D2D1::Point2F(sx - 6.65f, cy - 6.55f);
        const D2D1_POINT_2F pEnd = D2D1::Point2F(sx + 6.15f, cy + 6.25f);
        const D2D1_POINT_2F p1 = D2D1::Point2F(
            LerpF(p0.x, pEnd.x, slashProg),
            LerpF(p0.y, pEnd.y, slashProg)
        );
        auto segLine = BuildLineSegmentGeometry(factory, p0, p1);
        if (segLine) {
            constexpr float kSlashW = 1.55f;
            constexpr float kCutGap = 1.15f;
            slashFillGeo = WidenGeo(factory, segLine.Get(), kSlashW, roundCap);
            auto slashCutGeo = WidenGeo(factory, segLine.Get(), kSlashW + 2.0f * kCutGap, roundCap);
            if (slashCutGeo) {
                if (auto sliced = CombineGeo(factory, speakerGeo.Get(), slashCutGeo.Get(), D2D1_COMBINE_MODE_EXCLUDE)) {
                    speakerToDraw = sliced;
                }
            }
        }
    }

    if (speakerToDraw) {
        dc->FillGeometry(speakerToDraw.Get(), renderer.Brush(iconColor).Get());
    }

    // Staggered kinetic acoustic waves: outer wave collapses first & emerges last with inward pull
    const float waveCx = sx + 2.95f;
    struct WaveSpec {
        float baseR;
        float halfAng;
        float lvlLo;
        float lvlHi;
        float muteStart;
        float muteEnd;
    };
    static constexpr WaveSpec kWaves[3] = {
        { 3.30f, 0.60f, 0.01f, 0.14f, 0.22f, 0.56f },
        { 5.75f, 0.67f, 0.30f, 0.45f, 0.10f, 0.44f },
        { 8.20f, 0.73f, 0.64f, 0.78f, 0.00f, 0.32f }
    };

    for (const auto& ws : kWaves) {
        const float lvlVis = Smoothstep(ws.lvlLo, ws.lvlHi, level);
        const float muteVis = 1.0f - Smoothstep(ws.muteStart, ws.muteEnd, muteT);
        const float vis = lvlVis * muteVis;
        if (vis > 0.01f) {
            // Pull wave smoothly inward toward speaker as it collapses
            const float dynamicR = ws.baseR - (1.0f - muteVis) * 2.15f;
            const float dynamicAng = ws.halfAng * (0.72f + 0.28f * muteVis);
            D2D1_COLOR_F c = iconColor;
            c.a *= vis;
            DrawArcWave(dc, factory, roundCap, waveCx, cy, dynamicR, dynamicAng, 1.48f, renderer.Brush(c).Get());
        }
    }

    if (slashFillGeo) {
        D2D1_COLOR_F slashCol = iosRed;
        slashCol.a = 0.98f * alpha * Smoothstep(0.14f, 0.30f, muteT);
        dc->FillGeometry(slashFillGeo.Get(), renderer.Brush(slashCol).Get());
    }

    dc->SetTransform(saved);
}

void DrawIosBrightnessIcon(
    Renderer& renderer,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    float level,
    float alpha
) {
    auto* dc = renderer.DC();
    if (!dc) {
        return;
    }

    const float clamped = std::clamp(level, 0.0f, 1.0f);
    const D2D1_COLOR_F col = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * alpha);
    auto br = renderer.Brush(col);

    // iOS Control Center sun physics: disc swells subtly & 8 rays extend + rotate with brightness
    const float coreR = 3.05f + 1.05f * clamped;
    const float rayIn = coreR + 1.85f;
    const float rayOut = rayIn + 1.05f + 2.05f * clamped;
    const float rotRad = clamped * (kPi * 0.25f);

    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), coreR, coreR), br.Get());

    for (int i = 0; i < 8; ++i) {
        const float ang = rotRad + static_cast<float>(i) * (kPi * 0.25f);
        const float cs = std::cos(ang);
        const float sn = std::sin(ang);
        dc->DrawLine(
            D2D1::Point2F(cx + cs * rayIn, cy + sn * rayIn),
            D2D1::Point2F(cx + cs * rayOut, cy + sn * rayOut),
            br.Get(),
            1.45f,
            roundCap
        );
    }
}

} // namespace

void DrawHudOverlay(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits,
    D2D1_RECT_F& outSliderTrackRect
) {
    outSliderTrackRect = D2D1::RectF(0, 0, 0, 0);
    if (alpha <= 0.005f || state.hudKind == HudKind::None) {
        return;
    }

    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    if (!dc || !factory) {
        return;
    }

    const float pillW = shapeRect.right - shapeRect.left;
    const float pillH = shapeRect.bottom - shapeRect.top;
    if (pillW < 100.0f || pillH < 20.0f) {
        return;
    }

    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();

    const float cy = (shapeRect.top + shapeRect.bottom) * 0.5f;
    const float iconCx = shapeRect.left + 21.5f;

    // Left: 1:1 SF Symbols vector icon (Volume with boolean mute cutout or Brightness)
    if (state.hudKind == HudKind::Volume) {
        DrawIosVolumeIcon(
            renderer, roundCap,
            iconCx, cy,
            state.hudValue, state.hudMuteMix, state.hudIconShake, state.hudIconScale, alpha
        );
        outHits.push_back(HitTarget{
            HitId::HudIcon,
            D2D1::RectF(shapeRect.left + 4.0f, shapeRect.top, shapeRect.left + 38.0f, shapeRect.bottom),
            false
        });
    } else if (state.hudKind == HudKind::Brightness) {
        DrawIosBrightnessIcon(renderer, roundCap, iconCx, cy, state.hudValue, alpha);
    }

    // Right: Sleek iOS horizontal rounded white capsule bar with spring-animated thickness
    const float trackH = std::clamp(state.hudTrackH, 3.8f, 7.6f);
    const float trackR = trackH * 0.5f;
    const float bounceShift = state.hudEdgeBounce * 2.4f;
    const float trackL = shapeRect.left + 41.0f + std::min(0.0f, bounceShift);
    const float trackRgt = shapeRect.right - 15.5f + std::max(0.0f, bounceShift);
    if (trackRgt <= trackL + trackH) {
        return;
    }

    const D2D1_RECT_F trackRect = D2D1::RectF(trackL, cy - trackR, trackRgt, cy + trackR);
    outSliderTrackRect = trackRect;

    outHits.push_back(HitTarget{
        HitId::HudSlider,
        D2D1::RectF(trackL - 4.0f, shapeRect.top, shapeRect.right - 6.0f, shapeRect.bottom),
        false
    });

    // Translucent dark-white capsule track
    const D2D1_ROUNDED_RECT trackRr = D2D1::RoundedRect(trackRect, trackR, trackR);
    dc->FillRoundedRectangle(
        trackRr,
        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f * alpha)).Get()
    );

    // Pure white rounded progress fill clipped cleanly inside the track capsule
    const float val = std::clamp(state.hudValue, 0.0f, 1.0f);
    if (val > 0.002f) {
        const float trackW = trackRgt - trackL;
        const float fillW = trackW * val;
        const float fillRight = std::min(trackRgt, trackL + fillW);

        // Dim smoothly when muted so user still reads stored volume level cleanly
        const float muteDim = (state.hudKind == HudKind::Volume) ? (1.0f - 0.66f * state.hudMuteMix) : 1.0f;
        const D2D1_COLOR_F fillCol = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * alpha * muteDim);

        Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
        if (SUCCEEDED(factory->CreateRoundedRectangleGeometry(trackRr, &clipGeo))) {
            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                trackRect,
                clipGeo.Get(),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(),
                1.0f,
                nullptr,
                D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);
            const D2D1_RECT_F fillRect = D2D1::RectF(trackL, trackRect.top, std::max(trackL + trackR, fillRight), trackRect.bottom);
            dc->FillRoundedRectangle(D2D1::RoundedRect(fillRect, trackR, trackR), renderer.Brush(fillCol).Get());
            dc->PopLayer();
        } else {
            const D2D1_RECT_F fillRect = D2D1::RectF(trackL, trackRect.top, std::max(trackL + trackH, fillRight), trackRect.bottom);
            dc->FillRoundedRectangle(D2D1::RoundedRect(fillRect, trackR, trackR), renderer.Brush(fillCol).Get());
        }
    }
}

} // namespace yland
