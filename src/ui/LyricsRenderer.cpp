#include "ui/LyricsRenderer.h"
#include "ui/Pages.h"

#include <algorithm>
#include <cmath>

namespace yland {

namespace {

constexpr float kBlurPadDip = 6.0f;

float Lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> CreateVerticalVignetteBrush(
    ID2D1DeviceContext* dc,
    float top,
    float bottom
) {
    D2D1_GRADIENT_STOP stops[4] = {
        { 0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) },
        { 0.15f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) },
        { 0.85f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) },
        { 1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) }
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

// Builds a normalized 1D separable diffusion kernel (86% crisp Gaussian core + 14% 2.05x soft bloom halo)
// quantized to 16.16 fixed-point weights summing to exactly 65536.
int BuildDiffusionKernel(float sigmaCorePx, uint32_t outWeights[25]) {
    if (sigmaCorePx < 0.16f) {
        outWeights[0] = 65536u;
        return 0;
    }

    const float sigmaHaloPx = sigmaCorePx * 2.05f;
    const int radius = std::clamp(static_cast<int>(std::ceil(sigmaHaloPx * 2.35f)), 1, 12);
    const int count = radius * 2 + 1;

    float core[25]{};
    float halo[25]{};
    float sumCore = 0.0f;
    float sumHalo = 0.0f;
    const float inv2Core2 = 0.5f / (sigmaCorePx * sigmaCorePx);
    const float inv2Halo2 = 0.5f / (sigmaHaloPx * sigmaHaloPx);

    for (int i = 0; i < count; ++i) {
        const float d = static_cast<float>(i - radius);
        const float d2 = d * d;
        core[i] = std::exp(-d2 * inv2Core2);
        halo[i] = std::exp(-d2 * inv2Halo2);
        sumCore += core[i];
        sumHalo += halo[i];
    }

    uint32_t sumFixed = 0u;
    for (int i = 0; i < count; ++i) {
        const float w = 0.86f * (core[i] / sumCore) + 0.14f * (halo[i] / sumHalo);
        const uint32_t q = static_cast<uint32_t>(std::lround(w * 65536.0f));
        outWeights[i] = q;
        sumFixed += q;
    }

    // Absorb any +-1 rounding remainder into the center tap so energy is strictly preserved
    if (sumFixed < 65536u) {
        outWeights[radius] += (65536u - sumFixed);
    } else if (sumFixed > 65536u && outWeights[radius] >= (sumFixed - 65536u)) {
        outWeights[radius] -= (sumFixed - 65536u);
    }
    return radius;
}

} // namespace

