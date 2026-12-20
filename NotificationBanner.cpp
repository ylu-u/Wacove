#include "ui/Pages.h"

#include <algorithm>
#include <cmath>

namespace yland {

namespace {

float SmoothstepNotif(float e0, float e1, float v) {
    const float u = std::clamp((v - e0) / std::max(e1 - e0, 1e-4f), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> CreateNotifFadeBrush(
    ID2D1DeviceContext* dc,
    float left,
    float right,
    float fadeW,
    bool fadeLeft,
    bool fadeRight
) {
    const float span = std::max(right - left, 1.0f);
    const float f = std::clamp(fadeW / span, 0.02f, 0.22f);
    D2D1_GRADIENT_STOP stops[4] = {
        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, fadeLeft ? 0.0f : 1.0f) },
        { f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) },
        { 1.0f - f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) },
        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, fadeRight ? 0.0f : 1.0f) }
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(dc->CreateGradientStopCollection(stops, 4, &coll))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> br;
    dc->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(left, 0.0f), D2D1::Point2F(right, 0.0f)),
        coll.Get(), &br
    );
    return br;
}

// Crisp 1:1 Direct2D vector WeChat logo (emerald squircle + dual white speech bubbles with eyes)
void DrawVectorWeChatLogo(Renderer& renderer, const D2D1_RECT_F& rect, float alpha, bool circular) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    if (!dc || !factory) return;

    const float w = rect.right - rect.left;
    const float h = rect.bottom - rect.top;
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float s = std::min(w, h) / 36.0f;
    const float r = circular ? (std::min(w, h) * 0.5f) : (9.2f * s);

    // Rich WeChat emerald gradient (#09C864 -> #06AE56)
    D2D1_GRADIENT_STOP stops[2] = {
        { 0.0f, D2D1::ColorF(0.035f, 0.80f, 0.40f, alpha) },
        { 1.0f, D2D1::ColorF(0.024f, 0.67f, 0.33f, alpha) }
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> bgBr;
    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &coll)) &&
        SUCCEEDED(dc->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, rect.top), D2D1::Point2F(cx, rect.bottom)),
            coll.Get(), &bgBr))) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, r, r), bgBr.Get());
    } else {
        dc->FillRoundedRectangle(
            D2D1::RoundedRect(rect, r, r),
            renderer.Brush(D2D1::ColorF(0.03f, 0.76f, 0.38f, alpha)).Get()
        );
    }

    const D2D1_COLOR_F white = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f * alpha);
    const D2D1_COLOR_F eyeCol = D2D1::ColorF(0.03f, 0.68f, 0.34f, alpha);

    // Upper-left larger speech bubble + tail
    const float b1x = cx - 3.6f * s;
    const float b1y = cy - 2.6f * s;
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(b1x, b1y), 8.2f * s, 6.8f * s), renderer.Brush(white).Get());
    {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> tail;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&tail)) && SUCCEEDED(tail->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(b1x - 5.2f * s, b1y + 4.4f * s), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(b1x - 6.6f * s, b1y + 8.3f * s));
            sink->AddLine(D2D1::Point2F(b1x - 2.0f * s, b1y + 6.0f * s));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sink->Close())) {
                dc->FillGeometry(tail.Get(), renderer.Brush(white).Get());
            }
        }
    }
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(b1x - 2.6f * s, b1y - 1.1f * s), 1.15f * s, 1.15f * s), renderer.Brush(eyeCol).Get());
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(b1x + 2.6f * s, b1y - 1.1f * s), 1.15f * s, 1.15f * s), renderer.Brush(eyeCol).Get());

    // Lower-right smaller speech bubble with crisp emerald halo separation + tail
    const float b2x = cx + 4.4f * s;
    const float b2y = cy + 3.4f * s;
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(b2x, b2y), 7.6f * s, 6.4f * s), renderer.Brush(eyeCol).Get());
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(b2x, b2y), 6.6f * s, 5.5f * s), renderer.Brush(white).Get());
    {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> tail;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&tail)) && SUCCEEDED(tail->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(b2x + 4.0f * s, b2y + 3.6f * s), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(b2x + 5.6f * s, b2y + 7.0f * s));
            sink->AddLine(D2D1::Point2F(b2x + 1.5f * s, b2y + 4.9f * s));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sink->Close())) {
                dc->FillGeometry(tail.Get(), renderer.Brush(white).Get());
            }
        }
    }
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(b2x - 2.1f * s, b2y - 0.8f * s), 0.95f * s, 0.95f * s), renderer.Brush(eyeCol).Get());
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(b2x + 2.1f * s, b2y - 0.8f * s), 0.95f * s, 0.95f * s), renderer.Brush(eyeCol).Get());
}

