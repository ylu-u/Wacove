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

constexpr float kHalfPi = 1.5707963267948966f;
constexpr float kAppleThetaMax = 0.31874896f;                // 18.2630 deg at phi = pi/2
constexpr float kAppleThetaRatio = kAppleThetaMax / kHalfPi; // Proportional G2 spiral angle ratio
constexpr float kAppleRatioLD = 0.949625f;                   // Exact |P3 - C2| / (c1 - c2) monotonic G2 ratio

void EvalUnitAppleCorner(
    float u,
    float phi,
    float& outShoulder,
    float& outC1,
    float& outC2,
    float& outX3,
    float& outN3,
    float& outRArc
) {
    const float clampedPhi = std::clamp(phi, 0.04f, kHalfPi);
    const float tanHalfPhi = std::max(std::tan(clampedPhi * 0.5f), 1e-4f);
    const float th = u * kAppleThetaRatio * clampedPhi;
    const float sinTh = std::sin(th);
    const float cosTh = std::cos(th);
    const float rArc = (1.0f - 0.05f * u) / tanHalfPhi;
    const float segLen = (2.0f / 3.0f) * rArc * sinTh / kAppleRatioLD;
    const float n3 = segLen * sinTh;
    const float centerN = rArc * cosTh + n3;
    const float centerX = centerN * tanHalfPhi;
    const float x3 = centerX - rArc * sinTh;
    const float c2 = x3 + segLen * cosTh;
    const float d12 = segLen / kAppleRatioLD;
    const float c1 = c2 + d12;
    const float shoulder = c1 + 2.0f * d12;

    outShoulder = shoulder;
    outC1 = c1;
    outC2 = c2;
    outX3 = x3;
    outN3 = n3;
    outRArc = rArc;
}

AppleCornerSpec SolveAppleCorner(float radius, float maxShoulder, float phi) {
    AppleCornerSpec spec{};
    const float clampedPhi = std::clamp(phi, 0.04f, kHalfPi);
    const float tanHalfPhi = std::max(std::tan(clampedPhi * 0.5f), 1e-4f);
    const float effMax = std::max(maxShoulder, 0.0f);
    const float r = std::clamp(radius, 0.0f, effMax);
    if (r <= 0.01f) {
        return spec;
    }

    const float maxP = effMax / r;
    if (maxP <= 1.003f) {
        spec.isContinuous = false;
        spec.shoulder = r;
        spec.rArc = r / tanHalfPhi;
        return spec;
    }

    float pFull = 1.0f, dc1 = 0.0f, dc2 = 0.0f, dx3 = 0.0f, dn3 = 0.0f, dr = 1.0f;
    EvalUnitAppleCorner(1.0f, clampedPhi, pFull, dc1, dc2, dx3, dn3, dr);

    float u = 1.0f;
    if (maxP < pFull) {
        float lo = 0.0f;
        float hi = 1.0f;
        for (int i = 0; i < 14; ++i) {
            const float mid = 0.5f * (lo + hi);
            float pMid = 1.0f, tc1 = 0.0f, tc2 = 0.0f, tx3 = 0.0f, tn3 = 0.0f, tr = 1.0f;
            EvalUnitAppleCorner(mid, clampedPhi, pMid, tc1, tc2, tx3, tn3, tr);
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
        spec.rArc = r / tanHalfPhi;
        return spec;
    }

    float p = 1.0f, c1 = 1.0f, c2 = 1.0f, x3 = 1.0f, n3 = 0.0f, rArc = 1.0f;
    EvalUnitAppleCorner(u, clampedPhi, p, c1, c2, x3, n3, rArc);

    spec.isContinuous = true;
    spec.shoulder = std::min(p * r, effMax);
    spec.c1 = c1 * r;
    spec.c2 = c2 * r;
    spec.x3 = x3 * r;
    spec.y3 = n3 * r;
    spec.rArc = rArc * r;
    return spec;
}

struct ResolvedNotchCorners {
    float xTop0 = 0.0f;
    float xTop1 = 0.0f;
    float xBot0 = 0.0f;
    float xBot1 = 0.0f;
    float h = 0.0f;
    float wallLen = 0.0f;
    D2D1_POINT_2F uWallL{ 0.0f, 1.0f };
    D2D1_POINT_2F uWallR{ 0.0f, 1.0f };
    AppleCornerSpec ear;
    AppleCornerSpec bottom;
};

void RgbToHsv(D2D1_COLOR_F c, float& outH, float& outS, float& outV) {
    const float mx = std::max({ c.r, c.g, c.b });
    const float mn = std::min({ c.r, c.g, c.b });
    const float d = mx - mn;
    outV = mx;
    outS = (mx > 1e-4f) ? (d / mx) : 0.0f;
    if (d <= 1e-4f) {
        outH = 0.0f;
        return;
    }
    if (mx == c.r) {
        outH = 60.0f * std::fmod((c.g - c.b) / d + 6.0f, 6.0f);
    } else if (mx == c.g) {
        outH = 60.0f * ((c.b - c.r) / d + 2.0f);
    } else {
        outH = 60.0f * ((c.r - c.g) / d + 4.0f);
    }
}

D2D1_COLOR_F HsvToRgb(float h, float s, float v) {
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    s = std::clamp(s, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);
    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 60.0f) {
        r = c; g = x; b = 0.0f;
    } else if (h < 120.0f) {
        r = x; g = c; b = 0.0f;
    } else if (h < 180.0f) {
        r = 0.0f; g = c; b = x;
    } else if (h < 240.0f) {
        r = 0.0f; g = x; b = c;
    } else if (h < 300.0f) {
        r = x; g = 0.0f; b = c;
    } else {
        r = c; g = 0.0f; b = x;
    }
    return D2D1::ColorF(r + m, g + m, b + m, 1.0f);
}

