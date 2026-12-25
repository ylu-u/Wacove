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
    const bool hasMedia = (state.media && state.media->hasSession);
    const size_t drawerCount = (state.drawer) ? state.drawer->files.size() : 0;
    if (alpha <= 0.005f || (!hasMedia && drawerCount == 0)) {
        return;
    }

    auto* dc = renderer.DC();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();

    const float pillH = shapeRect.bottom - shapeRect.top;
    const float cy = (shapeRect.top + shapeRect.bottom) * 0.5f;

    auto drawMiniDrawerStack = [&](float rightEdge, float& outLeftEdge) {
        const float badgeW = (drawerCount >= 10) ? 18.0f : 14.0f;
        const float badgeH = 14.0f;
        const D2D1_RECT_F badgeRc = D2D1::RectF(rightEdge - badgeW, cy - badgeH * 0.5f, rightEdge, cy + badgeH * 0.5f);
        dc->FillRoundedRectangle(D2D1::RoundedRect(badgeRc, 7.0f, 7.0f),
                                 renderer.Brush(D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.88f * alpha)).Get());
        if (auto* bFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_BOLD, 8.6f)) {
            bFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            bFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            wchar_t numBuf[16]{};
            _snwprintf_s(numBuf, _TRUNCATE, L"%zu", std::min<size_t>(drawerCount, 99));
            dc->DrawTextW(numBuf, static_cast<UINT32>(wcslen(numBuf)), bFmt, badgeRc,
                          renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f * alpha)).Get());
        }

        const float thumbSz = 16.5f;
        const float tcx = badgeRc.left - 13.0f;
        const DrawerFileItem& topFile = state.drawer->files.front();
        D2D1_MATRIX_3X2_F prevTf{};
        dc->GetTransform(&prevTf);

        if (drawerCount >= 2) {
            dc->SetTransform(D2D1::Matrix3x2F::Rotation(-8.5f) * D2D1::Matrix3x2F::Translation(tcx + 3.0f, cy - 1.2f) * prevTf);
            const D2D1_RECT_F backRc = D2D1::RectF(-thumbSz * 0.5f, -thumbSz * 0.5f, thumbSz * 0.5f, thumbSz * 0.5f);
            dc->FillRoundedRectangle(D2D1::RoundedRect(backRc, 4.0f, 4.0f),
                                     renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f * alpha)).Get());
        }

        dc->SetTransform(D2D1::Matrix3x2F::Rotation(-8.5f) * D2D1::Matrix3x2F::Translation(tcx, cy) * prevTf);
        const D2D1_RECT_F frontRc = D2D1::RectF(-thumbSz * 0.5f, -thumbSz * 0.5f, thumbSz * 0.5f, thumbSz * 0.5f);
        dc->FillRoundedRectangle(D2D1::RoundedRect(frontRc, 4.2f, 4.2f),
                                 renderer.Brush(D2D1::ColorF(0.18f, 0.19f, 0.22f, 0.96f * alpha)).Get());
        ID2D1Bitmap1* bmp = nullptr;
        if (state.resolveDrawerBitmap && topFile.thumbPixels && topFile.thumbW > 0 && topFile.thumbH > 0) {
            bmp = state.resolveDrawerBitmap(topFile.id, topFile.thumbPixels->data(), topFile.thumbW, topFile.thumbH);
        }
        if (bmp) {
            Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> cg;
            if (SUCCEEDED(renderer.D2DFactory()->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(frontRc, 4.0f, 4.0f), &cg)) && cg) {
                D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                    frontRc, cg.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                    D2D1::IdentityMatrix(), alpha, nullptr, D2D1_LAYER_OPTIONS1_NONE
                );
                dc->PushLayer(lp, nullptr);
                dc->DrawBitmap(bmp, frontRc, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                dc->PopLayer();
            }
        } else {
            DrawIosTrayIcon(dc, renderer.D2DFactory(),
                            D2D1::RectF(-5.5f, -4.5f, 5.5f, 4.5f),
                            D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.85f * alpha));
        }
        dc->DrawRoundedRectangle(D2D1::RoundedRect(frontRc, 4.2f, 4.2f),
                                 renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.34f * alpha)).Get(), 0.75f);
        dc->SetTransform(prevTf);

        outLeftEdge = tcx - 12.0f;
    };

    // Drawer-only collapsed pill when no media is playing
    if (!hasMedia && drawerCount > 0) {
        const DrawerFileItem& topFile = state.drawer->files.front();
        const float leftX = shapeRect.left + 11.0f;
        const D2D1_RECT_F trayRc = D2D1::RectF(leftX, cy - 7.5f, leftX + 18.0f, cy + 7.5f);
        DrawIosTrayIcon(dc, renderer.D2DFactory(), trayRc, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f * alpha));

        float stackLeft = shapeRect.right - 10.0f;
        drawMiniDrawerStack(shapeRect.right - 9.0f, stackLeft);

        const std::wstring label = (drawerCount == 1) ? topFile.name : L"文件抽屉";
        if (dwrite && fonts.activityLyric && stackLeft - (trayRc.right + 7.0f) > 20.0f) {
            dc->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), fonts.activityLyric.Get(),
                          D2D1::RectF(trayRc.right + 7.0f, shapeRect.top, stackLeft - 5.0f, shapeRect.bottom),
                          renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f * alpha)).Get(),
                          D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        return;
    }

    const auto& media = *state.media;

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

    // Coexisting miniature Drawer stack on the right when Drawer also holds files
    float lyricRightLimit = shapeRect.right - 12.0f;
    if (drawerCount > 0) {
        float stackLeft = shapeRect.right - 12.0f;
        drawMiniDrawerStack(shapeRect.right - 9.0f, stackLeft);
        dc->DrawLine(D2D1::Point2F(stackLeft - 4.0f, cy - 8.5f),
                     D2D1::Point2F(stackLeft - 4.0f, cy + 8.5f),
                     renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f * alpha)).Get(), 0.85f);
        lyricRightLimit = stackLeft - 10.0f;
    }

    // Right: single-line synced lyric (or title fallback), dynamically sized notch with zero ellipsis flicker
    const float textLeft = coverRect.right + 8.5f;
    const float textRight = lyricRightLimit;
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
        textRight + 2.5f,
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
