#include "ui/Pages.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace yland {

namespace {

std::wstring FormatMmSs(int64_t ms, bool leadingMinus) {
    if (ms < 0) ms = 0;
    int64_t totalSec = ms / 1000;
    int64_t mins = totalSec / 60;
    int64_t secs = totalSec % 60;
    wchar_t buf[32];
    if (leadingMinus) {
        _snwprintf_s(buf, _TRUNCATE, L"-%02lld:%02lld", mins, secs);
    } else {
        _snwprintf_s(buf, _TRUNCATE, L"%02lld:%02lld", mins, secs);
    }
    return buf;
}

// Builds a mathematically tangent circular-arc rounded triangle (vertices in CW order in Y-down coords).
void AddRoundedTriangleToSink(
    ID2D1GeometrySink* sink,
    const std::array<D2D1_POINT_2F, 3>& pts,
    float radius
) {
    auto sub = [](D2D1_POINT_2F a, D2D1_POINT_2F b) -> D2D1_POINT_2F {
        return D2D1::Point2F(a.x - b.x, a.y - b.y);
    };
    auto len = [](D2D1_POINT_2F v) -> float {
        return std::sqrt(v.x * v.x + v.y * v.y);
    };

    D2D1_POINT_2F arcStart[3]{};
    D2D1_POINT_2F arcEnd[3]{};
    float arcR[3]{};

    for (int i = 0; i < 3; ++i) {
        const D2D1_POINT_2F pPrev = pts[(i + 2) % 3];
        const D2D1_POINT_2F pCurr = pts[i];
        const D2D1_POINT_2F pNext = pts[(i + 1) % 3];

        D2D1_POINT_2F v1 = sub(pPrev, pCurr);
        D2D1_POINT_2F v2 = sub(pNext, pCurr);
        float l1 = std::max(len(v1), 1e-4f);
        float l2 = std::max(len(v2), 1e-4f);
        D2D1_POINT_2F u1 = D2D1::Point2F(v1.x / l1, v1.y / l1);
        D2D1_POINT_2F u2 = D2D1::Point2F(v2.x / l2, v2.y / l2);

        float dot = std::clamp(u1.x * u2.x + u1.y * u2.y, -0.9999f, 0.9999f);
        float halfAngle = std::acos(dot) * 0.5f;
        float tanHalf = std::max(std::tan(halfAngle), 1e-4f);

        float d = radius / tanHalf;
        float maxD = 0.46f * std::min(l1, l2);
        if (d > maxD) {
            d = maxD;
        }
        arcR[i] = d * tanHalf;
        arcStart[i] = D2D1::Point2F(pCurr.x + u1.x * d, pCurr.y + u1.y * d);
        arcEnd[i] = D2D1::Point2F(pCurr.x + u2.x * d, pCurr.y + u2.y * d);
    }

    sink->BeginFigure(arcStart[0], D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 0; i < 3; ++i) {
        if (i > 0) {
            sink->AddLine(arcStart[i]);
        }
        D2D1_ARC_SEGMENT arc{};
        arc.point = arcEnd[i];
        arc.size = D2D1::SizeF(arcR[i], arcR[i]);
        arc.rotationAngle = 0.0f;
        arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
        arc.arcSize = D2D1_ARC_SIZE_SMALL;
        sink->AddArc(arc);
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

// Builds a mathematically tangent circular-arc rounded 4-vertex convex polygon
// with independent per-vertex corner radii (CW order in Y-down coordinates).
void AddRoundedQuadToSink(
    ID2D1GeometrySink* sink,
    const std::array<D2D1_POINT_2F, 4>& pts,
    const std::array<float, 4>& radii
) {
    auto sub = [](D2D1_POINT_2F a, D2D1_POINT_2F b) -> D2D1_POINT_2F {
        return D2D1::Point2F(a.x - b.x, a.y - b.y);
    };
    auto len = [](D2D1_POINT_2F v) -> float {
        return std::sqrt(v.x * v.x + v.y * v.y);
    };

    D2D1_POINT_2F arcStart[4]{};
    D2D1_POINT_2F arcEnd[4]{};
    float arcR[4]{};

    for (int i = 0; i < 4; ++i) {
        const D2D1_POINT_2F pPrev = pts[(i + 3) % 4];
        const D2D1_POINT_2F pCurr = pts[i];
        const D2D1_POINT_2F pNext = pts[(i + 1) % 4];

        if (radii[i] <= 0.01f) {
            arcStart[i] = pCurr;
            arcEnd[i] = pCurr;
            arcR[i] = 0.0f;
            continue;
        }

        D2D1_POINT_2F v1 = sub(pPrev, pCurr);
        D2D1_POINT_2F v2 = sub(pNext, pCurr);
        float l1 = std::max(len(v1), 1e-4f);
        float l2 = std::max(len(v2), 1e-4f);
        D2D1_POINT_2F u1 = D2D1::Point2F(v1.x / l1, v1.y / l1);
        D2D1_POINT_2F u2 = D2D1::Point2F(v2.x / l2, v2.y / l2);

        float dot = std::clamp(u1.x * u2.x + u1.y * u2.y, -0.9999f, 0.9999f);
        float halfAngle = std::acos(dot) * 0.5f;
        float tanHalf = std::max(std::tan(halfAngle), 1e-4f);

        float d = radii[i] / tanHalf;
        float maxD = 0.499f * std::min(l1, l2);
        if (d > maxD) {
            d = maxD;
        }
        arcR[i] = d * tanHalf;
        arcStart[i] = D2D1::Point2F(pCurr.x + u1.x * d, pCurr.y + u1.y * d);
        arcEnd[i] = D2D1::Point2F(pCurr.x + u2.x * d, pCurr.y + u2.y * d);
    }

    sink->BeginFigure(arcStart[0], D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            D2D1_POINT_2F d = sub(arcStart[i], arcEnd[i - 1]);
            if (d.x * d.x + d.y * d.y > 1e-6f) {
                sink->AddLine(arcStart[i]);
            }
        }
        if (arcR[i] > 0.01f) {
            D2D1_ARC_SEGMENT arc{};
            arc.point = arcEnd[i];
            arc.size = D2D1::SizeF(arcR[i], arcR[i]);
            arc.rotationAngle = 0.0f;
            arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            arc.arcSize = D2D1_ARC_SIZE_SMALL;
            sink->AddArc(arc);
        }
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

// Crisp Apple SF Symbols play.fill: balanced iOS corner chamfer, strictly center-symmetric
void DrawIosPlayIcon(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    float cx,
    float cy,
    ID2D1Brush* brush
) {
    constexpr float kH = 22.0f;
    constexpr float kW = 18.6f;
    constexpr float kR = 1.95f;

    const float left = cx - kW * 0.5f;
    const float right = cx + kW * 0.5f;
    const float top = cy - kH * 0.5f;
    const float bottom = cy + kH * 0.5f;

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        AddRoundedTriangleToSink(sink.Get(), {
            D2D1::Point2F(left, top),
            D2D1::Point2F(right, cy),
            D2D1::Point2F(left, bottom)
        }, kR);
        if (SUCCEEDED(sink->Close())) {
            dc->FillGeometry(geo.Get(), brush);
        }
    }
}

// Crisp Apple SF Symbols pause.fill: balanced iOS vertical bars
void DrawIosPauseIcon(
    ID2D1DeviceContext* dc,
    float cx,
    float cy,
    ID2D1Brush* brush
) {
    constexpr float kH = 21.0f;
    constexpr float kBarW = 5.7f;
    constexpr float kGap = 5.1f;
    constexpr float kR = 1.75f;

    const float halfSpan = kBarW + kGap * 0.5f;
    const float y0 = cy - kH * 0.5f;
    const float y1 = cy + kH * 0.5f;

    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - halfSpan, y0, cx - kGap * 0.5f, y1), kR, kR), brush);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + kGap * 0.5f, y0, cx + halfSpan, y1), kR, kR), brush);
}