ResolvedNotchCorners ResolveNotchCorners(const NotchGeometryParams& params) {
    ResolvedNotchCorners out{};
    const float botHalfW = std::max(params.width, 2.0f) * 0.5f;
    const float extraTop = std::max(params.topExtraHalfW, 0.0f);
    const float topHalfW = botHalfW + extraTop;
    const float h = std::max(params.height, 0.0f);

    out.xBot0 = params.centerX - botHalfW;
    out.xBot1 = params.centerX + botHalfW;
    out.xTop0 = params.centerX - topHalfW;
    out.xTop1 = params.centerX + topHalfW;
    out.h = h;
    out.wallLen = std::hypot(extraTop, h);
    if (out.wallLen > 1e-4f) {
        out.uWallL = D2D1::Point2F(extraTop / out.wallLen, h / out.wallLen);
    } else {
        out.uWallL = D2D1::Point2F(0.0f, 1.0f);
    }
    out.uWallR = D2D1::Point2F(-out.uWallL.x, out.uWallL.y);

    const float phi = std::atan2(out.uWallL.y, std::max(out.uWallL.x, 0.0f));
    const float re = std::clamp(params.earRadius, 0.0f, out.wallLen * 0.48f);
    const float rb = std::clamp(params.bottomRadius, 0.0f, std::min(out.wallLen - re, botHalfW));

    float maxEarWall = out.wallLen * 0.5f;
    float maxBotWall = out.wallLen * 0.5f;
    const float sumR = re + rb;
    if (sumR > 1e-4f) {
        maxEarWall = out.wallLen * (re / sumR);
        maxBotWall = out.wallLen - maxEarWall;
    }

    out.ear = SolveAppleCorner(re, maxEarWall, phi);
    out.bottom = SolveAppleCorner(rb, std::min(maxBotWall, botHalfW), phi);
    return out;
}