// Crisp Direct2D vector QQ logo (sky blue squircle + minimalist white/dark penguin silhouette)
void DrawVectorQqLogo(Renderer& renderer, const D2D1_RECT_F& rect, float alpha, bool circular) {
    auto* dc = renderer.DC();
    if (!dc) return;

    const float w = rect.right - rect.left;
    const float h = rect.bottom - rect.top;
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float s = std::min(w, h) / 36.0f;
    const float r = circular ? (std::min(w, h) * 0.5f) : (9.2f * s);

    D2D1_GRADIENT_STOP stops[2] = {
        { 0.0f, D2D1::ColorF(0.14f, 0.78f, 1.00f, alpha) },
        { 1.0f, D2D1::ColorF(0.04f, 0.56f, 0.96f, alpha) }
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> bgBr;
    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &coll)) &&
        SUCCEEDED(dc->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, rect.top), D2D1::Point2F(cx, rect.bottom)),
            coll.Get(), &bgBr))) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, r, r), bgBr.Get());
    } else {
        dc->FillRoundedRectangle(
            D2D1::RoundedRect(rect, r, r),
            renderer.Brush(D2D1::ColorF(0.07f, 0.72f, 0.96f, alpha)).Get()
        );
    }

    const D2D1_COLOR_F darkInk = D2D1::ColorF(0.10f, 0.11f, 0.14f, 0.96f * alpha);
    const D2D1_COLOR_F white = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f * alpha);
    const D2D1_COLOR_F redScarf = D2D1::ColorF(0.95f, 0.24f, 0.24f, alpha);
    const D2D1_COLOR_F amberBeak = D2D1::ColorF(1.0f, 0.68f, 0.08f, alpha);

    // Body + head silhouette
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 3.2f * s), 7.8f * s, 8.6f * s), renderer.Brush(darkInk).Get());
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 4.4f * s), 6.8f * s, 6.2f * s), renderer.Brush(darkInk).Get());
    // White belly
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 4.4f * s), 5.2f * s, 6.2f * s), renderer.Brush(white).Get());
    // Red scarf band
    dc->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(cx - 6.8f * s, cy - 0.6f * s, cx + 6.8f * s, cy + 2.2f * s), 1.4f * s, 1.4f * s),
        renderer.Brush(redScarf).Get()
    );
    // Eyes & golden beak
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 2.3f * s, cy - 5.2f * s), 1.55f * s, 2.0f * s), renderer.Brush(white).Get());
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.3f * s, cy - 5.2f * s), 1.55f * s, 2.0f * s), renderer.Brush(white).Get());
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 2.0f * s, cy - 5.1f * s), 0.72f * s, 0.95f * s), renderer.Brush(darkInk).Get());
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.0f * s, cy - 5.1f * s), 0.72f * s, 0.95f * s), renderer.Brush(darkInk).Get());
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 2.2f * s), 3.6f * s, 1.45f * s), renderer.Brush(amberBeak).Get());
}

