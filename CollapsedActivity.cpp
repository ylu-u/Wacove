#include "ui/Pages.h"
#include "ui/LyricsRenderer.h"

#include <algorithm>
#include <cmath>

namespace yland {

namespace {

float Smoothstep(float e0, float e1, float v) {
    const float u = std::clamp((v - e0) / std::max(e1 - e0, 1e-4f), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> CreateHorizontalFadeBrush(
    ID2D1DeviceContext* dc,
    float left,
    float right,
    float fadeW
) {
    const float span = std::max(right - left, 1.0f);
    const float f = std::clamp(fadeW / span, 0.02f, 0.25f);
    D2D1_GRADIENT_STOP stops[4] = {
        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) },
        { f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) },
        { 1.0f - f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) },
        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) }
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(dc->CreateGradientStopCollection(stops, 4, &coll))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brush;
    dc->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(left, 0.0f), D2D1::Point2F(right, 0.0f)),
        coll.Get(),
        &brush
    );
    return brush;
}

float ComputeLongLinePanOffset(
    IDWriteTextLayout* layout,
    const LyricLine* activeLine,
    int64_t posMs,
    float textW,
    float availW
) {
    const float maxPan = std::max(0.0f, textW - availW);
    if (maxPan <= 0.5f || !activeLine) {
        return 0.0f;
    }

    const int64_t relMs = posMs + 45 - activeLine->startMs;
    if (relMs <= 0) {
        return 0.0f;
    }

    if (layout && !activeLine->words.empty()) {
        // Track currently singing word smoothly
        float focusX = 0.0f;
        bool found = false;
        const uint32_t fullLen = static_cast<uint32_t>(activeLine->text.size());
        for (const auto& w : activeLine->words) {
            if (w.textLen == 0 || w.textStart >= fullLen) continue;
            const int64_t wEnd = w.offsetMs + std::max<int32_t>(1, w.durationMs);
            if (relMs < wEnd) {
                DWRITE_HIT_TEST_METRICS hm{};
                UINT32 count = 0;
                const uint32_t safeLen = std::min(w.textLen, fullLen - w.textStart);
                if (SUCCEEDED(layout->HitTestTextRange(w.textStart, safeLen, 0.0f, 0.0f, &hm, 1, &count)) && count > 0) {
                    const float p = std::clamp(
                        static_cast<float>(relMs - w.offsetMs) / static_cast<float>(std::max<int32_t>(1, w.durationMs)),
                        0.0f, 1.0f
                    );
                    focusX = hm.left + hm.width * p;
                    found = true;
                }
                break;
            }
        }
        if (!found) {
            focusX = textW;
        }
        return std::clamp(focusX - availW * 0.55f, 0.0f, maxPan);
    }

    const float ratio = std::clamp(
        static_cast<float>(relMs) / static_cast<float>(std::max<int64_t>(activeLine->durationMs, 2000)),
        0.0f, 1.0f
    );
    return maxPan * Smoothstep(0.15f, 0.85f, ratio);
}

} // namespace