void DrawKaraokeTextLayout(
    ID2D1DeviceContext* dc,
    IDWriteTextLayout* layout,
    const LyricLine& line,
    D2D1_POINT_2F origin,
    int64_t posMs,
    float brightAlpha,
    float dimAlpha
) {
    if (!dc || !layout || line.text.empty()) {
        return;
    }

    brightAlpha = std::clamp(brightAlpha, 0.0f, 1.0f);
    dimAlpha = std::clamp(dimAlpha, 0.0f, 1.0f);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brightBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> dimBrush;
    if (FAILED(dc->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, brightAlpha), &brightBrush)) ||
        FAILED(dc->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, dimAlpha), &dimBrush))) {
        return;
    }

    // LRC line without word-level timing: smooth uniform bright highlight
    if (line.words.empty()) {
        dc->DrawTextLayout(origin, layout, brightBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        return;
    }

    const int64_t relMs = posMs + 45 - line.startMs;
    if (relMs <= 0) {
        dc->DrawTextLayout(origin, layout, dimBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        return;
    }

    const uint32_t fullLen = static_cast<uint32_t>(line.text.size());
    layout->SetDrawingEffect(dimBrush.Get(), DWRITE_TEXT_RANGE{ 0, fullLen });

    std::vector<Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>> sweepBrushes;

    for (const auto& w : line.words) {
        if (w.textLen == 0 || w.textStart >= fullLen) {
            continue;
        }
        const uint32_t safeLen = std::min(w.textLen, fullLen - w.textStart);
        const int64_t wStart = w.offsetMs;
        const int64_t wDur = std::max<int64_t>(0, w.durationMs);
        const int64_t wEnd = wStart + wDur;

        if (relMs >= wEnd || (wDur == 0 && relMs >= wStart)) {
            layout->SetDrawingEffect(brightBrush.Get(), DWRITE_TEXT_RANGE{ w.textStart, safeLen });
        } else if (relMs > wStart && wDur > 0) {
            const float p = std::clamp(static_cast<float>(relMs - wStart) / static_cast<float>(wDur), 0.0f, 1.0f);

            DWRITE_HIT_TEST_METRICS metricsBuf[8]{};
            UINT32 actualCount = 0;
            HRESULT hr = layout->HitTestTextRange(w.textStart, safeLen, 0.0f, 0.0f, metricsBuf, 8, &actualCount);
            if (SUCCEEDED(hr) && actualCount > 0) {
                for (UINT32 m = 0; m < std::min<UINT32>(actualCount, 8u); ++m) {
                    const auto& hm = metricsBuf[m];
                    const float x0 = origin.x + hm.left;
                    const float x1 = origin.x + hm.left + std::max(hm.width, 1.0f);
                    const float feather = std::clamp((x1 - x0) * 0.42f, 6.0f, 18.0f);
                    const float sweepX = Lerp(x0 - feather, x1 + feather, p);

                    D2D1_GRADIENT_STOP stops[2] = {
                        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, brightAlpha) },
                        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, dimAlpha) }
                    };
                    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
                    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> grad;
                    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &coll)) &&
                        SUCCEEDED(dc->CreateLinearGradientBrush(
                            D2D1::LinearGradientBrushProperties(
                                D2D1::Point2F(sweepX - feather, origin.y),
                                D2D1::Point2F(sweepX + feather, origin.y)
                            ),
                            coll.Get(),
                            &grad
                        ))) {
                        layout->SetDrawingEffect(grad.Get(), DWRITE_TEXT_RANGE{ hm.textPosition, hm.length });
                        sweepBrushes.push_back(std::move(grad));
                    }
                }
            } else {
                layout->SetDrawingEffect(brightBrush.Get(), DWRITE_TEXT_RANGE{ w.textStart, safeLen });
            }
        }
    }

    dc->DrawTextLayout(origin, layout, dimBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);

    // Always detach device-dependent D2D brushes from cached IDWriteTextLayout immediately
    layout->SetDrawingEffect(nullptr, DWRITE_TEXT_RANGE{ 0, fullLen });
}

LyricsRenderer::~LyricsRenderer() {
    ClearCache();
    ReleaseBlurScratch();
}

int LyricsRenderer::FindActiveLineIndex(const std::vector<LyricLine>& lines, int64_t posMs) {
    if (lines.empty()) {
        return -1;
    }
    const int64_t queryMs = posMs + 65;
    if (queryMs < lines[0].startMs) {
        return -1;
    }
    auto it = std::upper_bound(
        lines.begin(),
        lines.end(),
        queryMs,
        [](int64_t t, const LyricLine& l) { return t < l.startMs; }
    );
    return static_cast<int>(std::distance(lines.begin(), it)) - 1;
}

void LyricsRenderer::ClearCache() {
    m_lines.clear();
    m_dynamicBlurBmp.Reset();
    m_dynamicBmpW = 0;
    m_dynamicBmpH = 0;
    m_cachedVersion = 0;
    m_cachedDeviceGen = 0;
    m_cachedWidthKey = 0;
    m_focusAnimating = false;
}

void LyricsRenderer::ReleaseBlurScratch() {
    m_blurDC.Reset();
    m_blurRT.Reset();
    if (m_blurMemDC) {
        if (m_blurOldBmp) {
            SelectObject(m_blurMemDC, m_blurOldBmp);
            m_blurOldBmp = nullptr;
        }
        DeleteDC(m_blurMemDC);
        m_blurMemDC = nullptr;
    }
    if (m_blurDib) {
        DeleteObject(m_blurDib);
        m_blurDib = nullptr;
    }
    m_blurPixels = nullptr;
    m_blurCapW = 0;
    m_blurCapH = 0;
    m_blurDpi = 0.0f;
}