// Emits a single G2-continuous Apple corner around vertex V for arbitrary turn angle phi:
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
    if (spec.shoulder <= 0.01f) {
        sink->AddLine(vertex);
        return;
    }

    D2D1_POINT_2F nIn{ -uIn.y, uIn.x };
    if (nIn.x * uOut.x + nIn.y * uOut.y < 0.0f) {
        nIn.x = -nIn.x;
        nIn.y = -nIn.y;
    }
    D2D1_POINT_2F nOut{ -uOut.y, uOut.x };
    if (nOut.x * uIn.x + nOut.y * uIn.y < 0.0f) {
        nOut.x = -nOut.x;
        nOut.y = -nOut.y;
    }

    // Cross product of incoming heading (-uIn) and outgoing heading (+uOut) in Y-down screen space:
    // positive => clockwise turn, negative => counter-clockwise turn.
    const float cross = (-uIn.x) * uOut.y - (-uIn.y) * uOut.x;
    const D2D1_SWEEP_DIRECTION sweep = (cross >= 0.0f)
        ? D2D1_SWEEP_DIRECTION_CLOCKWISE
        : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;

    const D2D1_POINT_2F endPt = D2D1::Point2F(
        vertex.x + spec.shoulder * uOut.x,
        vertex.y + spec.shoulder * uOut.y
    );

    if (!spec.isContinuous) {
        D2D1_ARC_SEGMENT arc{};
        arc.point = endPt;
        arc.size = D2D1::SizeF(spec.rArc, spec.rArc);
        arc.rotationAngle = 0.0f;
        arc.sweepDirection = sweep;
        arc.arcSize = D2D1_ARC_SIZE_SMALL;
        sink->AddArc(arc);
        return;
    }

    const D2D1_POINT_2F arcStart = D2D1::Point2F(
        vertex.x + spec.x3 * uIn.x + spec.y3 * nIn.x,
        vertex.y + spec.x3 * uIn.y + spec.y3 * nIn.y
    );
    const D2D1_POINT_2F arcEnd = D2D1::Point2F(
        vertex.x + spec.x3 * uOut.x + spec.y3 * nOut.x,
        vertex.y + spec.x3 * uOut.y + spec.y3 * nOut.y
    );

    // 1. G2 entry cubic Bezier: curvature smoothly ramps 0 -> 1/rArc
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(vertex.x + spec.c1 * uIn.x, vertex.y + spec.c1 * uIn.y),
        D2D1::Point2F(vertex.x + spec.c2 * uIn.x, vertex.y + spec.c2 * uIn.y),
        arcStart
    ));

    // 2. Central circular arc preserving exact G2 continuity
    D2D1_ARC_SEGMENT midArc{};
    midArc.point = arcEnd;
    midArc.size = D2D1::SizeF(spec.rArc, spec.rArc);
    midArc.rotationAngle = 0.0f;
    midArc.sweepDirection = sweep;
    midArc.arcSize = D2D1_ARC_SIZE_SMALL;
    sink->AddArc(midArc);

    // 3. Mirrored G2 exit cubic Bezier: curvature smoothly decays 1/rArc -> 0
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(vertex.x + spec.c2 * uOut.x, vertex.y + spec.c2 * uOut.y),
        D2D1::Point2F(vertex.x + spec.c1 * uOut.x, vertex.y + spec.c1 * uOut.y),
        endPt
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

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(&geo))) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) {
        return nullptr;
    }

    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    sink->BeginFigure(D2D1::Point2F(c.xTop0 - c.ear.shoulder, 0.0f), D2D1_FIGURE_BEGIN_FILLED);

    // 1. Left top concave ear (G2 continuous meniscus tangent to top bezel y = 0)
    AddAppleCorner(sink.Get(), D2D1::Point2F(c.xTop0, 0.0f), D2D1::Point2F(-1.0f, 0.0f), c.uWallL, c.ear);

    // Left wall (vertical on normal notch; vanishes smoothly into pure G2 inflection on droplet)
    const float botEntryDist = c.wallLen - c.bottom.shoulder;
    if (botEntryDist > c.ear.shoulder + 1e-3f) {
        sink->AddLine(D2D1::Point2F(
            c.xTop0 + botEntryDist * c.uWallL.x,
            botEntryDist * c.uWallL.y
        ));
    }

    // 2. Bottom-left convex G2 continuous corner
    AddAppleCorner(
        sink.Get(),
        D2D1::Point2F(c.xBot0, c.h),
        D2D1::Point2F(-c.uWallL.x, -c.uWallL.y),
        D2D1::Point2F(1.0f, 0.0f),
        c.bottom
    );

    // Bottom horizontal edge (vanishes smoothly to 0 on droplet so bottom corners form one continuous arc)
    const float botRightStartX = c.xBot1 - c.bottom.shoulder;
    if (botRightStartX > c.xBot0 + c.bottom.shoulder + 1e-3f) {
        sink->AddLine(D2D1::Point2F(botRightStartX, c.h));
    }

    // 3. Bottom-right convex G2 continuous corner
    AddAppleCorner(
        sink.Get(),
        D2D1::Point2F(c.xBot1, c.h),
        D2D1::Point2F(-1.0f, 0.0f),
        D2D1::Point2F(-c.uWallR.x, -c.uWallR.y),
        c.bottom
    );

    // Right wall
    if (botEntryDist > c.ear.shoulder + 1e-3f) {
        sink->AddLine(D2D1::Point2F(
            c.xTop1 + c.ear.shoulder * c.uWallR.x,
            c.ear.shoulder * c.uWallR.y
        ));
    }

    // 4. Right top concave ear (exact X-mirror flowing with G2 zero-curvature into top bezel y = 0)
    AddAppleCorner(sink.Get(), D2D1::Point2F(c.xTop1, 0.0f), c.uWallR, D2D1::Point2F(1.0f, 0.0f), c.ear);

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
    const float cm = std::clamp(params.crestMix, 0.0f, 1.0f);
    const float padX = 6.5f * cm;
    const float padY = 6.8f * cm;
    return D2D1::RectF(
        c.xTop0 - c.ear.shoulder - padX,
        0.0f,
        c.xTop1 + c.ear.shoulder + padX,
        c.h + padY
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

    const float rawCm = std::clamp((params.crestMix - 0.05f) / 0.95f, 0.0f, 1.0f);
    const float cm = rawCm * rawCm * (3.0f - 2.0f * rawCm) * surfA;
    const float coverMix = std::clamp(glowAlpha, 0.0f, 1.0f);
    D2D1_COLOR_F glowCol = D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
    float edgeA = 0.0f;
    float innerA = 0.0f;
    float tipHalfW = 0.0f;

    if (cm > 0.004f) {
        const ResolvedNotchCorners c = ResolveNotchCorners(params);
        tipHalfW = (c.xTop1 - params.centerX) + c.ear.shoulder;

        if (coverMix > 0.004f) {
            float h = 0.0f, s = 0.0f, v = 0.0f;
            RgbToHsv(accentColor, h, s, v);
            v = std::max(v, 0.82f);
            s = std::clamp(s * 1.05f, 0.0f, 0.96f);
            const D2D1_COLOR_F songCol = HsvToRgb(h, s, v);
            glowCol = D2D1::ColorF(
                1.0f + (songCol.r - 1.0f) * coverMix,
                1.0f + (songCol.g - 1.0f) * coverMix,
                1.0f + (songCol.b - 1.0f) * coverMix,
                1.0f
            );
        }
        edgeA  = (0.115f + (0.280f - 0.115f) * coverMix) * cm;
        innerA = (0.055f + (0.260f - 0.055f) * coverMix) * cm;
    }

    // Step A: 7-stop Gaussian atmospheric diffusion mist (clipped tightly to top bezel)
    if (cm > 0.004f) {
        const float rx = tipHalfW + 6.0f;
        const float ry = params.height + 6.6f;
        dc->PushAxisAlignedClip(
            D2D1::RectF(params.centerX - rx - 1.0f, 0.0f, params.centerX + rx + 1.0f, ry + 0.5f),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE
        );
        D2D1_GRADIENT_STOP stops[7]{};
        stops[0] = { 0.00f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, std::min(1.0f, edgeA * 1.05f)) };
        stops[1] = { 0.38f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, edgeA) };
        stops[2] = { 0.50f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, edgeA * 0.72f) };
        stops[3] = { 0.62f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, edgeA * 0.42f) };
        stops[4] = { 0.74f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, edgeA * 0.20f) };
        stops[5] = { 0.87f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, edgeA * 0.06f) };
        stops[6] = { 1.00f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, 0.0f) };

        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopColl;
        if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 7, &stopColl))) {
            Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> haloBrush;
            D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props = D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(params.centerX, 0.0f),
                D2D1::Point2F(0.0f, 0.0f),
                rx,
                ry
            );
            if (SUCCEEDED(dc->CreateRadialGradientBrush(props, stopColl.Get(), &haloBrush))) {
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(params.centerX, 0.0f), rx, ry), haloBrush.Get());
            }
        }
        dc->PopAxisAlignedClip();
    }

    // Step B: Obsidian black droplet / notch core
    if (reusableBlackBrush) {
        reusableBlackBrush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, surfA));
        dc->FillGeometry(geometry, reusableBlackBrush);
    } else {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> blackBrush;
        if (SUCCEEDED(dc->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, surfA), &blackBrush))) {
            dc->FillGeometry(geometry, blackBrush.Get());
        }
    }

    // Step C: Standard notch bottom album glow
    if (glowAlpha > 0.005f && params.crestMix < 0.85f) {
        const float glowFade = std::clamp(1.0f - params.crestMix, 0.0f, 1.0f);
        const float effectiveAlpha = std::clamp(glowAlpha, 0.0f, 1.0f) * 0.38f * surfA * glowFade;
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

    // Step D: Soft inner bottom ambient bleed (keeps top bezel y = 0 pitch black, zero hard rim stroke)
    if (cm > 0.004f) {
        D2D1_GRADIENT_STOP innerStops[3]{};
        innerStops[0] = { 0.00f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, innerA) };
        innerStops[1] = { 0.55f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, innerA * 0.45f) };
        innerStops[2] = { 1.00f, D2D1::ColorF(glowCol.r, glowCol.g, glowCol.b, 0.0f) };

        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> innerColl;
        if (SUCCEEDED(dc->CreateGradientStopCollection(innerStops, 3, &innerColl))) {
            Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> innerBrush;
            D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES ip = D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(params.centerX, params.height),
                D2D1::Point2F(0.0f, 0.0f),
                std::max(tipHalfW * 0.80f, 4.0f),
                std::max(params.height * 0.82f, 2.0f)
            );
            if (SUCCEEDED(dc->CreateRadialGradientBrush(ip, innerColl.Get(), &innerBrush))) {
                dc->FillGeometry(geometry, innerBrush.Get());
            }
        }
    }
}

} // namespace yland