// Seamless true vector morphing between Play (morph = 0) and Pause (morph = 1).
// Uses exact tangent-truncated Play nose geometry so curvature stays continuous at t -> 0
// with zero hairline seam and zero corner pop across the entire transition.
void DrawIosPlayPauseMorph(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    float cx,
    float cy,
    float rawMorph,
    ID2D1Brush* brush
) {
    if (rawMorph <= 0.001f) {
        DrawIosPlayIcon(factory, dc, cx, cy, brush);
        return;
    }
    if (rawMorph >= 0.999f && rawMorph <= 1.001f) {
        DrawIosPauseIcon(dc, cx, cy, brush);
        return;
    }

    // Allow tiny physical bar overshoot past 1.0 while preventing negative split inversion below 0.0
    const float t = std::clamp(rawMorph, 0.0f, 1.05f);
    const float tClamped = std::clamp(rawMorph, 0.0f, 1.0f);

    auto lerp = [](float a, float b, float s) -> float { return a + (b - a) * s; };
    auto lerpPt = [&](D2D1_POINT_2F a, D2D1_POINT_2F b, float s) -> D2D1_POINT_2F {
        return D2D1::Point2F(lerp(a.x, b.x, s), lerp(a.y, b.y, s));
    };
    auto smoothstep = [](float e0, float e1, float v) -> float {
        float u = std::clamp((v - e0) / (e1 - e0), 0.0f, 1.0f);
        return u * u * (3.0f - 2.0f * u);
    };

    // Play (t = 0) exact geometry: kH=22, kW=18.6, kR=1.95
    constexpr float kPlayH2 = 11.0f;
    constexpr float kPlayW2 = 9.3f;
    constexpr float kPlayR = 1.95f;
    // Rightmost vertical tangent of the Play tip arc (radius kPlayR tangent to both slopes)
    // hyp = sqrt(18.6^2 + 11^2) = 21.609257; sinA = 11/hyp = 0.509041
    // nosePullback = kPlayR * (1/sinA - 1) = 1.880726; noseY = nosePullback * (11/18.6) = 1.112257
    constexpr float kNoseX = kPlayW2 - 1.880726f;
    constexpr float kNoseY = 1.112257f;

    // Pause (t = 1) exact geometry: kH=21, kBarW=5.7, kGap=5.1, kR=1.75
    constexpr float kPauseH2 = 10.5f;
    constexpr float kPauseInner = 2.55f;
    constexpr float kPauseOuter = 8.25f;
    constexpr float kPauseR = 1.75f;

    // Tiny subpixel overlap strictly along the exact Play triangle hypotenuse while halves are fused
    const float seamOverlap = 0.35f * (1.0f - smoothstep(0.0f, 0.10f, tClamped));
    auto playSlopeHalfH = [](float dxFromCenter) -> float {
        return kPlayH2 * (kPlayW2 - dxFromCenter) / (2.0f * kPlayW2);
    };
    const float leftInnerHalfH = playSlopeHalfH(+seamOverlap);
    const float rightInnerHalfH = playSlopeHalfH(-seamOverlap);

    // Left piece: Play left trapezoid -> Pause left vertical bar
    const std::array<D2D1_POINT_2F, 4> playL = {
        D2D1::Point2F(cx - kPlayW2, cy - kPlayH2),
        D2D1::Point2F(cx + seamOverlap, cy - leftInnerHalfH),
        D2D1::Point2F(cx + seamOverlap, cy + leftInnerHalfH),
        D2D1::Point2F(cx - kPlayW2, cy + kPlayH2)
    };
    const std::array<D2D1_POINT_2F, 4> pauseL = {
        D2D1::Point2F(cx - kPauseOuter, cy - kPauseH2),
        D2D1::Point2F(cx - kPauseInner, cy - kPauseH2),
        D2D1::Point2F(cx - kPauseInner, cy + kPauseH2),
        D2D1::Point2F(cx - kPauseOuter, cy + kPauseH2)
    };

    // Right piece: Play right truncated triangle -> Pause right vertical bar
    const std::array<D2D1_POINT_2F, 4> playR = {
        D2D1::Point2F(cx - seamOverlap, cy - rightInnerHalfH),
        D2D1::Point2F(cx + kNoseX, cy - kNoseY),
        D2D1::Point2F(cx + kNoseX, cy + kNoseY),
        D2D1::Point2F(cx - seamOverlap, cy + rightInnerHalfH)
    };
    const std::array<D2D1_POINT_2F, 4> pauseR = {
        D2D1::Point2F(cx + kPauseInner, cy - kPauseH2),
        D2D1::Point2F(cx + kPauseOuter, cy - kPauseH2),
        D2D1::Point2F(cx + kPauseOuter, cy + kPauseH2),
        D2D1::Point2F(cx + kPauseInner, cy + kPauseH2)
    };

    std::array<D2D1_POINT_2F, 4> curL{};
    std::array<D2D1_POINT_2F, 4> curR{};
    for (int i = 0; i < 4; ++i) {
        curL[i] = lerpPt(playL[i], pauseL[i], t);
        curR[i] = lerpPt(playR[i], pauseR[i], t);
    }

    // Outer corners smoothly transition 2.3 -> 2.05; inner seam corners bloom 0 -> 2.05 as gap opens
    const float outerR = lerp(kPlayR, kPauseR, tClamped);
    const float innerR = kPauseR * smoothstep(0.06f, 0.52f, tClamped);

    const std::array<float, 4> radL = { outerR, innerR, innerR, outerR };
    const std::array<float, 4> radR = { innerR, outerR, outerR, innerR };

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        AddRoundedQuadToSink(sink.Get(), curL, radL);
        AddRoundedQuadToSink(sink.Get(), curR, radR);
        if (SUCCEEDED(sink->Close())) {
            dc->FillGeometry(geo.Get(), brush);
        }
    }
}

// Crisp Apple SF Symbols backward.fill (dir = -1) / forward.fill (dir = +1):
// dual solid triangles with balanced iOS corner chamfer, exact center symmetry
void DrawIosSkipIcon(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    float cx,
    float cy,
    int dir,
    ID2D1Brush* brush
) {
    constexpr float kH = 16.0f;
    constexpr float kTriW = 13.5f;
    constexpr float kStep = 12.5f;
    constexpr float kR = 1.48f;
    constexpr float kTotalW = kTriW + kStep;

    const float leftEdge = cx - kTotalW * 0.5f;
    const float top = cy - kH * 0.5f;
    const float bottom = cy + kH * 0.5f;

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        for (int i = 0; i < 2; ++i) {
            const float x0 = leftEdge + i * kStep;
            const float x1 = x0 + kTriW;
            if (dir < 0) {
                AddRoundedTriangleToSink(sink.Get(), {
                    D2D1::Point2F(x1, top),
                    D2D1::Point2F(x1, bottom),
                    D2D1::Point2F(x0, cy)
                }, kR);
            } else {
                AddRoundedTriangleToSink(sink.Get(), {
                    D2D1::Point2F(x0, top),
                    D2D1::Point2F(x1, cy),
                    D2D1::Point2F(x0, bottom)
                }, kR);
            }
        }
        if (SUCCEEDED(sink->Close())) {
            dc->FillGeometry(geo.Get(), brush);
        }
    }
}