// Clean iOS SF Symbols notification bell badge for System / Generic notifications without app bitmap
void DrawVectorSystemBellLogo(Renderer& renderer, const D2D1_RECT_F& rect, const D2D1_COLOR_F& accent, float alpha) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    if (!dc || !factory) return;

    const float w = rect.right - rect.left;
    const float h = rect.bottom - rect.top;
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float s = std::min(w, h) / 36.0f;
    const float r = 9.2f * s;

    D2D1_COLOR_F bgCol = accent;
    bgCol.a = 0.24f * alpha;
    dc->FillRoundedRectangle(D2D1::RoundedRect(rect, r, r), renderer.Brush(bgCol).Get());
    dc->DrawRoundedRectangle(
        D2D1::RoundedRect(rect, r, r),
        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * alpha)).Get(),
        0.9f
    );

    const D2D1_COLOR_F white = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f * alpha);
    // Bell crown & dome
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 7.6f * s), 1.4f * s, 1.4f * s), renderer.Brush(white).Get());
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> bell;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&bell)) && SUCCEEDED(bell->Open(&sink))) {
        sink->BeginFigure(D2D1::Point2F(cx - 5.6f * s, cy - 1.2f * s), D2D1_FIGURE_BEGIN_FILLED);
        D2D1_ARC_SEGMENT dome{};
        dome.point = D2D1::Point2F(cx + 5.6f * s, cy - 1.2f * s);
        dome.size = D2D1::SizeF(5.6f * s, 5.6f * s);
        dome.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
        dome.arcSize = D2D1_ARC_SIZE_SMALL;
        sink->AddArc(dome);
        sink->AddLine(D2D1::Point2F(cx + 6.4f * s, cy + 3.0f * s));
        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(cx + 7.8f * s, cy + 4.4f * s),
            D2D1::Point2F(cx + 7.6f * s, cy + 5.2f * s)
        ));
        sink->AddLine(D2D1::Point2F(cx - 7.6f * s, cy + 5.2f * s));
        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(cx - 7.8f * s, cy + 4.4f * s),
            D2D1::Point2F(cx - 6.4f * s, cy + 3.0f * s)
        ));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(sink->Close())) {
            dc->FillGeometry(bell.Get(), renderer.Brush(white).Get());
        }
    }
    // Bell clapper
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 7.2f * s), 2.1f * s, 1.55f * s), renderer.Brush(white).Get());
}

} // namespace