bool LyricsRenderer::EnsureBlurScratch(ID2D1Factory1* factory, uint32_t minW, uint32_t minH, float dpi) {
    if (!factory || minW == 0 || minH == 0) {
        return false;
    }
    dpi = (dpi > 0.0f) ? dpi : 96.0f;
    if (m_blurDC && m_blurRT && m_blurPixels &&
        minW <= m_blurCapW && minH <= m_blurCapH && std::fabs(dpi - m_blurDpi) < 0.1f) {
        return true;
    }

    const uint32_t capW = std::max(m_blurCapW, (minW + 31u) & ~31u);
    const uint32_t capH = std::max(m_blurCapH, (minH + 31u) & ~31u);
    ReleaseBlurScratch();

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(capW);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(capH); // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    m_blurDib = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!m_blurDib || !bits) {
        ReleaseBlurScratch();
        return false;
    }
    m_blurPixels = static_cast<uint32_t*>(bits);

    m_blurMemDC = CreateCompatibleDC(nullptr);
    if (!m_blurMemDC) {
        ReleaseBlurScratch();
        return false;
    }
    m_blurOldBmp = SelectObject(m_blurMemDC, m_blurDib);

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi,
        dpi,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT
    );
    if (FAILED(factory->CreateDCRenderTarget(&props, &m_blurRT)) || !m_blurRT ||
        FAILED(m_blurRT.As(&m_blurDC)) || !m_blurDC) {
        ReleaseBlurScratch();
        return false;
    }

    m_blurDC->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    m_blurDC->SetUnitMode(D2D1_UNIT_MODE_DIPS);
    m_blurCapW = capW;
    m_blurCapH = capH;
    m_blurDpi = dpi;
    return true;
}