void AddSpeechBubblePath(
    ID2D1GeometrySink* sink,
    float l,
    float t,
    float r,
    float b,
    float rad,
    bool tailOnLeft
) {
    sink->BeginFigure(D2D1::Point2F(l + rad, t), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(r - rad, t));
    sink->AddArc(D2D1::ArcSegment(
        D2D1::Point2F(r, t + rad), D2D1::SizeF(rad, rad), 0.0f,
        D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    sink->AddLine(D2D1::Point2F(r, b - rad));
    sink->AddArc(D2D1::ArcSegment(
        D2D1::Point2F(r - rad, b), D2D1::SizeF(rad, rad), 0.0f,
        D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));

    if (!tailOnLeft) {
        // Right bubble curved speech tail pointing down-right (1:1 Apple Translate)
        sink->AddLine(D2D1::Point2F(r - 3.0f, b));
        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(r - 2.3f, b + 2.4f),
            D2D1::Point2F(r - 1.9f, b + 2.9f)));
        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(r - 3.8f, b + 2.6f),
            D2D1::Point2F(r - 6.0f, b)));
    } else {
        // Left bubble curved speech tail pointing down-left (1:1 Apple Translate)
        sink->AddLine(D2D1::Point2F(l + 6.0f, b));
        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(l + 3.8f, b + 2.6f),
            D2D1::Point2F(l + 1.9f, b + 2.9f)));
        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(l + 2.3f, b + 2.4f),
            D2D1::Point2F(l + 3.0f, b)));
    }

    sink->AddLine(D2D1::Point2F(l + rad, b));
    sink->AddArc(D2D1::ArcSegment(
        D2D1::Point2F(l, b - rad), D2D1::SizeF(rad, rad), 0.0f,
        D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    sink->AddLine(D2D1::Point2F(l, t + rad));
    sink->AddArc(D2D1::ArcSegment(
        D2D1::Point2F(l + rad, t), D2D1::SizeF(rad, rad), 0.0f,
        D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

// 1:1 Direct2D boolean vector replica of Apple SF Symbols `translate` (Image 1):
// hollow left bubble with "A" + foreground solid right bubble with punched-out "文"
// and a crisp separation cutout between them so both states render seamlessly on any backdrop.
void DrawIosTranslateIcon(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    float scale,
    ID2D1Brush* brush
) {
    if (!factory || !dc || !brush) return;
    constexpr float kTol = 0.02f;

    auto makeBubble = [&](float l, float t, float r, float b, float rad, bool tailOnLeft) -> Microsoft::WRL::ComPtr<ID2D1PathGeometry> {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> g;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> s;
        if (FAILED(factory->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) return nullptr;
        s->SetFillMode(D2D1_FILL_MODE_WINDING);
        AddSpeechBubblePath(s.Get(), l, t, r, b, rad, tailOnLeft);
        return SUCCEEDED(s->Close()) ? g : nullptr;
    };

    auto combine = [&](ID2D1Geometry* a, ID2D1Geometry* b, D2D1_COMBINE_MODE mode) -> Microsoft::WRL::ComPtr<ID2D1PathGeometry> {
        if (!a || !b) return nullptr;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> out;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> s;
        if (FAILED(factory->CreatePathGeometry(&out)) || FAILED(out->Open(&s))) return nullptr;
        const HRESULT hr = a->CombineWithGeometry(b, mode, nullptr, kTol, s.Get());
        return (SUCCEEDED(hr) && SUCCEEDED(s->Close())) ? out : nullptr;
    };

    auto widen = [&](ID2D1Geometry* g, float w) -> Microsoft::WRL::ComPtr<ID2D1PathGeometry> {
        if (!g) return nullptr;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> out;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> s;
        if (FAILED(factory->CreatePathGeometry(&out)) || FAILED(out->Open(&s))) return nullptr;
        s->SetFillMode(D2D1_FILL_MODE_WINDING);
        const HRESULT hr = g->Widen(w, roundCap, nullptr, kTol, s.Get());
        return (SUCCEEDED(hr) && SUCCEEDED(s->Close())) ? out : nullptr;
    };

    // Normalized coordinates centered at (0, 0), spanning ~[-10.4..+10.4] x [-8.4..+10.4]
    auto leftBubble = makeBubble(-10.0f, -8.2f, 2.4f, 0.9f, 2.5f, true);
    auto rightBubble = makeBubble(-2.1f, -2.0f, 10.3f, 7.1f, 2.5f, false);
    if (!leftBubble || !rightBubble) return;

    // 1. Hollow left bubble outline, cleanly sliced where foreground right bubble + gap overlaps
    auto leftOutline = widen(leftBubble.Get(), 1.65f);
    auto rightGap = combine(rightBubble.Get(), widen(rightBubble.Get(), 2.5f).Get(), D2D1_COMBINE_MODE_UNION);
    auto leftTrimmed = combine(leftOutline.Get(), rightGap.Get(), D2D1_COMBINE_MODE_EXCLUDE);

    // 2. Bold vector "A" centered inside left bubble (-4.1, -3.6)
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> glyphAPath;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> aSink;
    if (SUCCEEDED(factory->CreatePathGeometry(&glyphAPath)) && SUCCEEDED(glyphAPath->Open(&aSink))) {
        aSink->BeginFigure(D2D1::Point2F(-6.0f, -1.6f), D2D1_FIGURE_BEGIN_HOLLOW);
        aSink->AddLine(D2D1::Point2F(-4.15f, -5.85f));
        aSink->AddLine(D2D1::Point2F(-2.3f, -1.6f));
        aSink->EndFigure(D2D1_FIGURE_END_OPEN);
        aSink->BeginFigure(D2D1::Point2F(-5.35f, -2.95f), D2D1_FIGURE_BEGIN_HOLLOW);
        aSink->AddLine(D2D1::Point2F(-2.95f, -2.95f));
        aSink->EndFigure(D2D1_FIGURE_END_OPEN);
        aSink->Close();
    }
    auto glyphA = combine(widen(glyphAPath.Get(), 1.38f).Get(), rightGap.Get(), D2D1_COMBINE_MODE_EXCLUDE);

    // 3. Vector "文" punched transparently through the solid foreground right bubble (+4.1, +2.55)
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> wenPath;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> wSink;
    if (SUCCEEDED(factory->CreatePathGeometry(&wenPath)) && SUCCEEDED(wenPath->Open(&wSink))) {
        // Top vertical dot
        wSink->BeginFigure(D2D1::Point2F(4.1f, -0.45f), D2D1_FIGURE_BEGIN_HOLLOW);
        wSink->AddLine(D2D1::Point2F(4.1f, 0.70f));
        wSink->EndFigure(D2D1_FIGURE_END_OPEN);
        // Horizontal bar
        wSink->BeginFigure(D2D1::Point2F(1.45f, 0.85f), D2D1_FIGURE_BEGIN_HOLLOW);
        wSink->AddLine(D2D1::Point2F(6.75f, 0.85f));
        wSink->EndFigure(D2D1_FIGURE_END_OPEN);
        // Left sweep stroke (pie)
        wSink->BeginFigure(D2D1::Point2F(5.75f, 0.95f), D2D1_FIGURE_BEGIN_HOLLOW);
        wSink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(4.55f, 3.85f),
            D2D1::Point2F(1.65f, 5.15f)));
        wSink->EndFigure(D2D1_FIGURE_END_OPEN);
        // Right sweep stroke (na)
        wSink->BeginFigure(D2D1::Point2F(2.45f, 0.95f), D2D1_FIGURE_BEGIN_HOLLOW);
        wSink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(3.65f, 3.85f),
            D2D1::Point2F(6.55f, 5.15f)));
        wSink->EndFigure(D2D1_FIGURE_END_OPEN);
        wSink->Close();
    }
    auto wenCut = widen(wenPath.Get(), 1.32f);
    auto rightCarved = combine(rightBubble.Get(), wenCut.Get(), D2D1_COMBINE_MODE_EXCLUDE);

    D2D1_MATRIX_3X2_F saved{};
    dc->GetTransform(&saved);
    dc->SetTransform(
        D2D1::Matrix3x2F::Scale(scale, scale) *
        D2D1::Matrix3x2F::Translation(cx, cy) *
        saved
    );
    if (leftTrimmed) dc->FillGeometry(leftTrimmed.Get(), brush);
    if (glyphA) dc->FillGeometry(glyphA.Get(), brush);
    if (rightCarved) dc->FillGeometry(rightCarved.Get(), brush);
    dc->SetTransform(saved);
}

// Crisp 1:1 Apple SF Symbols airplayaudio icon:
// 3 concentric open-bottom arcs + centered solid rounded-base upward triangle.
void DrawIosAirPlayIcon(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    float scale,
    ID2D1Brush* brush
) {
    if (!factory || !dc || !brush) return;
    constexpr float kDegToRad = 3.14159265f / 180.0f;
    const float arcCy = cy - 0.85f * scale;
    const float strokeW = std::max(1.1f, 1.48f * scale);

    static constexpr float kRadii[3] = { 3.15f, 5.55f, 7.95f };
    // Start bottom-left (138 deg), sweep clockwise over top (270 deg) to bottom-right (42 deg)
    constexpr float kStartAng = 138.0f * kDegToRad;
    constexpr float kEndAng = 42.0f * kDegToRad;

    for (int i = 0; i < 3; ++i) {
        const float r = kRadii[i] * scale;
        const D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(kStartAng) * r, arcCy + std::sin(kStartAng) * r);
        const D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(kEndAng) * r, arcCy + std::sin(kEndAng) * r);

        Microsoft::WRL::ComPtr<ID2D1PathGeometry> arcGeo;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&arcGeo)) && SUCCEEDED(arcGeo->Open(&sink))) {
            sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
            D2D1_ARC_SEGMENT seg{};
            seg.point = p1;
            seg.size = D2D1::SizeF(r, r);
            seg.rotationAngle = 0.0f;
            seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            seg.arcSize = D2D1_ARC_SIZE_LARGE;
            sink->AddArc(seg);
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                dc->DrawGeometry(arcGeo.Get(), brush, strokeW, roundCap);
            }
        }
    }

    // Solid upward-pointing triangle anchored cleanly in the bottom notch opening
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> triGeo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> triSink;
    if (SUCCEEDED(factory->CreatePathGeometry(&triGeo)) && SUCCEEDED(triGeo->Open(&triSink))) {
        triSink->SetFillMode(D2D1_FILL_MODE_WINDING);
        AddRoundedTriangleToSink(triSink.Get(), {
            D2D1::Point2F(cx, arcCy + 1.55f * scale),
            D2D1::Point2F(cx + 4.35f * scale, arcCy + 7.25f * scale),
            D2D1::Point2F(cx - 4.35f * scale, arcCy + 7.25f * scale)
        }, 0.80f * scale);
        if (SUCCEEDED(triSink->Close())) {
            dc->FillGeometry(triGeo.Get(), brush);
        }
    }
}

void DrawAudioDeviceIcon(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    AudioDeviceKind kind,
    float cx,
    float cy,
    ID2D1Brush* brush
) {
    if (!factory || !dc || !brush) return;

    switch (kind) {
    case AudioDeviceKind::Headphones: {
        // Headband arch
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> arch;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&arch)) && SUCCEEDED(arch->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(cx - 4.6f, cy + 0.6f), D2D1_FIGURE_BEGIN_HOLLOW);
            D2D1_ARC_SEGMENT seg{};
            seg.point = D2D1::Point2F(cx + 4.6f, cy + 0.6f);
            seg.size = D2D1::SizeF(4.6f, 4.9f);
            seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            seg.arcSize = D2D1_ARC_SIZE_SMALL;
            sink->AddArc(seg);
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                dc->DrawGeometry(arch.Get(), brush, 1.35f, roundCap);
            }
        }
        // Dual rounded earcups
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.6f, cy - 0.1f, cx - 3.3f, cy + 4.6f), 1.1f, 1.1f), brush);
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 3.3f, cy - 0.1f, cx + 5.6f, cy + 4.6f), 1.1f, 1.1f), brush);
        break;
    }
    case AudioDeviceKind::Bluetooth: {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> bt;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&bt)) && SUCCEEDED(bt->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(cx - 2.6f, cy - 2.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(cx + 2.8f, cy + 2.3f));
            sink->AddLine(D2D1::Point2F(cx, cy + 4.9f));
            sink->AddLine(D2D1::Point2F(cx, cy - 4.9f));
            sink->AddLine(D2D1::Point2F(cx + 2.8f, cy - 2.3f));
            sink->AddLine(D2D1::Point2F(cx - 2.6f, cy + 2.4f));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                dc->DrawGeometry(bt.Get(), brush, 1.25f, roundCap);
            }
        }
        break;
    }
    case AudioDeviceKind::Monitor: {
        dc->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 5.5f, cy - 4.2f, cx + 5.5f, cy + 2.4f), 1.4f, 1.4f),
            brush, 1.25f, roundCap
        );
        dc->DrawLine(D2D1::Point2F(cx, cy + 2.4f), D2D1::Point2F(cx, cy + 4.6f), brush, 1.25f, roundCap);
        dc->DrawLine(D2D1::Point2F(cx - 2.6f, cy + 4.6f), D2D1::Point2F(cx + 2.6f, cy + 4.6f), brush, 1.25f, roundCap);
        break;
    }
    case AudioDeviceKind::Speaker:
    case AudioDeviceKind::Generic:
    default: {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> spk;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&spk)) && SUCCEEDED(spk->Open(&sink))) {
            sink->SetFillMode(D2D1_FILL_MODE_WINDING);
            sink->BeginFigure(D2D1::Point2F(cx - 4.6f, cy - 1.9f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx - 2.0f, cy - 1.9f));
            sink->AddLine(D2D1::Point2F(cx + 1.0f, cy - 4.3f));
            sink->AddLine(D2D1::Point2F(cx + 1.0f, cy + 4.3f));
            sink->AddLine(D2D1::Point2F(cx - 2.0f, cy + 1.9f));
            sink->AddLine(D2D1::Point2F(cx - 4.6f, cy + 1.9f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sink->Close())) {
                dc->FillGeometry(spk.Get(), brush);
            }
        }
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> wv;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> wSink;
        if (SUCCEEDED(factory->CreatePathGeometry(&wv)) && SUCCEEDED(wv->Open(&wSink))) {
            constexpr float kAng = 0.62f;
            const float r = 3.2f;
            wSink->BeginFigure(D2D1::Point2F(cx + 1.4f + std::cos(-kAng) * r, cy + std::sin(-kAng) * r), D2D1_FIGURE_BEGIN_HOLLOW);
            D2D1_ARC_SEGMENT seg{};
            seg.point = D2D1::Point2F(cx + 1.4f + std::cos(kAng) * r, cy + std::sin(kAng) * r);
            seg.size = D2D1::SizeF(r, r);
            seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            seg.arcSize = D2D1_ARC_SIZE_SMALL;
            wSink->AddArc(seg);
            wSink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(wSink->Close())) {
                dc->DrawGeometry(wv.Get(), brush, 1.25f, roundCap);
            }
        }
        break;
    }
    }
}