void DrawNotificationBanner(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha,
    std::vector<HitTarget>& outHits,
    bool& outBodyOverflows
) {
    outBodyOverflows = false;
    if (alpha <= 0.005f || !state.notification) {
        return;
    }

    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    auto* factory = renderer.D2DFactory();
    const auto& fonts = renderer.Fonts();
    if (!dc || !dwrite || !factory) {
        return;
    }

    const float pillW = shapeRect.right - shapeRect.left;
    const float pillH = shapeRect.bottom - shapeRect.top;
    if (pillW < 150.0f || pillH < 36.0f) {
        return;
    }

    const auto& notif = *state.notification;
    const float pop = std::clamp(state.notifPop, 0.0f, 1.15f);
    const float cy = (shapeRect.top + shapeRect.bottom) * 0.5f;

    outHits.push_back(HitTarget{ HitId::NotificationBanner, shapeRect, false });

    // Left: 36x36 rounded app logo / circular contact avatar with elastic pop-in scale
    const float iconSize = std::clamp(pillH - 22.0f, 30.0f, 38.0f);
    const float iconLeft = shapeRect.left + 13.0f;
    const float iconCx = iconLeft + iconSize * 0.5f;
    const D2D1_RECT_F iconRect = D2D1::RectF(
        iconLeft,
        cy - iconSize * 0.5f,
        iconLeft + iconSize,
        cy + iconSize * 0.5f
    );

    D2D1_MATRIX_3X2_F saved{};
    dc->GetTransform(&saved);
    const float iconScale = 0.80f + 0.20f * pop;
    if (std::fabs(iconScale - 1.0f) > 0.002f) {
        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(iconScale, iconScale, D2D1::Point2F(iconCx, cy)) * saved
        );
    }

    if (state.notifIconBitmap) {
        const float clipR = notif.iconIsAvatar ? (iconSize * 0.5f) : (iconSize * 0.26f);
        Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
        if (SUCCEEDED(factory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(iconRect, clipR, clipR), &clipGeo))) {
            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                iconRect,
                clipGeo.Get(),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(),
                alpha,
                nullptr,
                D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);
            dc->DrawBitmap(state.notifIconBitmap, iconRect, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            dc->PopLayer();
        }
        // iOS 18 communication notification: mini brand badge at bottom-right of contact avatar
        if (notif.iconIsAvatar && (notif.brand == NotifyBrand::WeChat || notif.brand == NotifyBrand::QQ)) {
            constexpr float kBadgeSz = 14.0f;
            const float bx = iconRect.right - kBadgeSz * 0.5f - 1.0f;
            const float by = iconRect.bottom - kBadgeSz * 0.5f - 1.0f;
            dc->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(bx, by), kBadgeSz * 0.5f + 1.5f, kBadgeSz * 0.5f + 1.5f),
                renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, alpha)).Get()
            );
            const D2D1_RECT_F badgeRc = D2D1::RectF(
                bx - kBadgeSz * 0.5f, by - kBadgeSz * 0.5f,
                bx + kBadgeSz * 0.5f, by + kBadgeSz * 0.5f
            );
            if (notif.brand == NotifyBrand::WeChat) {
                DrawVectorWeChatLogo(renderer, badgeRc, alpha, true);
            } else {
                DrawVectorQqLogo(renderer, badgeRc, alpha, true);
            }
        }
    } else if (notif.brand == NotifyBrand::WeChat) {
        DrawVectorWeChatLogo(renderer, iconRect, alpha, false);
    } else if (notif.brand == NotifyBrand::QQ) {
        DrawVectorQqLogo(renderer, iconRect, alpha, false);
    } else {
        DrawVectorSystemBellLogo(renderer, iconRect, notif.accentColor, alpha);
    }

    dc->SetTransform(saved);

    // Right: Crisp two-line iOS notification typography with gentle upward glide
    const float textLeft = iconRect.right + 11.0f;
    const float textRight = shapeRect.right - 15.0f;
    const float textW = textRight - textLeft;
    if (textW < 36.0f) {
        return;
    }

    const float textOffsetY = (1.0f - std::clamp(pop, 0.0f, 1.0f)) * 4.5f;
    const float textAlpha = alpha * std::clamp(pop * 1.15f, 0.0f, 1.0f);

    IDWriteTextFormat* titleFmt = fonts.notifTitle.Get();
    IDWriteTextFormat* tagFmt = fonts.notifTag.Get();
    IDWriteTextFormat* bodyEllipsisFmt = fonts.notifBody.Get();
    IDWriteTextFormat* bodyFullFmt = fonts.notifBodyFull.Get();

    const std::wstring titleText = notif.title.empty() ? notif.appName : notif.title;
    const std::wstring bodyText = notif.body.empty() ? L"收到一条新通知" : notif.body;
    std::wstring tagText;
    if (state.notifBurstCount > 1) {
        const std::wstring burstStr = L"\u00D7" + std::to_wstring(state.notifBurstCount);
        tagText = (notif.appName.empty() || notif.appName == titleText)
            ? burstStr
            : (notif.appName + L" · " + burstStr);
    } else {
        tagText = (notif.appName.empty() || notif.appName == titleText)
            ? L"刚刚"
            : (notif.appName + L" · 刚刚");
    }

    // Measure right-side source/time tag so title never collides with it
    float tagW = 0.0f;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> tagLayout;
    if (tagFmt && !tagText.empty() &&
        SUCCEEDED(dwrite->CreateTextLayout(tagText.c_str(), static_cast<UINT32>(tagText.size()), tagFmt, textW, 18.0f, &tagLayout)) &&
        tagLayout) {
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(tagLayout->GetMetrics(&tm))) {
            tagW = std::min(tm.widthIncludingTrailingWhitespace, textW * 0.42f);
        }
    }

    const float row1Top = cy - 19.0f + textOffsetY;
    const float row1Bot = cy - 1.0f + textOffsetY;
    const float row2Top = cy + 0.5f + textOffsetY;
    const float row2Bot = cy + 19.5f + textOffsetY;

    // Row 1 Left: Sender / Title
    const float titleMaxW = std::max(24.0f, textW - (tagW > 0.0f ? (tagW + 8.0f) : 0.0f));
    if (titleFmt && !titleText.empty()) {
        const D2D1_RECT_F titleRc = D2D1::RectF(textLeft, row1Top, textLeft + titleMaxW, row1Bot);
        dc->DrawTextW(
            titleText.c_str(), static_cast<UINT32>(titleText.size()),
            titleFmt, titleRc,
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * textAlpha)).Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP
        );
    }

    // Row 1 Right: Subtle app / time / burst tag
    if (tagFmt && tagW > 0.5f) {
        const D2D1_RECT_F tagRc = D2D1::RectF(textRight - tagW - 4.0f, row1Top, textRight, row1Bot);
        const float tagAlpha = (state.notifBurstCount > 1) ? 0.66f : 0.46f;
        dc->DrawTextW(
            tagText.c_str(), static_cast<UINT32>(tagText.size()),
            tagFmt, tagRc,
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, tagAlpha * textAlpha)).Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP
        );
    }

    // Row 2: Single-line message preview; smoothly pans horizontally on hover if body overflows
    if (bodyFullFmt && !bodyText.empty()) {
        const float row2H = row2Bot - row2Top;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> fullLayout;
        float fullBodyW = 0.0f;
        if (SUCCEEDED(dwrite->CreateTextLayout(
            bodyText.c_str(), static_cast<UINT32>(bodyText.size()),
            bodyFullFmt, 4096.0f, row2H, &fullLayout
        )) && fullLayout) {
            DWRITE_TEXT_METRICS btm{};
            if (SUCCEEDED(fullLayout->GetMetrics(&btm))) {
                fullBodyW = btm.widthIncludingTrailingWhitespace;
            }
        }

        const bool overflows = (fullBodyW > textW + 1.5f);
        outBodyOverflows = overflows;

        if (overflows && state.notifHovered && fullLayout) {
            const float maxPan = fullBodyW - textW + 10.0f;
            constexpr float kStartHold = 0.45f;
            const float panDur = std::max(0.8f, maxPan / 40.0f);
            constexpr float kEndHold = 1.15f;
            constexpr float kReturnDur = 0.55f;
            const float cycle = kStartHold + panDur + kEndHold + kReturnDur;
            const float t = std::fmod(std::max(0.0f, state.notifHoverSec), cycle);

            float panX = 0.0f;
            if (t < kStartHold) {
                panX = 0.0f;
            } else if (t < kStartHold + panDur) {
                const float u = (t - kStartHold) / panDur;
                panX = maxPan * SmoothstepNotif(0.0f, 1.0f, u);
            } else if (t < kStartHold + panDur + kEndHold) {
                panX = maxPan;
            } else {
                const float u = (t - (kStartHold + panDur + kEndHold)) / kReturnDur;
                panX = maxPan * (1.0f - SmoothstepNotif(0.0f, 1.0f, u));
            }

            const D2D1_RECT_F clipRc = D2D1::RectF(textLeft, row2Top, textRight, row2Bot);
            const bool fadeL = panX > 1.0f;
            const bool fadeR = panX < maxPan - 1.0f;
            auto fadeMask = CreateNotifFadeBrush(dc, textLeft, textRight, 12.0f, fadeL, fadeR);
            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                clipRc,
                nullptr,
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(),
                1.0f,
                fadeMask.Get(),
                D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);
            dc->DrawTextLayout(
                D2D1::Point2F(textLeft - panX, row2Top),
                fullLayout.Get(),
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.80f * textAlpha)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_NO_SNAP
            );
            dc->PopLayer();
        } else if (bodyEllipsisFmt) {
            const D2D1_RECT_F bodyRc = D2D1::RectF(textLeft, row2Top, textRight, row2Bot);
            dc->DrawTextW(
                bodyText.c_str(), static_cast<UINT32>(bodyText.size()),
                bodyEllipsisFmt, bodyRc,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f * textAlpha)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP
            );
        }
    }
}

} // namespace yland