bool LyricsRenderer::RasterizeAndBlurLine(
    Renderer& renderer,
    const CachedLine& cl,
    const LyricLine& src,
    float colWidth,
    float sigmaCoreDip,
    bool liveKaraoke,
    int64_t posMs,
    float brightAlpha,
    float dimAlpha,
    float transAlpha,
    uint32_t& outW,
    uint32_t& outH
) {
    const float dpi = renderer.Dpi();
    const float pxScale = std::max(dpi / 96.0f, 0.5f);
    const float totalDipW = colWidth + 2.0f * kBlurPadDip;
    const float totalDipH = cl.blockHeight + 2.0f * kBlurPadDip;

    outW = std::max<uint32_t>(4u, static_cast<uint32_t>(std::ceil(totalDipW * pxScale)));
    outH = std::max<uint32_t>(4u, static_cast<uint32_t>(std::ceil(totalDipH * pxScale)));

    if (!EnsureBlurScratch(renderer.D2DFactory(), outW, outH, dpi)) {
        return false;
    }

    RECT bindRc{ 0, 0, static_cast<LONG>(outW), static_cast<LONG>(outH) };
    if (FAILED(m_blurRT->BindDC(m_blurMemDC, &bindRc))) {
        return false;
    }

    m_blurDC->BeginDraw();
    m_blurDC->SetTransform(D2D1::Matrix3x2F::Identity());
    m_blurDC->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    if (cl.mainLayout) {
        const D2D1_POINT_2F mainOrigin = D2D1::Point2F(kBlurPadDip, kBlurPadDip);
        if (liveKaraoke) {
            DrawKaraokeTextLayout(m_blurDC.Get(), cl.mainLayout.Get(), src, mainOrigin, posMs, brightAlpha, dimAlpha);
        } else {
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> mainBrush;
            if (SUCCEEDED(m_blurDC->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, brightAlpha), &mainBrush))) {
                m_blurDC->DrawTextLayout(mainOrigin, cl.mainLayout.Get(), mainBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
            }
        }
    }

    if (cl.transLayout && transAlpha > 0.002f) {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> transBrush;
        if (SUCCEEDED(m_blurDC->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, transAlpha), &transBrush))) {
            m_blurDC->DrawTextLayout(
                D2D1::Point2F(kBlurPadDip, kBlurPadDip + cl.mainHeight + 2.5f),
                cl.transLayout.Get(),
                transBrush.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE
            );
        }
    }

    if (FAILED(m_blurDC->EndDraw())) {
        return false;
    }
    GdiFlush();

    const size_t pixelCount = static_cast<size_t>(outW) * static_cast<size_t>(outH);
    m_alphaSrc.resize(pixelCount);
    m_alphaTmp.resize(pixelCount);
    m_blurredOut.resize(pixelCount);

    // Extract alpha channel from top-down GDI DIB (note row pitch is m_blurCapW)
    for (uint32_t y = 0; y < outH; ++y) {
        const uint32_t* dibRow = m_blurPixels + static_cast<size_t>(y) * m_blurCapW;
        uint8_t* dstRow = m_alphaSrc.data() + static_cast<size_t>(y) * outW;
        for (uint32_t x = 0; x < outW; ++x) {
            dstRow[x] = static_cast<uint8_t>(dibRow[x] >> 24);
        }
    }

    uint32_t weights[25]{};
    const int radius = BuildDiffusionKernel(sigmaCoreDip * pxScale, weights);
    const int wInt = static_cast<int>(outW);
    const int hInt = static_cast<int>(outH);

    if (radius == 0) {
        for (size_t i = 0; i < pixelCount; ++i) {
            m_blurredOut[i] = 0x01010101u * static_cast<uint32_t>(m_alphaSrc[i]);
        }
        return true;
    }

    // Horizontal pass (m_alphaSrc -> m_alphaTmp)
    for (int y = 0; y < hInt; ++y) {
        const uint8_t* srcRow = m_alphaSrc.data() + static_cast<size_t>(y) * outW;
        uint8_t* tmpRow = m_alphaTmp.data() + static_cast<size_t>(y) * outW;
        for (int x = 0; x < wInt; ++x) {
            uint32_t acc = 32768u;
            for (int k = -radius; k <= radius; ++k) {
                const int sx = std::clamp(x + k, 0, wInt - 1);
                acc += static_cast<uint32_t>(srcRow[sx]) * weights[k + radius];
            }
            tmpRow[x] = static_cast<uint8_t>(std::min<uint32_t>(acc >> 16, 255u));
        }
    }

    // Vertical pass (m_alphaTmp -> m_blurredOut premultiplied pure-white PBGRA)
    for (int y = 0; y < hInt; ++y) {
        uint32_t* outRow = m_blurredOut.data() + static_cast<size_t>(y) * outW;
        for (int x = 0; x < wInt; ++x) {
            uint32_t acc = 32768u;
            for (int k = -radius; k <= radius; ++k) {
                const int sy = std::clamp(y + k, 0, hInt - 1);
                acc += static_cast<uint32_t>(m_alphaTmp[static_cast<size_t>(sy) * outW + x]) * weights[k + radius];
            }
            const uint32_t a = std::min<uint32_t>(acc >> 16, 255u);
            outRow[x] = 0x01010101u * a;
        }
    }

    return true;
}