void DrawIosCheckmark(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    ID2D1Brush* brush
) {
    if (!factory || !dc || !brush) return;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        sink->BeginFigure(D2D1::Point2F(cx - 4.0f, cy + 0.1f), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(D2D1::Point2F(cx - 1.2f, cy + 3.0f));
        sink->AddLine(D2D1::Point2F(cx + 4.3f, cy - 3.0f));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sink->Close())) {
            dc->DrawGeometry(geo.Get(), brush, 1.75f, roundCap);
        }
    }
}

Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> CreatePickerVignetteBrush(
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

float LerpF(float a, float b, float t) {
    return a + (b - a) * t;
}

float SmoothstepF(float e0, float e1, float v) {
    const float u = std::clamp((v - e0) / std::max(e1 - e0, 1e-4f), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

constexpr float kPickerHeaderH = 26.0f;
constexpr float kPickerRowH = 28.0f;
constexpr float kPickerRowGap = 4.0f;
constexpr float kPickerPadY = 2.0f;

void DrawFittedGlyphBitmap(
    ID2D1DeviceContext* dc,
    ID2D1Bitmap1* bmp,
    float cx,
    float cy,
    float maxW,
    float maxH,
    float alpha
) {
    if (!dc || !bmp || alpha <= 0.002f) return;
    const D2D1_SIZE_F sz = bmp->GetSize();
    if (sz.width <= 0.0f || sz.height <= 0.0f) return;
    const float scale = std::min(maxW / sz.width, maxH / sz.height);
    const float dw = sz.width * scale;
    const float dh = sz.height * scale;
    const D2D1_RECT_F dst = D2D1::RectF(cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f);
    dc->DrawBitmap(bmp, dst, std::clamp(alpha, 0.0f, 1.0f), D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
}

// Embedded Apple SF Symbols PNG glyphs (white-tinted via WIC) inside iOS battery rings,
// keeping sleek vector laptopcomputer matching Image 2 and Bluetooth fallback.
void DrawBatteryDeviceGlyph(
    Renderer& renderer,
    ID2D1StrokeStyle* roundCap,
    BatteryDeviceKind kind,
    float cx,
    float cy,
    float alpha
) {
    auto* factory = renderer.D2DFactory();
    auto* dc = renderer.DC();
    if (!factory || !dc || alpha <= 0.002f) return;

    GlyphIcon icon = GlyphIcon::Count;
    float maxW = 16.0f;
    float maxH = 16.0f;
    switch (kind) {
    case BatteryDeviceKind::Headphones:
        icon = GlyphIcon::Headphones;
        maxW = 16.6f;
        maxH = 17.2f;
        break;
    case BatteryDeviceKind::Earbuds:
        icon = GlyphIcon::Earbuds;
        maxW = 18.2f;
        maxH = 15.2f;
        break;
    case BatteryDeviceKind::Mouse:
        icon = GlyphIcon::Mouse;
        maxW = 14.2f;
        maxH = 16.8f;
        break;
    case BatteryDeviceKind::Keyboard:
        icon = GlyphIcon::Keyboard;
        maxW = 18.6f;
        maxH = 14.2f;
        break;
    case BatteryDeviceKind::Gamepad:
        icon = GlyphIcon::Gamepad;
        maxW = 18.6f;
        maxH = 14.8f;
        break;
    case BatteryDeviceKind::Phone:
        icon = GlyphIcon::Phone;
        maxW = 14.2f;
        maxH = 16.8f;
        break;
    default:
        break;
    }

    if (icon != GlyphIcon::Count) {
        if (ID2D1Bitmap1* bmp = renderer.GetGlyphBitmap(icon)) {
            DrawFittedGlyphBitmap(dc, bmp, cx, cy, maxW, maxH, alpha);
            return;
        }
    }

    auto brush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, std::clamp(alpha, 0.0f, 1.0f)));
    if (!brush) return;

    switch (kind) {
    case BatteryDeviceKind::Laptop: {
        // 1:1 macOS SF Symbol laptopcomputer: top-rounded hollow screen bezel flush on solid rounded base
        constexpr float kScreenHalfW = 6.2f;
        constexpr float kScreenTop = -5.0f;
        constexpr float kBaseY = 4.4f;
        constexpr float kTopR = 1.65f;
        constexpr float kBaseHalfW = 9.0f;

        Microsoft::WRL::ComPtr<ID2D1PathGeometry> lid;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&lid)) && SUCCEEDED(lid->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(cx - kScreenHalfW, cy + kBaseY), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(cx - kScreenHalfW, cy + kScreenTop + kTopR));
            D2D1_ARC_SEGMENT tl{};
            tl.point = D2D1::Point2F(cx - kScreenHalfW + kTopR, cy + kScreenTop);
            tl.size = D2D1::SizeF(kTopR, kTopR);
            tl.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            tl.arcSize = D2D1_ARC_SIZE_SMALL;
            sink->AddArc(tl);
            sink->AddLine(D2D1::Point2F(cx + kScreenHalfW - kTopR, cy + kScreenTop));
            D2D1_ARC_SEGMENT tr{};
            tr.point = D2D1::Point2F(cx + kScreenHalfW, cy + kScreenTop + kTopR);
            tr.size = D2D1::SizeF(kTopR, kTopR);
            tr.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            tr.arcSize = D2D1_ARC_SIZE_SMALL;
            sink->AddArc(tr);
            sink->AddLine(D2D1::Point2F(cx + kScreenHalfW, cy + kBaseY));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                dc->DrawGeometry(lid.Get(), brush.Get(), 1.65f, roundCap);
            }
        }
        dc->DrawLine(
            D2D1::Point2F(cx - kBaseHalfW, cy + kBaseY),
            D2D1::Point2F(cx + kBaseHalfW, cy + kBaseY),
            brush.Get(), 1.85f, roundCap
        );
        break;
    }
    case BatteryDeviceKind::Bluetooth:
    default: {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> bt;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&bt)) && SUCCEEDED(bt->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(cx - 3.4f, cy - 3.0f), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(cx + 3.6f, cy + 2.8f));
            sink->AddLine(D2D1::Point2F(cx, cy + 6.0f));
            sink->AddLine(D2D1::Point2F(cx, cy - 6.0f));
            sink->AddLine(D2D1::Point2F(cx + 3.6f, cy - 2.8f));
            sink->AddLine(D2D1::Point2F(cx - 3.4f, cy + 3.0f));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                dc->DrawGeometry(bt.Get(), brush.Get(), 1.55f, roundCap);
            }
        }
        break;
    }
    }
}

void DrawRingArcSegment(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    float r,
    float startDeg,
    float sweepDeg,
    float strokeW,
    ID2D1Brush* brush
) {
    if (!factory || !dc || !brush || sweepDeg <= 0.5f) return;
    if (sweepDeg >= 359.5f) {
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush, strokeW);
        return;
    }
    constexpr float kDeg = 3.14159265f / 180.0f;
    const float a0 = startDeg * kDeg;
    const float a1 = (startDeg + sweepDeg) * kDeg;
    const D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(a0) * r, cy + std::sin(a0) * r);
    const D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(a1) * r, cy + std::sin(a1) * r);

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
        D2D1_ARC_SEGMENT seg{};
        seg.point = p1;
        seg.size = D2D1::SizeF(r, r);
        seg.rotationAngle = 0.0f;
        seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
        seg.arcSize = (sweepDeg > 180.0f) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
        sink->AddArc(seg);
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sink->Close())) {
            dc->DrawGeometry(geo.Get(), brush, strokeW, roundCap);
        }
    }
}

void DrawIosLightningBolt(
    ID2D1Factory1* factory,
    ID2D1DeviceContext* dc,
    float cx,
    float cy,
    float h,
    ID2D1Brush* brush
) {
    if (!factory || !dc || !brush) return;
    const float s = h / 12.0f;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        // Classic crisp Apple charging bolt silhouette
        sink->BeginFigure(D2D1::Point2F(cx + 1.4f * s, cy - 6.0f * s), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(cx - 4.1f * s, cy + 0.7f * s));
        sink->AddLine(D2D1::Point2F(cx - 0.1f * s, cy + 0.7f * s));
        sink->AddLine(D2D1::Point2F(cx - 1.4f * s, cy + 6.0f * s));
        sink->AddLine(D2D1::Point2F(cx + 4.1f * s, cy - 0.7f * s));
        sink->AddLine(D2D1::Point2F(cx + 0.1f * s, cy - 0.7f * s));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(sink->Close())) {
            dc->FillGeometry(geo.Get(), brush);
        }
    }
}

