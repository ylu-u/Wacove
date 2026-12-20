#pragma once

#include "LyricsService.h"
#include "Renderer.h"

#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

namespace yland {

struct UiRenderState;

// Reusable Apple Music word-by-word karaoke sweep renderer (used by both expanded and collapsed views).
void DrawKaraokeTextLayout(
    ID2D1DeviceContext* dc,
    IDWriteTextLayout* layout,
    const LyricLine& line,
    D2D1_POINT_2F origin,
    int64_t posMs,
    float brightAlpha,
    float dimAlpha
);

class LyricsRenderer {
public:
    LyricsRenderer() = default;
    ~LyricsRenderer();

    LyricsRenderer(const LyricsRenderer&) = delete;
    LyricsRenderer& operator=(const LyricsRenderer&) = delete;

    static int FindActiveLineIndex(const std::vector<LyricLine>& lines, int64_t posMs);

    void ClearCache();

    // Ensures DirectWrite layouts are cached for the current song, column width, and translation flag.
    void EnsureLayouts(Renderer& renderer, const LyricsSnapshot& snapshot, float colWidth, bool showTranslation);

    // Computes target scroll Y for activeIdx and advances per-line smooth focus weights.
    float UpdateScrollAndFocus(int activeIdx, float viewportH, float dt, bool snapFocus);

    bool HasActiveFocusTransition() const { return m_focusAnimating; }

    void DrawExpandedLyrics(
        Renderer& renderer,
        const D2D1_RECT_F& viewportRect,
        const UiRenderState& state
    );

private:
    struct CachedLine {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> mainLayout;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> transLayout;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> blurredBmp;
        int blurredTier = 0; // 0 = none, 1 = adjacent (±1), 2 = far (±2+), 3 = intro lead
        float blurredDipW = 0.0f;
        float blurredDipH = 0.0f;
        float mainHeight = 0.0f;
        float transHeight = 0.0f;
        float blockHeight = 0.0f;
        float topY = 0.0f;
        float focus = 0.0f;
    };

    bool EnsureBlurScratch(ID2D1Factory1* factory, uint32_t minW, uint32_t minH, float dpi);
    void ReleaseBlurScratch();
    bool RasterizeAndBlurLine(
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
    );

    uint64_t m_cachedVersion = 0;
    uint64_t m_cachedDeviceGen = 0;
    int m_cachedWidthKey = 0;
    bool m_cachedShowTrans = true;
    bool m_focusAnimating = false;
    std::vector<CachedLine> m_lines;

    // Lightweight reusable software scratch surface for Apple Music soft diffusion blur (zero WARP bloat)
    HDC m_blurMemDC = nullptr;
    HBITMAP m_blurDib = nullptr;
    HGDIOBJ m_blurOldBmp = nullptr;
    uint32_t* m_blurPixels = nullptr;
    uint32_t m_blurCapW = 0;
    uint32_t m_blurCapH = 0;
    float m_blurDpi = 0.0f;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_blurRT;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_blurDC;
    std::vector<uint8_t> m_alphaSrc;
    std::vector<uint8_t> m_alphaTmp;
    std::vector<uint32_t> m_blurredOut;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_dynamicBlurBmp;
    uint32_t m_dynamicBmpW = 0;
    uint32_t m_dynamicBmpH = 0;
};

} // namespace yland