void DrawCollapsedActivity(
    Renderer& renderer,
    const D2D1_RECT_F& shapeRect,
    const UiRenderState& state,
    float alpha
) {
    if (alpha <= 0.005f || !state.media || !state.media->hasSession) {
        return;
    }

    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    const auto& media = *state.media;

    const float pillH = shapeRect.bottom - shapeRect.top;
    const float cy = (shapeRect.top + shapeRect.bottom) * 0.5f;

    // Left: prominent rounded album cover (~24x24 inside 32 DIP bar, concentric r = 5.8)
    const float coverSize = std::clamp(pillH - 8.0f, 22.5f, 25.0f);
    constexpr float kCoverR = 5.8f;
    const float coverLeft = shapeRect.left + 8.5f;
    const D2D1_RECT_F coverRect = D2D1::RectF(
        coverLeft,
        cy - coverSize * 0.5f,
        coverLeft + coverSize,
        cy + coverSize * 0.5f
    );

    if (state.coverBitmap) {
        Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
        if (SUCCEEDED(renderer.D2DFactory()->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(coverRect, kCoverR, kCoverR), &clipGeo))) {
            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                coverRect,
                clipGeo.Get(),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(),
                alpha,
                nullptr,
                D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);
            dc->DrawBitmap(state.coverBitmap, coverRect, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            dc->PopLayer();
        }
    } else {
        auto phBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * alpha));
        dc->FillRoundedRectangle(D2D1::RoundedRect(coverRect, kCoverR, kCoverR), phBrush.Get());
        auto noteBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.85f * alpha));
        D2D1_RECT_F noteRc = coverRect;
        if (fonts.calDay) {
            dc->DrawTextW(L"♪", 1, fonts.calDay.Get(), noteRc, noteBrush.Get());
        }
    }

    // Right: single-line synced lyric (or title fallback), dynamically sized notch with zero ellipsis flicker
    const float textLeft = coverRect.right + 8.5f;
    const float textRight = shapeRect.right - 12.0f;
    const float availW = textRight - textLeft;
    if (availW <= 14.0f || !dwrite || !fonts.activityLyric) {
        return;
    }

    const std::wstring& currText = !state.collapsedCurrText.empty()
        ? state.collapsedCurrText
        : (media.title.empty() ? L"正在播放" : media.title);

    const float slide = std::clamp(state.collapsedLineSlide, 0.0f, 1.0f);

    Microsoft::WRL::ComPtr<IDWriteTextLayout> currLayout;
    float currTextW = 0.0f;
    if (SUCCEEDED(dwrite->CreateTextLayout(
        currText.c_str(),
        static_cast<UINT32>(currText.size()),
        fonts.activityLyric.Get(),
        4096.0f,
        pillH,
        &currLayout
    )) && currLayout) {
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(currLayout->GetMetrics(&tm))) {
            currTextW = tm.widthIncludingTrailingWhitespace;
        }
    }

    const bool needsHorizontalPan = (currTextW > availW + 2.0f);
    const D2D1_RECT_F clipRect = D2D1::RectF(
        coverRect.right + 6.5f,
        shapeRect.top,
        shapeRect.right - 9.5f,
        shapeRect.bottom
    );

    bool pushedFadeLayer = false;
    if (needsHorizontalPan) {
        auto fadeBrush = CreateHorizontalFadeBrush(dc, clipRect.left, clipRect.right, 12.0f);
        if (fadeBrush) {
            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                clipRect,
                nullptr,
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(),
                1.0f,
                fadeBrush.Get(),
                D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);
            pushedFadeLayer = true;
        }
    }
    if (!pushedFadeLayer) {
        dc->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }

    // Dim lyric softly while paused while keeping cover, layout, and width intact
    const float playMix = std::clamp(state.playMorph, 0.0f, 1.0f);

    // Outgoing line crossfade + upward glide during line transitions
    if (slide < 0.995f && !state.collapsedPrevText.empty()) {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> prevLayout;
        if (SUCCEEDED(dwrite->CreateTextLayout(
            state.collapsedPrevText.c_str(),
            static_cast<UINT32>(state.collapsedPrevText.size()),
            fonts.activityLyric.Get(),
            4096.0f,
            pillH,
            &prevLayout
        )) && prevLayout) {
            DWRITE_TEXT_METRICS ptm{};
            float prevW = 0.0f;
            if (SUCCEEDED(prevLayout->GetMetrics(&ptm))) {
                prevW = ptm.widthIncludingTrailingWhitespace;
            }
            const float prevX = (prevW <= availW)
                ? (textLeft + (availW - prevW) * 0.5f)
                : textLeft;
            const float prevY = shapeRect.top - 8.0f * slide;
            const float prevAlpha = (0.34f + 0.38f * playMix) * alpha * (1.0f - slide);
            auto prevBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, prevAlpha));
            dc->DrawTextLayout(D2D1::Point2F(prevX, prevY), prevLayout.Get(), prevBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
    }

    // Current lyric line with live Apple Music word-by-word karaoke sweep
    if (currLayout) {
        float drawX = textLeft;
        if (!needsHorizontalPan) {
            drawX = textLeft + (availW - currTextW) * 0.5f;
        } else {
            const float pan = ComputeLongLinePanOffset(
                currLayout.Get(),
                state.collapsedActiveLine,
                state.playbackPosMs,
                currTextW,
                availW
            );
            drawX = textLeft - pan;
        }
        const float drawY = shapeRect.top + 8.0f * (1.0f - slide);
        const float curAlpha = alpha * slide;

        if (state.collapsedActiveLine != nullptr && state.collapsedActiveLine->text == currText) {
            DrawKaraokeTextLayout(
                dc,
                currLayout.Get(),
                *state.collapsedActiveLine,
                D2D1::Point2F(drawX, drawY),
                state.playbackPosMs,
                (0.42f + 0.56f * playMix) * curAlpha,
                (0.25f + 0.31f * playMix) * curAlpha
            );
        } else {
            const float plainAlpha = (0.44f + 0.48f * playMix) * curAlpha;
            auto textBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, plainAlpha));
            dc->DrawTextLayout(
                D2D1::Point2F(drawX, drawY),
                currLayout.Get(),
                textBrush.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE
            );
        }
    }

    if (pushedFadeLayer) {
        dc->PopLayer();
    } else {
        dc->PopAxisAlignedClip();
    }
}

} // namespace yland