void DrawIosBatteryRing(
    Renderer& renderer,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    float ringR,
    float strokeW,
    const BatteryDeviceInfo* dev,
    float hoverMix,
    float alpha
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    const auto& fonts = renderer.Fonts();
    if (!dc || !factory) return;

    // Empty ring slot (matching Image 2 bottom row: subtle clean translucent ring, zero icon)
    if (!dev) {
        dc->DrawEllipse(
            D2D1::Ellipse(D2D1::Point2F(cx, cy), ringR, ringR),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.17f * alpha)).Get(),
            strokeW
        );
        return;
    }

    const float h = std::clamp(hoverMix, 0.0f, 1.0f);
    const float hEase = SmoothstepF(0.0f, 1.0f, h);
    const float midBlur = std::sin(h * 3.14159265f);

    D2D1_MATRIX_3X2_F savedRing{};
    dc->GetTransform(&savedRing);
    const float ringScale = 1.0f + 0.055f * hEase;
    const D2D1_MATRIX_3X2_F ringTransform = (ringScale > 1.0005f)
        ? (D2D1::Matrix3x2F::Scale(ringScale, ringScale, D2D1::Point2F(cx, cy)) * savedRing)
        : savedRing;
    dc->SetTransform(ringTransform);

    // Subtle tactile highlight disk inside the ring on hover
    if (hEase > 0.005f) {
        const float innerR = std::max(1.0f, ringR - strokeW * 0.52f);
        dc->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(cx, cy), innerR, innerR),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.075f * hEase * alpha)).Get()
        );
    }

    const float pct = std::clamp(static_cast<float>(dev->percent), 0.0f, 100.0f) / 100.0f;
    const D2D1_COLOR_F iosGreen = D2D1::ColorF(48.0f / 255.0f, 209.0f / 255.0f, 88.0f / 255.0f, 0.98f * alpha); // #30D158
    const D2D1_COLOR_F iosRed = D2D1::ColorF(1.0f, 69.0f / 255.0f, 58.0f / 255.0f, 0.98f * alpha);            // #FF453A
    const D2D1_COLOR_F iosWhite = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * alpha);

    if (dev->charging) {
        // 1:1 Image 2 charging ring: ±23 deg opening at 12 o'clock with green lightning bolt PNG
        constexpr float kStartDeg = -67.0f;
        constexpr float kMaxSweepDeg = 314.0f;
        DrawRingArcSegment(
            factory, dc, roundCap, cx, cy, ringR, kStartDeg, kMaxSweepDeg, strokeW,
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f * alpha)).Get()
        );
        DrawRingArcSegment(
            factory, dc, roundCap, cx, cy, ringR, kStartDeg, kMaxSweepDeg * pct, strokeW,
            renderer.Brush(iosGreen).Get()
        );
        if (ID2D1Bitmap1* boltBmp = renderer.GetGlyphBitmap(GlyphIcon::Bolt)) {
            DrawFittedGlyphBitmap(dc, boltBmp, cx, cy - ringR - 0.25f, 9.4f, 12.6f, 0.98f * alpha);
        } else {
            DrawIosLightningBolt(
                factory, dc, cx, cy - ringR - 0.3f, 12.2f,
                renderer.Brush(iosGreen).Get()
            );
        }
    } else {
        // 1:1 Image 2 discharging ring: closed 360° track + clockwise white (or low red) arc
        dc->DrawEllipse(
            D2D1::Ellipse(D2D1::Point2F(cx, cy), ringR, ringR),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f * alpha)).Get(),
            strokeW
        );
        const D2D1_COLOR_F arcCol = (dev->percent <= 20) ? iosRed : iosWhite;
        DrawRingArcSegment(
            factory, dc, roundCap, cx, cy, ringR, -90.0f, 360.0f * pct, strokeW,
            renderer.Brush(arcCol).Get()
        );
    }

    // Icon exit: optical defocus diffusion + scale down + subtle upward lift
    const float iconT = 1.0f - SmoothstepF(0.0f, 0.62f, h);
    if (iconT > 0.005f) {
        const float iconScale = LerpF(0.70f, 1.0f, iconT);
        const float iconDy = -(1.0f - iconT) * 2.2f;
        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(iconScale, iconScale, D2D1::Point2F(cx, cy)) *
            D2D1::Matrix3x2F::Translation(0.0f, iconDy) *
            ringTransform
        );
        if (midBlur > 0.04f) {
            const float spread = 1.15f * midBlur;
            const float ghostAlpha = 0.14f * midBlur * iconT * alpha;
            static constexpr float kOffsets[4][2] = { { -1.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, -1.0f }, { 0.0f, 1.0f } };
            for (const auto& off : kOffsets) {
                DrawBatteryDeviceGlyph(
                    renderer, roundCap, dev->kind,
                    cx + off[0] * spread, cy + off[1] * spread, ghostAlpha
                );
            }
        }
        const float coreAlpha = 0.95f * (1.0f - 0.32f * midBlur) * iconT * alpha;
        DrawBatteryDeviceGlyph(renderer, roundCap, dev->kind, cx, cy, coreAlpha);
    }

    // Percentage enter: optical defocus crystallize + scale up + gentle upward settle
    const float pctT = SmoothstepF(0.26f, 1.0f, h);
    if (pctT > 0.005f) {
        wchar_t pctBuf[16]{};
        _snwprintf_s(pctBuf, _TRUNCATE, L"%d%%", std::clamp(dev->percent, 0, 100));
        if (IDWriteTextFormat* pctFmt = renderer.GetWidgetTextFormat(fonts.displayFamily, DWRITE_FONT_WEIGHT_BOLD, 10.8f)) {
            pctFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            pctFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const float pctScale = LerpF(0.74f, 1.0f, pctT);
            const float pctDy = (1.0f - pctT) * 2.6f;
            dc->SetTransform(
                D2D1::Matrix3x2F::Scale(pctScale, pctScale, D2D1::Point2F(cx, cy)) *
                D2D1::Matrix3x2F::Translation(0.0f, pctDy) *
                ringTransform
            );
            const D2D1_RECT_F rc = D2D1::RectF(cx - ringR + 2.0f, cy - 10.0f, cx + ringR - 2.0f, cy + 10.0f);
            if (midBlur > 0.04f) {
                const float spread = 1.05f * midBlur;
                const float ghostAlpha = 0.13f * midBlur * pctT * alpha;
                static constexpr float kOffsets[4][2] = { { -1.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, -1.0f }, { 0.0f, 1.0f } };
                for (const auto& off : kOffsets) {
                    const D2D1_RECT_F gRc = D2D1::RectF(
                        rc.left + off[0] * spread, rc.top + off[1] * spread,
                        rc.right + off[0] * spread, rc.bottom + off[1] * spread
                    );
                    DrawTextWithTypography(
                        dc, renderer.DWriteFactory(), pctBuf,
                        pctFmt, fonts.tabularFigures.Get(), gRc,
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, ghostAlpha)).Get()
                    );
                }
            }
            const float coreAlpha = 0.98f * (1.0f - 0.28f * midBlur) * pctT * alpha;
            DrawTextWithTypography(
                dc, renderer.DWriteFactory(), pctBuf,
                pctFmt, fonts.tabularFigures.Get(), rc,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, coreAlpha)).Get()
            );
            pctFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            pctFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }

    dc->SetTransform(savedRing);
}

} // namespace

float ComputeAudioPickerMaxScrollY(size_t deviceCount, float viewportH) {
    if (deviceCount == 0) {
        return 0.0f;
    }
    const float totalH = 2.0f * kPickerPadY +
                         static_cast<float>(deviceCount) * kPickerRowH +
                         static_cast<float>(deviceCount - 1) * kPickerRowGap;
    return std::max(0.0f, totalH - std::max(1.0f, viewportH));
}

void DrawMediaPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();

    const bool hasMedia = state.media && state.media->hasSession;
    const float morph = std::clamp(state.mediaLayoutMorph, 0.0f, 1.0f);
    const float picker = std::clamp(state.audioPickerMix, 0.0f, 1.0f);

    const float x = contentRect.left;
    const float totalH = contentRect.bottom - contentRect.top;
    constexpr float kBlockH = 116.0f;
    const float y = contentRect.top + std::max(0.0f, (totalH - kBlockH) * 0.5f);

    // Choreographed phase curves: idle elements exit cleanly before active content blooms
    const float mPos = SmoothstepF(0.04f, 0.94f, morph);
    const float idleFadeOut = 1.0f - SmoothstepF(0.0f, 0.34f, morph);
    const float pickerFadeOut = 1.0f - SmoothstepF(0.0f, 0.44f, picker);

    // Golden-ratio Idle left player + embedded 2x2 iOS Battery square on right (no outer card)
    const float batSize = 116.0f;
    const float batRight = contentRect.right - 2.0f;
    const float batLeft = batRight - batSize;
    const float batTop = y;

    const float idleDivX = batLeft - 14.0f;
    const float idlePlayerRight = idleDivX - 14.0f; // 298 x 116 golden Control Center proportion
    const float activeDivX = (contentRect.left + contentRect.right) * 0.5f;
    constexpr float kSplitGap = 14.0f;
    const float activeLeftRight = activeDivX - kSplitGap;
    const float activeLeftW = std::max(140.0f, activeLeftRight - x);

    const float idleCtrlL = x + 112.0f;

    // 1. Cover / Placeholder (linear scale & displacement morph: 96x96 -> 56x56)
    const float coverLeft = LerpF(x + 2.0f, x, mPos);
    const float coverTop = LerpF(y + 10.0f, y, mPos);
    const float coverSize = LerpF(96.0f, 56.0f, mPos);
    const float coverR = LerpF(14.0f, 11.0f, mPos);
    const D2D1_RECT_F coverRect = D2D1::RectF(
        coverLeft, coverTop, coverLeft + coverSize, coverTop + coverSize
    );

    const float coverImgAlpha = (state.coverBitmap && hasMedia) ? SmoothstepF(0.18f, 0.72f, morph) : 0.0f;
    const float phAlpha = hasMedia && state.coverBitmap
        ? (0.145f * (1.0f - coverImgAlpha))
        : LerpF(0.145f, 0.12f, mPos);

    if (phAlpha > 0.004f) {
        dc->FillRoundedRectangle(
            D2D1::RoundedRect(coverRect, coverR, coverR),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, phAlpha)).Get()
        );
        if (hasMedia && !state.coverBitmap && morph > 0.40f) {
            const float noteAlpha = 0.52f * SmoothstepF(0.40f, 0.88f, morph);
            dc->DrawTextW(
                L"\uEC4F", 1, fonts.emptyIcon.Get(), coverRect,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, noteAlpha)).Get()
            );
        }
    }

    if (coverImgAlpha > 0.004f && state.coverBitmap) {
        Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
        if (SUCCEEDED(factory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(coverRect, coverR, coverR), &clipGeo))) {
            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                coverRect,
                clipGeo.Get(),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(),
                coverImgAlpha,
                nullptr,
                D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);
            dc->DrawBitmap(
                state.coverBitmap,
                coverRect,
                1.0f,
                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC
            );
            dc->PopLayer();
        }
    }

    // 2. Idle "未在播放" heading (cleanly proportioned to the golden-width left card)
    const float idleTitleAlpha = idleFadeOut * pickerFadeOut;
    if (idleTitleAlpha > 0.008f) {
        if (IDWriteTextFormat* idleFmt = renderer.GetWidgetTextFormat(
                fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 17.0f)) {
            const float titleSlideX = idleCtrlL - 14.0f * mPos;
            const D2D1_RECT_F idleRc = D2D1::RectF(titleSlideX, y + 12.0f, idlePlayerRight - 34.0f, y + 36.0f);
            dc->DrawTextW(
                L"未在播放", 4, idleFmt, idleRc,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f * idleTitleAlpha)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP
            );
        }
    }

    // 3. Active Title & Artist (blooms smoothly after idle heading clears)
    const std::wstring displayTitle = (hasMedia && !state.media->title.empty()) ? state.media->title : L"未知曲目";
    const std::wstring displayArtist = hasMedia
        ? (state.media->artist.empty() ? state.media->appName : state.media->artist)
        : std::wstring();

    const float activeTextAlpha = hasMedia ? SmoothstepF(0.42f, 0.92f, morph) : 0.0f;
    if (activeTextAlpha > 0.008f) {
        const float textX = LerpF(x + 80.0f, x + 67.0f, mPos);
        const float textYShift = (1.0f - SmoothstepF(0.38f, 0.94f, morph)) * 6.0f;
        const D2D1_RECT_F titleRect = D2D1::RectF(textX, y + 7.0f + textYShift, activeLeftRight, y + 33.0f + textYShift);
        dc->DrawTextW(
            displayTitle.c_str(),
            static_cast<UINT32>(displayTitle.size()),
            fonts.title.Get(),
            titleRect,
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, activeTextAlpha)).Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP
        );

        if (!displayArtist.empty()) {
            const D2D1_RECT_F artistRect = D2D1::RectF(textX, y + 33.0f + textYShift, activeLeftRight, y + 54.0f + textYShift);
            dc->DrawTextW(
                displayArtist.c_str(),
                static_cast<UINT32>(displayArtist.size()),
                fonts.subtitle.Get(),
                artistRect,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.65f * activeTextAlpha)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP
            );
        }
    }

    // 4. Progress bar & Timestamps (smoothly morphs from golden idle bar to compact active bar)
    const float barVisAlpha = LerpF(pickerFadeOut, 1.0f, SmoothstepF(0.28f, 0.78f, morph));
    if (barVisAlpha > 0.008f) {
        const float elapsedW = 39.0f;
        const float remW = 44.0f;
        const float gap = 6.0f;
        const float activeBarL = x + elapsedW + gap;
        const float activeBarR = activeLeftRight - remW - gap;

        const float barL = LerpF(idleCtrlL, activeBarL, mPos);
        const float barR = LerpF(idlePlayerRight, activeBarR, mPos);
        const float barCy = LerpF(y + 89.0f, y + 72.0f, mPos);
        const float barH = LerpF(4.8f, 4.2f, mPos);
        const float barRCorner = barH * 0.5f;

        if (barR > barL + 8.0f) {
            const float trackA = LerpF(0.20f, 0.22f, mPos) * barVisAlpha;
            const D2D1_RECT_F trackRect = D2D1::RectF(barL, barCy - barRCorner, barR, barCy + barRCorner);
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(trackRect, barRCorner, barRCorner),
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, trackA)).Get()
            );

            if (hasMedia && state.media->durationMs > 0) {
                const int64_t posMs = std::clamp<int64_t>(ComputeExtrapolatedPositionMs(*state.media), 0, state.media->durationMs);
                const float ratio = std::clamp(static_cast<float>(posMs) / static_cast<float>(state.media->durationMs), 0.0f, 1.0f);
                const float fillAlpha = 0.90f * SmoothstepF(0.28f, 0.76f, morph) * barVisAlpha;
                if (ratio > 0.001f && fillAlpha > 0.004f) {
                    const float fillW = std::max(barH, (barR - barL) * ratio);
                    const D2D1_RECT_F fillRect = D2D1::RectF(
                        barL, barCy - barRCorner, std::min(barL + fillW, barR), barCy + barRCorner
                    );
                    dc->FillRoundedRectangle(
                        D2D1::RoundedRect(fillRect, barRCorner, barRCorner),
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, fillAlpha)).Get()
                    );
                }
            }
        }

        // Idle placeholder timestamps ("-:--" / "--:--")
        const float idleTimeAlpha = (1.0f - SmoothstepF(0.0f, 0.30f, morph)) * barVisAlpha;
        if (idleTimeAlpha > 0.008f && dwrite) {
            const float ty = y + 96.0f;
            const float th = 14.0f;
            const D2D1_RECT_F lRc = D2D1::RectF(idleCtrlL, ty, idleCtrlL + 40.0f, ty + th);
            DrawTextWithTypography(
                dc, dwrite, L"-:--",
                fonts.timeSmall.Get(), fonts.tabularFigures.Get(),
                lRc, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f * idleTimeAlpha)).Get()
            );
            Microsoft::WRL::ComPtr<IDWriteTextLayout> rLayout;
            const D2D1_RECT_F rRc = D2D1::RectF(idlePlayerRight - 44.0f, ty, idlePlayerRight, ty + th);
            if (SUCCEEDED(dwrite->CreateTextLayout(L"--:--", 5, fonts.timeSmall.Get(), 44.0f, th, &rLayout))) {
                rLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                if (fonts.tabularFigures) {
                    rLayout->SetTypography(fonts.tabularFigures.Get(), DWRITE_TEXT_RANGE{ 0, 5 });
                }
                dc->DrawTextLayout(
                    D2D1::Point2F(rRc.left, rRc.top), rLayout.Get(),
                    renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f * idleTimeAlpha)).Get(),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
            }
        }

        // Active live timestamps ("00:00" / "-03:45")
        const float activeTimeAlpha = (hasMedia && state.media->durationMs > 0)
            ? SmoothstepF(0.48f, 0.94f, morph) * barVisAlpha
            : 0.0f;
        if (activeTimeAlpha > 0.008f && dwrite) {
            const int64_t posMs = std::clamp<int64_t>(ComputeExtrapolatedPositionMs(*state.media), 0, state.media->durationMs);
            const int64_t remMs = std::max<int64_t>(0, state.media->durationMs - posMs);
            const float rowY = y + 64.0f;
            const float rowH = 16.0f;
            const D2D1_RECT_F elapsedRect = D2D1::RectF(x, rowY, x + elapsedW, rowY + rowH);
            DrawTextWithTypography(
                dc, dwrite, FormatMmSs(posMs, false),
                fonts.timeSmall.Get(), fonts.tabularFigures.Get(),
                elapsedRect, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.85f * activeTimeAlpha)).Get()
            );

            Microsoft::WRL::ComPtr<IDWriteTextLayout> remLayout;
            const std::wstring remStr = FormatMmSs(remMs, true);
            const D2D1_RECT_F remRect = D2D1::RectF(activeLeftRight - remW, rowY, activeLeftRight, rowY + rowH);
            if (SUCCEEDED(dwrite->CreateTextLayout(
                remStr.c_str(), static_cast<UINT32>(remStr.size()),
                fonts.timeSmall.Get(), remW, rowH, &remLayout))) {
                remLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                if (fonts.tabularFigures) {
                    remLayout->SetTypography(fonts.tabularFigures.Get(), DWRITE_TEXT_RANGE{ 0, static_cast<UINT32>(remStr.size()) });
                }
                dc->DrawTextLayout(
                    D2D1::Point2F(remRect.left, remRect.top), remLayout.Get(),
                    renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.85f * activeTimeAlpha)).Get(),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
            }
        }
    }

    // 5. Transport controls (smoothly glides & scales from idle center to active left bottom)
    const float ctrlVis = LerpF(pickerFadeOut, 1.0f, SmoothstepF(0.28f, 0.78f, morph));
    if (ctrlVis > 0.008f) {
        const float ctrlCenterX = LerpF((idleCtrlL + idlePlayerRight) * 0.5f, x + activeLeftW * 0.5f, mPos);
        const float ctrlCenterY = LerpF(y + 58.0f, y + 103.0f, mPos);
        const float btnSpacing = LerpF(52.0f, 44.0f, mPos);
        const float baseScale = LerpF(0.96f, 0.96f, mPos);
        const float hitRadius = 17.0f;

        struct CtrlSpec {
            HitId id;
            float cx;
            bool enabled;
            float idleAlpha;
            int scaleIdx;
        };

        const CtrlSpec ctrls[3] = {
            { HitId::MediaPrev, ctrlCenterX - btnSpacing, hasMedia && state.media->canPrev, 0.38f, 0 },
            { HitId::MediaPlayPause, ctrlCenterX, hasMedia ? state.media->canPlayPause : true, 0.96f, 1 },
            { HitId::MediaNext, ctrlCenterX + btnSpacing, hasMedia && state.media->canNext, 0.38f, 2 }
        };

        D2D1_MATRIX_3X2_F savedTransform{};
        dc->GetTransform(&savedTransform);

        for (const auto& c : ctrls) {
            if (ctrlVis > 0.5f && c.enabled && !(c.id == HitId::MediaPlayPause && !hasMedia)) {
                outHits.push_back(HitTarget{
                    c.id,
                    D2D1::RectF(c.cx - hitRadius, ctrlCenterY - hitRadius, c.cx + hitRadius, ctrlCenterY + hitRadius),
                    true,
                    -1
                });
            }

            const bool hovered = (state.hoveredHit == c.id);
            float scaleX = baseScale * state.btnScale[c.scaleIdx];
            float scaleY = scaleX;
            if (c.id == HitId::MediaPlayPause) {
                const float tc = std::clamp(state.playMorph, 0.0f, 1.0f);
                const float mid = std::sin(tc * 3.14159265f);
                scaleX *= (1.0f + 0.06f * mid);
                scaleY *= (1.0f - 0.04f * mid);
            }
            const float offsetX = state.btnOffsetX[c.scaleIdx];
            if (std::fabs(scaleX - 1.0f) > 0.001f || std::fabs(scaleY - 1.0f) > 0.001f || std::fabs(offsetX) > 0.01f) {
                dc->SetTransform(
                    D2D1::Matrix3x2F::Scale(scaleX, scaleY, D2D1::Point2F(c.cx, ctrlCenterY)) *
                    D2D1::Matrix3x2F::Translation(offsetX, 0.0f) *
                    savedTransform
                );
            }

            const float activeAlpha = c.enabled ? (hovered ? 1.0f : 0.94f) : 0.28f;
            const float alpha = LerpF(c.idleAlpha, activeAlpha, mPos) * ctrlVis;
            auto iconBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha));

            switch (c.id) {
            case HitId::MediaPrev:
                DrawIosSkipIcon(factory, dc, c.cx, ctrlCenterY, -1, iconBrush.Get());
                break;
            case HitId::MediaPlayPause:
                DrawIosPlayPauseMorph(factory, dc, c.cx, ctrlCenterY, hasMedia ? state.playMorph : 0.0f, iconBrush.Get());
                break;
            case HitId::MediaNext:
                DrawIosSkipIcon(factory, dc, c.cx, ctrlCenterY, 1, iconBrush.Get());
                break;
            default:
                break;
            }

            dc->SetTransform(savedTransform);
        }
    }

    // 6. Gliding vertical hairline divider (separates idle player/battery & glides smoothly to 5:5 split)
    const float curDivX = LerpF(idleDivX, activeDivX, SmoothstepF(0.08f, 0.88f, morph));
    const float divAlpha = LerpF(0.11f * pickerFadeOut, 0.14f, SmoothstepF(0.28f, 0.85f, morph));
    if (divAlpha > 0.004f && curDivX < contentRect.right - 20.0f) {
        dc->DrawLine(
            D2D1::Point2F(curDivX, y + 8.0f),
            D2D1::Point2F(curDivX, y + kBlockH - 8.0f),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, divAlpha)).Get(),
            1.0f
        );
    }

    // 7A. Idle Right Panel: Embedded 1:1 iOS 2x2 Battery Rings (NO frosted white background card)
    const float batAlpha = idleFadeOut * LerpF(1.0f, 0.34f, picker);
    if (batAlpha > 0.008f) {
        const float batScale = 0.93f + 0.07f * batAlpha;
        const float batShiftX = (1.0f - batAlpha) * 6.0f;
        const float batCx = batLeft + batSize * 0.5f;
        const float batCy = batTop + batSize * 0.5f;

        D2D1_MATRIX_3X2_F savedBat{};
        dc->GetTransform(&savedBat);
        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(batScale, batScale, D2D1::Point2F(batCx, batCy)) *
            D2D1::Matrix3x2F::Translation(batShiftX, 0.0f) *
            savedBat
        );

        const float cell = batSize * 0.5f;
        constexpr float kRingR = 20.5f;
        constexpr float kStrokeW = 4.3f;
        const size_t count = state.batteryDevices ? state.batteryDevices->size() : 0;

        for (size_t i = 0; i < 4; ++i) {
            const float col = static_cast<float>(i % 2);
            const float row = static_cast<float>(i / 2);
            const float rcx = batLeft + (col + 0.5f) * cell;
            const float rcy = batTop + (row + 0.5f) * cell;
            const BatteryDeviceInfo* devPtr = (i < count) ? &(*state.batteryDevices)[i] : nullptr;

            DrawIosBatteryRing(renderer, roundCap, rcx, rcy, kRingR, kStrokeW, devPtr, state.batteryHoverMix[i], batAlpha);

            if (picker < 0.25f && devPtr && batAlpha > 0.6f) {
                const float hitR = kRingR + 3.0f;
                outHits.push_back(HitTarget{
                    HitId::BatteryRingItem,
                    D2D1::RectF(rcx - hitR, rcy - hitR, rcx + hitR, rcy + hitR),
                    true,
                    static_cast<int>(i)
                });
            }
        }

        dc->SetTransform(savedBat);
    }

    // 7B. Active Right Column: Lyrics (fades out when AirPlay opens) <-> iOS Audio Output Picker
    const float rightLeft = activeDivX + kSplitGap;
    const float rightRight = contentRect.right;

    const float lyricsAlpha = hasMedia
        ? SmoothstepF(0.46f, 0.98f, morph) * (1.0f - SmoothstepF(0.0f, 0.52f, picker))
        : 0.0f;

    if (lyricsAlpha > 0.008f && activeDivX < rightRight - 30.0f) {
        const D2D1_RECT_F lyricsViewport = D2D1::RectF(rightLeft, contentRect.top, rightRight, contentRect.bottom);
        const float lyrCx = 0.5f * (rightLeft + rightRight);
        const float lyrCy = 0.5f * (contentRect.top + contentRect.bottom);
        const float lyrScale = 1.0f - 0.04f * picker;
        const float lyrDx = (1.0f - SmoothstepF(0.46f, 0.98f, morph)) * 12.0f;
        const float lyrDy = picker * 6.0f;

        D2D1_MATRIX_3X2_F savedLyr{};
        dc->GetTransform(&savedLyr);
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            lyricsViewport,
            nullptr,
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(),
            lyricsAlpha,
            nullptr,
            D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
        if (std::fabs(lyrScale - 1.0f) > 0.001f || std::fabs(lyrDx) > 0.05f || std::fabs(lyrDy) > 0.05f) {
            dc->SetTransform(
                D2D1::Matrix3x2F::Scale(lyrScale, lyrScale, D2D1::Point2F(lyrCx, lyrCy)) *
                D2D1::Matrix3x2F::Translation(lyrDx, lyrDy) *
                savedLyr
            );
        }

        const bool hasReadyLyrics =
            state.lyrics &&
            state.lyrics->status == LyricsStatus::Ready &&
            state.lyrics->lines &&
            !state.lyrics->lines->empty() &&
            state.lyricsRenderer != nullptr;

        if (hasReadyLyrics) {
            state.lyricsRenderer->DrawExpandedLyrics(renderer, lyricsViewport, state);
        } else {
            const float midY = y + kBlockH * 0.5f;
            const std::wstring albumText = !state.media->album.empty() ? state.media->album : displayTitle;
            const bool isLoading = state.lyrics && state.lyrics->status == LyricsStatus::Loading;
            const std::wstring subText = isLoading
                ? L"正在获取歌词…"
                : (!state.media->appName.empty() ? state.media->appName : L"系统媒体");

            dc->DrawTextW(
                albumText.c_str(), static_cast<UINT32>(albumText.size()),
                fonts.albumTitle.Get(),
                D2D1::RectF(rightLeft, midY - 24.0f, rightRight, midY + 2.0f),
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP
            );
            dc->DrawTextW(
                subText.c_str(), static_cast<UINT32>(subText.size()),
                fonts.appLabel.Get(),
                D2D1::RectF(rightLeft, midY + 6.0f, rightRight, midY + 28.0f),
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.48f)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP
            );
        }

        dc->SetTransform(savedLyr);
        dc->PopLayer();
    }

    // 7C. iOS Audio Output Picker overlay (anchored directly below the stationary AirPlay button)
    const float pickerAlpha = SmoothstepF(0.22f, 1.0f, picker);
    if (pickerAlpha > 0.008f) {
        const float pickerLeft = LerpF(idleCtrlL, rightLeft, mPos);
        const float pickerRight = LerpF(idlePlayerRight, contentRect.right, mPos);
        const float pickerTop = LerpF(y + 7.0f, contentRect.top, mPos);
        const float pickerBot = LerpF(y + kBlockH, contentRect.bottom, mPos);
        const float pickerHeaderH = LerpF(28.0f, kPickerHeaderH, mPos);
        const float listTop = pickerTop + pickerHeaderH;
        const float listH = std::max(1.0f, pickerBot - listTop);

        const float pCx = 0.5f * (pickerLeft + pickerRight);
        const float pCy = 0.5f * (pickerTop + pickerBot);
        const float pScale = 0.96f + 0.04f * picker;
        const float pSlideY = (1.0f - picker) * 7.0f;

        D2D1_MATRIX_3X2_F savedP{};
        dc->GetTransform(&savedP);
        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(pScale, pScale, D2D1::Point2F(pCx, pCy)) *
            D2D1::Matrix3x2F::Translation(0.0f, pSlideY) *
            savedP
        );

        // Header: "音频输出" aligned top-left (in active mode AirPlay sits above in the top bar)
        if (IDWriteTextFormat* hdrFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.2f)) {
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            dc->DrawTextW(
                L"音频输出", 4, hdrFmt,
                D2D1::RectF(pickerLeft + 2.0f, pickerTop, pickerRight - LerpF(34.0f, 2.0f, mPos), pickerTop + pickerHeaderH - 2.0f),
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.52f * pickerAlpha)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP
            );
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }

        const size_t devCount = state.audioDevices ? state.audioDevices->size() : 0;
        const float maxScrollY = ComputeAudioPickerMaxScrollY(devCount, listH);
        const float scrollY = std::clamp(state.audioPickerScrollY, 0.0f, maxScrollY);
        const D2D1_RECT_F listClipRc = D2D1::RectF(pickerLeft, listTop, pickerRight, pickerBot);

        if (devCount == 0) {
            const D2D1_RECT_F emptyRc = D2D1::RectF(pickerLeft, listTop, pickerRight, pickerBot);
            dc->DrawTextW(
                L"未检测到音频设备", 8, fonts.settingsValue.Get(), emptyRc,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f * pickerAlpha)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP
            );
        } else {
            const float topFade = (maxScrollY > 0.5f) ? std::clamp(scrollY / 10.0f, 0.0f, 1.0f) : 0.0f;
            const float botFade = (maxScrollY > 0.5f) ? std::clamp((maxScrollY - scrollY) / 10.0f, 0.0f, 1.0f) : 0.0f;
            auto mask = CreatePickerVignetteBrush(dc, listTop, pickerBot, topFade, botFade);
            if (mask) {
                D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                    listClipRc, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                    D2D1::IdentityMatrix(), 1.0f, mask.Get(), D2D1_LAYER_OPTIONS1_NONE
                );
                dc->PushLayer(lp, nullptr);
            } else {
                dc->PushAxisAlignedClip(listClipRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            }

            const D2D1_COLOR_F iosBlue = D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, pickerAlpha);
            for (size_t i = 0; i < devCount; ++i) {
                const auto& dev = (*state.audioDevices)[i];
                const float rowTop = listTop + kPickerPadY + static_cast<float>(i) * (kPickerRowH + kPickerRowGap) - scrollY;
                const float rowBot = rowTop + kPickerRowH;
                if (rowBot < listTop - 2.0f || rowTop > pickerBot + 2.0f) {
                    continue;
                }

                const D2D1_RECT_F rowRc = D2D1::RectF(pickerLeft, rowTop, pickerRight, rowBot);
                const float rowCy = 0.5f * (rowTop + rowBot);
                const bool isHovered = (state.hoveredHit == HitId::AudioDeviceItem &&
                                        state.hoveredAudioDeviceIndex == static_cast<int>(i));

                if (dev.isDefault) {
                    dc->FillRoundedRectangle(
                        D2D1::RoundedRect(rowRc, 8.0f, 8.0f),
                        renderer.Brush(D2D1::ColorF(10.0f / 255.0f, 132.0f / 255.0f, 1.0f, (isHovered ? 0.28f : 0.21f) * pickerAlpha)).Get()
                    );
                } else if (isHovered) {
                    dc->FillRoundedRectangle(
                        D2D1::RoundedRect(rowRc, 8.0f, 8.0f),
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.11f * pickerAlpha)).Get()
                    );
                }

                const D2D1_COLOR_F iconCol = dev.isDefault
                    ? iosBlue
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f * pickerAlpha);
                DrawAudioDeviceIcon(factory, dc, roundCap, dev.kind, pickerLeft + 14.0f, rowCy, renderer.Brush(iconCol).Get());

                const float labelLeft = pickerLeft + 27.0f;
                const float labelRight = dev.isDefault ? (pickerRight - 24.0f) : (pickerRight - 8.0f);
                if (labelRight > labelLeft + 10.0f && fonts.notifBody) {
                    const float textA = (dev.isDefault ? 0.98f : (isHovered ? 0.94f : 0.80f)) * pickerAlpha;
                    dc->DrawTextW(
                        dev.name.c_str(), static_cast<UINT32>(dev.name.size()),
                        fonts.notifBody.Get(),
                        D2D1::RectF(labelLeft, rowTop, labelRight, rowBot),
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, textA)).Get(),
                        D2D1_DRAW_TEXT_OPTIONS_CLIP
                    );
                }

                if (dev.isDefault) {
                    DrawIosCheckmark(factory, dc, roundCap, pickerRight - 12.5f, rowCy, renderer.Brush(iosBlue).Get());
                }

                if (picker > 0.35f) {
                    const D2D1_RECT_F hitRc = D2D1::RectF(
                        rowRc.left,
                        std::max(rowRc.top, listTop),
                        rowRc.right,
                        std::min(rowRc.bottom, pickerBot)
                    );
                    if (hitRc.bottom - hitRc.top >= 8.0f) {
                        outHits.push_back(HitTarget{ HitId::AudioDeviceItem, hitRc, false, static_cast<int>(i) });
                    }
                }
            }

            if (mask) {
                dc->PopLayer();
            } else {
                dc->PopAxisAlignedClip();
            }
        }

        dc->SetTransform(savedP);
    }

    // 8. Flank controls (symmetric 5-slot active transport bar, zero top-right crowding):
    //    Active -> [A/文 Translate]  [Prev]  [Play/Pause]  [Next]  [AirPlay]
    //              NO circular mask when inactive; mask appears cleanly when toggled ON!
    //    Idle   -> AirPlay stays cleanly at top-right of the left player card; Translate is hidden.
    {
        const float ctrlCenterY = y + 103.0f;
        const float airPosT = mPos;
        constexpr float kFlankR = 12.5f;
        const float btnR = LerpF(14.0f, kFlankR, airPosT);
        const float btnCx = LerpF(idlePlayerRight - 14.0f, activeLeftRight - kFlankR, airPosT);
        const float btnCy = LerpF(y + 21.0f, ctrlCenterY, airPosT);
        const bool btnHovered = (state.hoveredHit == HitId::MediaAirPlay);
        const float hitR = btnR + 2.5f;

        outHits.push_back(HitTarget{
            HitId::MediaAirPlay,
            D2D1::RectF(btnCx - hitR, btnCy - hitR, btnCx + hitR, btnCy + hitR),
            true,
            -1
        });

        D2D1_MATRIX_3X2_F savedBtn{};
        dc->GetTransform(&savedBtn);
        const float s = std::clamp(state.airPlayBtnScale, 0.78f, 1.20f);
        if (std::fabs(s - 1.0f) > 0.001f) {
            dc->SetTransform(
                D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(btnCx, btnCy)) * savedBtn
            );
        }

        // Idle mode keeps subtle resting circle; active mode shows NO circular mask until clicked/open!
        const float restMaskA = LerpF(btnHovered ? 0.25f : 0.16f, 0.0f, airPosT);
        const float maskA = LerpF(restMaskA, 0.96f, picker);
        if (maskA > 0.005f) {
            const D2D1_COLOR_F bgCol = D2D1::ColorF(
                LerpF(1.0f, 10.0f / 255.0f, picker),
                LerpF(1.0f, 132.0f / 255.0f, picker),
                LerpF(1.0f, 1.0f, picker),
                maskA
            );
            dc->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(btnCx, btnCy), btnR, btnR),
                renderer.Brush(bgCol).Get()
            );
        }

        const float airIconA = (picker > 0.1f || btnHovered)
            ? 1.0f
            : LerpF(0.94f, 0.72f, airPosT);
        DrawIosAirPlayIcon(
            factory, dc, roundCap, btnCx, btnCy,
            LerpF(14.0f / 16.5f * 1.06f, 0.90f, airPosT),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, airIconA)).Get()
        );

        dc->SetTransform(savedBtn);

        // Left flank: 1:1 Apple Translate (A/文) icon shown when track has translations
        const bool hasTrans = hasMedia &&
                              state.lyrics &&
                              state.lyrics->status == LyricsStatus::Ready &&
                              state.lyrics->hasTranslation;
        const float transAlpha = hasTrans ? SmoothstepF(0.45f, 0.94f, morph) : 0.0f;
        if (transAlpha > 0.01f) {
            const float transCx = x + kFlankR;
            const float transCy = ctrlCenterY;
            const bool transHovered = (state.hoveredHit == HitId::MediaToggleTrans);
            const bool transPressed = (state.pressedHit == HitId::MediaToggleTrans);
            const bool transOn = state.showTranslation;
            const float tScale = transPressed ? 0.90f : (transHovered ? 1.07f : 1.0f);

            if (transAlpha > 0.5f) {
                outHits.push_back(HitTarget{
                    HitId::MediaToggleTrans,
                    D2D1::RectF(transCx - hitR, transCy - hitR, transCx + hitR, transCy + hitR),
                    true,
                    -1
                });
            }

            D2D1_MATRIX_3X2_F savedTrans{};
            dc->GetTransform(&savedTrans);
            if (std::fabs(tScale - 1.0f) > 0.001f) {
                dc->SetTransform(
                    D2D1::Matrix3x2F::Scale(tScale, tScale, D2D1::Point2F(transCx, transCy)) * savedTrans
                );
            }

            // Strictly no circular mask when OFF; crisp circular Apple disc (Image 1) when ON
            if (transOn) {
                dc->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(transCx, transCy), kFlankR, kFlankR),
                    renderer.Brush(D2D1::ColorF(0.92f, 0.92f, 0.94f, (transHovered ? 0.98f : 0.90f) * transAlpha)).Get()
                );
            }

            const D2D1_COLOR_F glyphCol = transOn
                ? D2D1::ColorF(0.09f, 0.09f, 0.11f, 0.96f * transAlpha)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, (transHovered ? 0.96f : 0.68f) * transAlpha);
            DrawIosTranslateIcon(
                factory, dc, roundCap,
                transCx, transCy - 0.55f,
                transOn ? 0.72f : 0.78f,
                renderer.Brush(glyphCol).Get()
            );

            dc->SetTransform(savedTrans);
        }
    }
}

} // namespace yland