void LyricsRenderer::EnsureLayouts(Renderer& renderer, const LyricsSnapshot& snapshot, float colWidth, bool showTranslation) {
    if (snapshot.status != LyricsStatus::Ready || !snapshot.lines || snapshot.lines->empty() || colWidth < 20.0f) {
        if (!m_lines.empty()) {
            ClearCache();
        }
        return;
    }

    const uint64_t devGen = renderer.DeviceGeneration();
    const int widthKey = static_cast<int>(std::lround(colWidth * 2.0f));
    if (m_cachedVersion == snapshot.version && m_cachedDeviceGen == devGen &&
        m_cachedWidthKey == widthKey && m_cachedShowTrans == showTranslation) {
        return;
    }

    m_lines.clear();
    m_dynamicBlurBmp.Reset();
    m_dynamicBmpW = 0;
    m_dynamicBmpH = 0;
    m_cachedVersion = snapshot.version;
    m_cachedDeviceGen = devGen;
    m_cachedWidthKey = widthKey;
    m_cachedShowTrans = showTranslation;
    m_focusAnimating = false;

    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    if (!dwrite || !fonts.lyricMain) {
        return;
    }

    constexpr float kTransGap = 2.5f;
    constexpr float kLineGap = 12.0f;
    const auto& src = *snapshot.lines;
    m_lines.reserve(src.size());

    float curY = 0.0f;
    for (const auto& line : src) {
        CachedLine cl{};
        cl.topY = curY;

        if (SUCCEEDED(dwrite->CreateTextLayout(
            line.text.c_str(),
            static_cast<UINT32>(line.text.size()),
            fonts.lyricMain.Get(),
            colWidth,
            1000.0f,
            &cl.mainLayout
        )) && cl.mainLayout) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(cl.mainLayout->GetMetrics(&tm))) {
                cl.mainHeight = std::max(tm.height, 18.0f);
            }
        }

        if (showTranslation && !line.translation.empty() && fonts.lyricTrans) {
            if (SUCCEEDED(dwrite->CreateTextLayout(
                line.translation.c_str(),
                static_cast<UINT32>(line.translation.size()),
                fonts.lyricTrans.Get(),
                colWidth,
                1000.0f,
                &cl.transLayout
            )) && cl.transLayout) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(cl.transLayout->GetMetrics(&tm))) {
                    cl.transHeight = std::max(tm.height, 14.0f);
                }
            }
        }

        cl.blockHeight = cl.mainHeight + (cl.transLayout ? (kTransGap + cl.transHeight) : 0.0f);
        curY += cl.blockHeight + kLineGap;
        m_lines.push_back(std::move(cl));
    }
}

float LyricsRenderer::UpdateScrollAndFocus(int activeIdx, float viewportH, float dt, bool snapFocus) {
    if (m_lines.empty()) {
        m_focusAnimating = false;
        return 0.0f;
    }

    const int n = static_cast<int>(m_lines.size());
    const int focusIdx = std::clamp(activeIdx < 0 ? 0 : activeIdx, 0, n - 1);
    const auto& focusLine = m_lines[static_cast<size_t>(focusIdx)];

    const float centerOffset = (viewportH - focusLine.blockHeight) * 0.5f;
    const float targetScrollY = focusLine.topY - centerOffset;

    const float blend = snapFocus ? 1.0f : (1.0f - std::exp(-std::max(dt, 0.0f) * 13.0f));
    bool anyMoving = false;
    for (int i = 0; i < n; ++i) {
        const float target = (i == activeIdx) ? 1.0f : 0.0f;
        float& f = m_lines[static_cast<size_t>(i)].focus;
        if (snapFocus) {
            f = target;
        } else {
            f += (target - f) * blend;
            if (std::fabs(target - f) < 0.004f) {
                f = target;
            } else {
                anyMoving = true;
            }
        }
    }
    m_focusAnimating = anyMoving;
    return targetScrollY;
}

