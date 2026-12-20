#include "NotchShape.h"

#include <algorithm>
#include <cmath>

namespace yland {

namespace {

// Exact Apple UIKit / CALayerCornerCurve.continuous G2-continuous corner family:
//   - At u = 1.0: exact 1:1 Apple continuous corner (shoulder = 1.528665 * R, central arc rArc = 0.95 * R,
//     curvature strictly monotonic 0 -> 1 / rArc with zero curvature jump and zero overshoot).
//   - For constrained walls (e.g. collapsed 32 DIP liquid S-curve or fullscreen melt h -> 0), u smoothly
//     reduces toward 0.0 (pure circular arc) while preserving exact G2 curvature continuity (k(1) == 1 / rArc)
//     and monotonic curvature at every u in (0, 1].
struct AppleCornerSpec {
    bool isContinuous = false;
    float shoulder = 0.0f; // Distance along each edge from the virtual vertex
    float c1 = 0.0f;       // First cubic control point distance along entry edge
    float c2 = 0.0f;       // Second cubic control point distance along entry edge
    float x3 = 0.0f;       // Arc start local coordinate along entry edge
    float y3 = 0.0f;       // Arc start local coordinate along exit edge
    float rArc = 0.0f;     // Central circular arc radius
};

constexpr float kAppleThetaMax = 0.31874896f;     // 18.2630 deg (exact UIKit transition angle)
constexpr float kAppleRatioLD = 0.949625f;        // Exact |P3 - C2| / (c1 - c2) monotonic G2 ratio
constexpr float kAppleMaxShoulder = 1.52866483f;  // Exact UIKit continuous shoulder multiplier

void EvalUnitAppleCorner(
    float u,
    float& outShoulder,
    float& outC1,
    float& outC2,
    float& outX3,
    float& outY3,
    float& outRArc
) {
    const float th = u * kAppleThetaMax;
    const float sinTh = std::sin(th);
    const float cosTh = std::cos(th);
    const float rArc = 1.0f - 0.05f * u;
    const float segLen = (2.0f / 3.0f) * rArc * sinTh / kAppleRatioLD;
    const float y3 = segLen * sinTh;
    const float center = rArc * cosTh + y3;
    const float x3 = center - rArc * sinTh;
    const float c2 = x3 + segLen * cosTh;
    const float d12 = segLen / kAppleRatioLD;
    const float c1 = c2 + d12;
    const float shoulder = c1 + 2.0f * d12;

    outShoulder = shoulder;
    outC1 = c1;
    outC2 = c2;
    outX3 = x3;
    outY3 = y3;
    outRArc = rArc;
}

AppleCornerSpec SolveAppleCorner(float radius, float maxShoulder) {
    AppleCornerSpec spec{};
    const float effMax = std::max(maxShoulder, 0.0f);
    const float r = std::clamp(radius, 0.0f, effMax);
    if (r <= 0.01f) {
        return spec;
    }

    const float maxP = effMax / r;
    if (maxP <= 1.003f) {
        spec.isContinuous = false;
        spec.shoulder = r;
        spec.rArc = r;
        return spec;
    }

    float u = 1.0f;
    if (maxP < kAppleMaxShoulder) {
        float lo = 0.0f;
        float hi = 1.0f;
        for (int i = 0; i < 14; ++i) {
            const float mid = 0.5f * (lo + hi);
            float pMid = 1.0f, tc1 = 0.0f, tc2 = 0.0f, tx3 = 0.0f, ty3 = 0.0f, tr = 1.0f;
            EvalUnitAppleCorner(mid, pMid, tc1, tc2, tx3, ty3, tr);
            if (pMid <= maxP) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        u = lo;
    }

    if (u <= 0.008f) {
        spec.isContinuous = false;
        spec.shoulder = r;
        spec.rArc = r;
        return spec;
    }

    float p = 1.0f, c1 = 1.0f, c2 = 1.0f, x3 = 1.0f, y3 = 0.0f, rArc = 1.0f;
    EvalUnitAppleCorner(u, p, c1, c2, x3, y3, rArc);

    spec.isContinuous = true;
    spec.shoulder = std::min(p * r, effMax);
    spec.c1 = c1 * r;
    spec.c2 = c2 * r;
    spec.x3 = x3 * r;
    spec.y3 = y3 * r;
    spec.rArc = rArc * r;
    return spec;
}

struct ResolvedNotchCorners {
    float x0 = 0.0f;
    float x1 = 0.0f;
    float h = 0.0f;
    AppleCornerSpec ear;
    AppleCornerSpec bottom;
};

ResolvedNotchCorners ResolveNotchCorners(const NotchGeometryParams& params) {
    ResolvedNotchCorners out{};
    const float w = std::max(params.width, 2.0f);
    const float h = params.height;
    out.x0 = params.centerX - w * 0.5f;
    out.x1 = params.centerX + w * 0.5f;
    out.h = h;

    const float re = std::clamp(params.earRadius, 0.0f, h * 0.48f);
    const float rb = std::clamp(params.bottomRadius, 0.0f, std::min(h - re, w * 0.5f));

    // Proportionally budget vertical wall height h between top ear and bottom corner so
    // both maintain matching continuous smoothness and never overlap even at 32 DIP or during melt.
    float maxEarV = h * 0.5f;
    float maxBotV = h * 0.5f;
    const float sumR = re + rb;
    if (sumR > 1e-4f) {
        maxEarV = h * (re / sumR);
        maxBotV = h - maxEarV;
    }

    out.ear = SolveAppleCorner(re, maxEarV);
    out.bottom = SolveAppleCorner(rb, std::min(maxBotV, w * 0.5f));
    return out;
}

// Emits a single G2-continuous Apple corner around virtual vertex V:
//   - Entry comes from V + shoulder * uIn heading along -uIn
//   - Exit leaves to V + shoulder * uOut heading along +uOut
// Caller must already be positioned at V + shoulder * uIn.
void AddAppleCorner(
    ID2D1GeometrySink* sink,
    D2D1_POINT_2F vertex,
    D2D1_POINT_2F uIn,
    D2D1_POINT_2F uOut,
    const AppleCornerSpec& spec
) {
    auto pt = [&](float a, float b) -> D2D1_POINT_2F {
        return D2D1::Point2F(
            vertex.x + a * uIn.x + b * uOut.x,
            vertex.y + a * uIn.y + b * uOut.y
        );
    };

    if (spec.shoulder <= 0.01f) {
        sink->AddLine(vertex);
        return;
    }

    // Cross product of incoming heading (-uIn) and outgoing heading (+uOut) in Y-down screen space:
    // positive => clockwise turn, negative => counter-clockwise turn.
    const float cross = (-uIn.x) * uOut.y - (-uIn.y) * uOut.x;
    const D2D1_SWEEP_DIRECTION sweep = (cross >= 0.0f)
        ? D2D1_SWEEP_DIRECTION_CLOCKWISE
        : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;

    if (!spec.isContinuous) {
        D2D1_ARC_SEGMENT arc{};
        arc.point = pt(0.0f, spec.shoulder);
        arc.size = D2D1::SizeF(spec.rArc, spec.rArc);
        arc.rotationAngle = 0.0f;
        arc.sweepDirection = sweep;
        arc.arcSize = D2D1_ARC_SIZE_SMALL;
        sink->AddArc(arc);
        return;
    }

    // 1. G2 entry cubic Bezier: curvature smoothly ramps 0 -> 1/rArc
    sink->AddBezier(D2D1::BezierSegment(
        pt(spec.c1, 0.0f),
        pt(spec.c2, 0.0f),
        pt(spec.x3, spec.y3)
    ));

    // 2. Central circular arc of constant curvature 1/rArc
    D2D1_ARC_SEGMENT midArc{};
    midArc.point = pt(spec.y3, spec.x3);
    midArc.size = D2D1::SizeF(spec.rArc, spec.rArc);
    midArc.rotationAngle = 0.0f;
    midArc.sweepDirection = sweep;
    midArc.arcSize = D2D1_ARC_SIZE_SMALL;
    sink->AddArc(midArc);

    // 3. Mirrored G2 exit cubic Bezier: curvature smoothly decays 1/rArc -> 0
    sink->AddBezier(D2D1::BezierSegment(
        pt(0.0f, spec.c2),
        pt(0.0f, spec.c1),
        pt(0.0f, spec.shoulder)
    ));
}

} // namespace

Microsoft::WRL::ComPtr<ID2D1PathGeometry> CreateNotchGeometry(
    ID2D1Factory1* factory,
    const NotchGeometryParams& params
) {
    if (!factory || params.height <= 0.25f || params.width <= 1.0f) {
        return nullptr;
    }

    const ResolvedNotchCorners c = ResolveNotchCorners(params);
    const float x0 = c.x0;
    const float x1 = c.x1;
    const float h = c.h;

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(&geo))) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) {
        return nullptr;
    }

    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    sink->BeginFigure(D2D1::Point2F(x0 - c.ear.shoulder, 0.0f), D2D1_FIGURE_BEGIN_FILLED);

    // 1. Left top concave ear (G2 continuous meniscus flowing from top bezel y = 0 into left wall)
    AddAppleCorner(
        sink.Get(),
        D2D1::Point2F(x0, 0.0f),
        D2D1::Point2F(-1.0f, 0.0f),
        D2D1::Point2F(0.0f, 1.0f),
        c.ear
    );

    // Left vertical wall (omitted cleanly when top ear and bottom shoulder meet in a pure S-curve)
    const float leftWallBotY = h - c.bottom.shoulder;
    if (leftWallBotY > c.ear.shoulder + 1e-3f) {
        sink->AddLine(D2D1::Point2F(x0, leftWallBotY));
    }

    // 2. Bottom-left convex Apple continuous corner
    AddAppleCorner(
        sink.Get(),
        D2D1::Point2F(x0, h),
        D2D1::Point2F(0.0f, -1.0f),
        D2D1::Point2F(1.0f, 0.0f),
        c.bottom
    );

    // Bottom horizontal edge
    const float botRightStartX = x1 - c.bottom.shoulder;
    if (botRightStartX > x0 + c.bottom.shoulder + 1e-3f) {
        sink->AddLine(D2D1::Point2F(botRightStartX, h));
    }

    // 3. Bottom-right convex Apple continuous corner
    AddAppleCorner(
        sink.Get(),
        D2D1::Point2F(x1, h),
        D2D1::Point2F(-1.0f, 0.0f),
        D2D1::Point2F(0.0f, -1.0f),
        c.bottom
    );

    // Right vertical wall
    if (leftWallBotY > c.ear.shoulder + 1e-3f) {
        sink->AddLine(D2D1::Point2F(x1, c.ear.shoulder));
    }

    // 4. Right top concave ear (exact X-mirror of left ear flowing smoothly into top bezel y = 0)
    AddAppleCorner(
        sink.Get(),
        D2D1::Point2F(x1, 0.0f),
        D2D1::Point2F(0.0f, 1.0f),
        D2D1::Point2F(1.0f, 0.0f),
        c.ear
    );

    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) {
        return nullptr;
    }

    return geo;
}

