#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace yland {

enum class GlyphIcon : size_t {
    Gamepad = 0,
    Mouse,
    Bolt,
    Keyboard,
    Phone,
    Earbuds,
    Headphones,
    Count
};

struct FontSet {
    std::wstring displayFamily;
    std::wstring textFamily;
    std::wstring iconFamily;
    bool hasPingFang = false;

    Microsoft::WRL::ComPtr<IDWriteTypography> tabularFigures;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> title;          // 16 semibold
    Microsoft::WRL::ComPtr<IDWriteTextFormat> subtitle;       // 12.5 regular
    Microsoft::WRL::ComPtr<IDWriteTextFormat> timeSmall;      // 13.5 semibold
    Microsoft::WRL::ComPtr<IDWriteTextFormat> albumTitle;     // 16 semibold
    Microsoft::WRL::ComPtr<IDWriteTextFormat> appLabel;       // 12 regular
    Microsoft::WRL::ComPtr<IDWriteTextFormat> emptyIcon;      // 28 icon
    Microsoft::WRL::ComPtr<IDWriteTextFormat> emptyTitle;     // 15 semibold
    Microsoft::WRL::ComPtr<IDWriteTextFormat> emptySubtitle;  // 12 regular
    Microsoft::WRL::ComPtr<IDWriteTextFormat> calDay;         // 12 regular
    Microsoft::WRL::ComPtr<IDWriteTextFormat> lyricMain;      // 17.5 bold wrapped
    Microsoft::WRL::ComPtr<IDWriteTextFormat> lyricTrans;     // 12.5 medium wrapped
    Microsoft::WRL::ComPtr<IDWriteTextFormat> activityLyric;  // 12.0 semibold no-wrap no-ellipsis
    Microsoft::WRL::ComPtr<IDWriteTextFormat> settingsLabel;  // 12.5 medium leading center
    Microsoft::WRL::ComPtr<IDWriteTextFormat> settingsValue;  // 11.5 semibold center center
    Microsoft::WRL::ComPtr<IDWriteTextFormat> notifTitle;     // 13.0 semibold leading center ellipsis
    Microsoft::WRL::ComPtr<IDWriteTextFormat> notifTag;       // 10.5 medium trailing center no-wrap
    Microsoft::WRL::ComPtr<IDWriteTextFormat> notifBody;      // 12.0 regular leading center ellipsis
    Microsoft::WRL::ComPtr<IDWriteTextFormat> notifBodyFull;  // 12.0 regular leading center no-wrap
};

class Renderer {
public:
    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool Initialize(HWND hwnd, uint32_t pixelWidth, uint32_t pixelHeight, float dpi);
    void Shutdown();

    bool Resize(uint32_t pixelWidth, uint32_t pixelHeight, float dpi);
    bool SetTypography(bool preferPingFang, int weightTier, int fontScalePercent);

    bool BeginFrame();
    bool EndFrame();

    ID2D1DeviceContext* DC() const { return m_d2dContext.Get(); }
    ID2D1Factory1* D2DFactory() const { return m_d2dFactory.Get(); }
    IDWriteFactory* DWriteFactory() const { return m_dwriteFactory.Get(); }
    ID2D1StrokeStyle* RoundStrokeStyle() const { return m_roundStrokeStyle.Get(); }
    const FontSet& Fonts() const { return m_fonts; }

    IDWriteTextFormat* GetWidgetTextFormat(
        const std::wstring& family,
        DWRITE_FONT_WEIGHT weight,
        float sizeDip
    );

    uint32_t PixelWidth() const { return m_pixelWidth; }
    uint32_t PixelHeight() const { return m_pixelHeight; }
    float Dpi() const { return m_dpi; }
    float DipWidth() const { return m_pixelWidth * 96.0f / m_dpi; }
    float DipHeight() const { return m_pixelHeight * 96.0f / m_dpi; }
    uint64_t DeviceGeneration() const { return m_deviceGeneration; }
    double LastRenderMs() const { return m_lastRenderMs; }

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> CreateBitmapFromPBGRA(
        const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t stride
    );
    ID2D1Bitmap1* GetGlyphBitmap(GlyphIcon icon);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> Brush(D2D1_COLOR_F color);

private:
    bool CreateDeviceIndependentResources();
    bool CreateSurface();
    void ReleaseSurface();
    bool HasFontFamily(const wchar_t* familyName);
    bool CreateTextFormat(
        const std::wstring& family,
        DWRITE_FONT_WEIGHT weight,
        float size,
        DWRITE_TEXT_ALIGNMENT hAlign,
        DWRITE_PARAGRAPH_ALIGNMENT vAlign,
        bool singleLineEllipsis,
        Microsoft::WRL::ComPtr<IDWriteTextFormat>& out
    );
    bool CreateFonts();

    HWND m_hwnd = nullptr;
    uint32_t m_pixelWidth = 1;
    uint32_t m_pixelHeight = 1;
    float m_dpi = 96.0f;
    uint64_t m_deviceGeneration = 0;

    int64_t m_qpcFreq = 1;
    int64_t m_frameStartQpc = 0;
    double m_lastRenderMs = 0.0;

    Microsoft::WRL::ComPtr<ID2D1Factory1> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwriteFactory;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> m_roundStrokeStyle;
    FontSet m_fonts;
    struct CachedWidgetFormat {
        std::wstring family;
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
        int sizeCentiDip = 0;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
    };
    std::vector<CachedWidgetFormat> m_widgetFormatCache;
    bool m_preferPingFang = true;
    int m_weightTier = 3;
    int m_fontScalePercent = 100;

    HDC m_memDC = nullptr;
    HBITMAP m_dib = nullptr;
    HGDIOBJ m_oldBmp = nullptr;
    void* m_bits = nullptr;

    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcRT;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_d2dContext;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_sharedBrush;
    std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap1>, static_cast<size_t>(GlyphIcon::Count)> m_glyphBitmaps;
    std::array<bool, static_cast<size_t>(GlyphIcon::Count)> m_glyphLoadAttempted{};
};

} // namespace yland