void LyricsRenderer::DrawExpandedLyrics(
    Renderer& renderer,
    const D2D1_RECT_F& viewportRect,
    const UiRenderState& state
) {
    if (!state.lyrics || state.lyrics->status != LyricsStatus::Ready ||
        !state.lyrics->lines || state.lyrics->lines->empty()) {
        return;
    }

    const float colWidth = viewportRect.right - viewportRect.left;
    if (colWidth < 20.0f || viewportRect.bottom <= viewportRect.top + 10.0f) {
        return;
    }

    EnsureLayouts(renderer, *state.lyrics, colWidth, state.showTranslation);
    const auto& srcLines = *state.lyrics->lines;
    if (m_lines.size() != srcLines.size()) {
        return;
    }

    auto* dc = renderer.DC();
    auto vignetteBrush = CreateVerticalVignetteBrush(dc, viewportRect.top, viewportRect.bottom);
    if (!vignetteBrush) {
        return;
    }

    const int activeIdx = state.activeLyricIndex;
    const int n = static_cast<int>(m_lines.size());
    const int focusRef = std::clamp(activeIdx < 0 ? 0 : activeIdx, 0, n - 1);

    // Keep at most ~11 nearby blurred line bitmaps cached (<0.5 MB total memory)
    for (int i = 0; i < n; ++i) {
        if (std::abs(i - focusRef) > 5 && m_lines[static_cast<size_t>(i)].blurredBmp) {
            m_lines[static_cast<size_t>(i)].blurredBmp.Reset();
            m_lines[static_cast<size_t>(i)].blurredTier = 0;
        }
    }

    D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
        viewportRect,
        nullptr,
        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::IdentityMatrix(),
        1.0f,
        vignetteBrush.Get(),
        D2D1_LAYER_OPTIONS1_NONE
    );
    dc->PushLayer(lp, nullptr);

    D2D1_MATRIX_3X2_F savedTransform{};
    dc->GetTransform(&savedTransform);

    const float scrollY = state.lyricScrollY;
    const float dpi = renderer.Dpi();
    const float pxScale = std::max(dpi / 96.0f, 0.5f);

    for (int i = 0; i < n; ++i) {
        auto& cl = m_lines[static_cast<size_t>(i)];
        const auto& src = srcLines[static_cast<size_t>(i)];
        const float lineY = viewportRect.top + cl.topY - scrollY;

        if (lineY + cl.blockHeight < viewportRect.top - 10.0f) {
            continue;
        }
        if (lineY > viewportRect.bottom + 10.0f) {
            break;
        }

        const float f = std::clamp(cl.focus, 0.0f, 1.0f);
        float inactiveScale = 0.87f;
        float inactiveAlpha = 0.20f;
        int blurTier = 2;
        float sigmaDip = 1.15f;

        if (activeIdx < 0) {
            // Intro state before first vocal line
            if (i == 0) {
                inactiveScale = 0.97f;
                inactiveAlpha = 0.52f;
                blurTier = 3;
                sigmaDip = 0.45f;
            } else if (i == 1) {
                inactiveScale = 0.91f;
                inactiveAlpha = 0.34f;
                blurTier = 1;
                sigmaDip = 0.78f;
            } else {
                inactiveScale = 0.87f;
                inactiveAlpha = 0.20f;
                blurTier = 2;
                sigmaDip = 1.15f;
            }
        } else {
            const int delta = i - activeIdx;
            if (delta == 1) {
                inactiveScale = 0.92f;
                inactiveAlpha = 0.43f;
                blurTier = 1;
                sigmaDip = 0.78f;
            } else if (delta == -1) {
                inactiveScale = 0.91f;
                inactiveAlpha = 0.39f;
                blurTier = 1;
                sigmaDip = 0.78f;
            } else if (delta == 0) {
                inactiveScale = 0.92f;
                inactiveAlpha = 0.43f;
                blurTier = 1;
                sigmaDip = 0.78f;
            } else {
                inactiveScale = 0.87f;
                inactiveAlpha = 0.20f;
                blurTier = 2;
                sigmaDip = 1.15f;
            }
        }

        const float scale = Lerp(inactiveScale, 1.0f, f);
        const float pivotY = lineY + cl.blockHeight * 0.5f;

        if (std::fabs(scale - 1.0f) > 0.001f) {
            dc->SetTransform(
                D2D1::Matrix3x2F::Scale(scale, scale, D2D1::Point2F(viewportRect.left, pivotY)) *
                savedTransform
            );
        } else {
            dc->SetTransform(savedTransform);
        }

        bool drewBlurred = false;

        if (f <= 0.005f) {
            // Settled inactive line: lazy-cached Apple Music soft diffusion bitmap (0.00 ms steady-state cost)
            if (!cl.blurredBmp || cl.blurredTier != blurTier) {
                uint32_t bmpW = 0, bmpH = 0;
                if (RasterizeAndBlurLine(renderer, cl, src, colWidth, sigmaDip, false, 0, 1.0f, 1.0f, 0.65f, bmpW, bmpH)) {
                    cl.blurredBmp = renderer.CreateBitmapFromPBGRA(
                        reinterpret_cast<const uint8_t*>(m_blurredOut.data()),
                        bmpW, bmpH, bmpW * 4
                    );
                    if (cl.blurredBmp) {
                        cl.blurredTier = blurTier;
                        cl.blurredDipW = static_cast<float>(bmpW) / pxScale;
                        cl.blurredDipH = static_cast<float>(bmpH) / pxScale;
                    }
                }
            }
            if (cl.blurredBmp) {
                const D2D1_RECT_F dstRect = D2D1::RectF(
                    viewportRect.left - kBlurPadDip,
                    lineY - kBlurPadDip,
                    viewportRect.left - kBlurPadDip + cl.blurredDipW,
                    lineY - kBlurPadDip + cl.blurredDipH
                );
                dc->DrawBitmap(cl.blurredBmp.Get(), dstRect, inactiveAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                drewBlurred = true;
            }
        } else if (f < 0.96f) {
            // Smooth optical focus pull transition during ~220ms line switch
            const float u = f / 0.96f;
            const float focusSmooth = u * u * (3.0f - 2.0f * u);
            const float dynSigmaDip = sigmaDip * (1.0f - focusSmooth);
            if (dynSigmaDip * pxScale >= 0.16f) {
                const float brightAlpha = Lerp(inactiveAlpha, 0.98f, f);
                const float dimAlpha = Lerp(inactiveAlpha, 0.38f, f);
                const float transAlpha = Lerp(inactiveAlpha * 0.65f, 0.60f, f);
                uint32_t bmpW = 0, bmpH = 0;
                if (RasterizeAndBlurLine(
                    renderer, cl, src, colWidth, dynSigmaDip,
                    true, state.playbackPosMs, brightAlpha, dimAlpha, transAlpha,
                    bmpW, bmpH
                )) {
                    if (!m_dynamicBlurBmp || bmpW > m_dynamicBmpW || bmpH > m_dynamicBmpH) {
                        const uint32_t allocW = std::max(m_dynamicBmpW, (bmpW + 31u) & ~31u);
                        const uint32_t allocH = std::max(m_dynamicBmpH, (bmpH + 31u) & ~31u);
                        m_dynamicBlurBmp.Reset();
                        D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
                            D2D1_BITMAP_OPTIONS_NONE,
                            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                            dpi,
                            dpi
                        );
                        if (SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(allocW, allocH), nullptr, 0, bp, &m_dynamicBlurBmp))) {
                            m_dynamicBmpW = allocW;
                            m_dynamicBmpH = allocH;
                        }
                    }
                    if (m_dynamicBlurBmp) {
                        const D2D1_RECT_U copyRc = D2D1::RectU(0, 0, bmpW, bmpH);
                        if (SUCCEEDED(m_dynamicBlurBmp->CopyFromMemory(&copyRc, m_blurredOut.data(), bmpW * 4))) {
                            const float dipW = static_cast<float>(bmpW) / pxScale;
                            const float dipH = static_cast<float>(bmpH) / pxScale;
                            const D2D1_RECT_F dstRect = D2D1::RectF(
                                viewportRect.left - kBlurPadDip,
                                lineY - kBlurPadDip,
                                viewportRect.left - kBlurPadDip + dipW,
                                lineY - kBlurPadDip + dipH
                            );
                            const D2D1_RECT_F srcRect = D2D1::RectF(0.0f, 0.0f, dipW, dipH);
                            dc->DrawBitmap(m_dynamicBlurBmp.Get(), dstRect, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &srcRect);
                            drewBlurred = true;
                        }
                    }
                }
            }
        }

        if (!drewBlurred) {
            if (cl.mainLayout) {
                const D2D1_POINT_2F origin = D2D1::Point2F(viewportRect.left, lineY);
                if (f > 0.01f) {
                    const float brightAlpha = Lerp(inactiveAlpha, 0.98f, f);
                    const float dimAlpha = Lerp(inactiveAlpha, 0.38f, f);
                    DrawKaraokeTextLayout(dc, cl.mainLayout.Get(), src, origin, state.playbackPosMs, brightAlpha, dimAlpha);
                } else {
                    auto brush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, inactiveAlpha));
                    dc->DrawTextLayout(origin, cl.mainLayout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
                }
            }

            if (cl.transLayout) {
                const float transAlpha = Lerp(inactiveAlpha * 0.65f, 0.60f, f);
                auto transBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, transAlpha));
                dc->DrawTextLayout(
                    D2D1::Point2F(viewportRect.left, lineY + cl.mainHeight + 2.5f),
                    cl.transLayout.Get(),
                    transBrush.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_NONE
                );
            }
        }
    }

    dc->SetTransform(savedTransform);
    dc->PopLayer();
}

} // namespace yland