D2D1_RECT_F GetNotchBounds(const NotchGeometryParams& params) {
    if (params.height <= 0.25f || params.width <= 1.0f) {
        return D2D1::RectF(params.centerX, 0.0f, params.centerX, 0.0f);
    }
    const ResolvedNotchCorners c = ResolveNotchCorners(params);
    return D2D1::RectF(
        c.x0 - c.ear.shoulder,
        0.0f,
        c.x1 + c.ear.shoulder,
        c.h
    );
}

void DrawNotchBackground(
    ID2D1DeviceContext* dc,
    ID2D1PathGeometry* geometry,
    const NotchGeometryParams& params,
    D2D1_COLOR_F accentColor,
    float glowAlpha,
    float surfaceAlpha,
    ID2D1SolidColorBrush* reusableBlackBrush
) {
    const float surfA = std::clamp(surfaceAlpha, 0.0f, 1.0f);
    if (!dc || !geometry || surfA <= 0.002f) {
        return;
    }

    if (reusableBlackBrush) {
        reusableBlackBrush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, surfA));
        dc->FillGeometry(geometry, reusableBlackBrush);
    } else {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> blackBrush;
        if (SUCCEEDED(dc->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, surfA), &blackBrush))) {
            dc->FillGeometry(geometry, blackBrush.Get());
        }
    }

    if (glowAlpha > 0.005f) {
        const float effectiveAlpha = std::clamp(glowAlpha, 0.0f, 1.0f) * 0.38f * surfA;
        D2D1_GRADIENT_STOP stops[2]{};
        stops[0].position = 0.0f;
        stops[0].color = D2D1::ColorF(accentColor.r, accentColor.g, accentColor.b, 0.0f);
        stops[1].position = 1.0f;
        stops[1].color = D2D1::ColorF(accentColor.r, accentColor.g, accentColor.b, effectiveAlpha);

        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopCollection;
        if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &stopCollection))) {
            Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> gradBrush;
            D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props = D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(params.centerX, params.height * 0.40f),
                D2D1::Point2F(params.centerX, params.height)
            );
            if (SUCCEEDED(dc->CreateLinearGradientBrush(props, stopCollection.Get(), &gradBrush))) {
                dc->FillGeometry(geometry, gradBrush.Get());
            }
        }
    }
}

} // namespace yland
