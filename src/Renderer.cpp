#include "Renderer.h"
#include "Log.h"
#include "Resource.h"

#include <dwmapi.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>

namespace yland {

Renderer::~Renderer() {
    Shutdown();
}

bool Renderer::Initialize(HWND hwnd, uint32_t pixelWidth, uint32_t pixelHeight, float dpi) {
    m_hwnd = hwnd;
    m_pixelWidth = std::max(pixelWidth, 1u);
    m_pixelHeight = std::max(pixelHeight, 1u);
    m_dpi = (dpi > 0.0f) ? dpi : 96.0f;

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    m_qpcFreq = freq.QuadPart > 0 ? freq.QuadPart : 1;

    if (!CreateDeviceIndependentResources()) {
        return false;
    }
    return CreateSurface();
}

void Renderer::Shutdown() {
    ReleaseSurface();
    m_widgetFormatCache.clear();
    m_fonts = {};
    m_roundStrokeStyle.Reset();
    m_dwriteFactory.Reset();
    m_d2dFactory.Reset();
    m_hwnd = nullptr;
}

bool Renderer::CreateDeviceIndependentResources() {
    if (!m_d2dFactory) {
        D2D1_FACTORY_OPTIONS opts{};
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory1),
            &opts,
            reinterpret_cast<void**>(m_d2dFactory.GetAddressOf())
        );
        if (FAILED(hr)) {
            Log::Error(L"D2D1CreateFactory failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
    }

    if (!m_dwriteFactory) {
        HRESULT hr = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(m_dwriteFactory.GetAddressOf())
        );
        if (FAILED(hr)) {
            Log::Error(L"DWriteCreateFactory failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
    }

    if (!m_roundStrokeStyle && m_d2dFactory) {
        const D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND,
            10.0f,
            D2D1_DASH_STYLE_SOLID,
            0.0f
        );
        m_d2dFactory->CreateStrokeStyle(sp, nullptr, 0, &m_roundStrokeStyle);
    }

    return CreateFonts();
}

bool Renderer::HasFontFamily(const wchar_t* familyName, bool checkForUpdates) {
    Microsoft::WRL::ComPtr<IDWriteFontCollection> collection;
    if (FAILED(m_dwriteFactory->GetSystemFontCollection(&collection, checkForUpdates ? TRUE : FALSE))) {
        return false;
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(collection->FindFamilyName(familyName, &index, &exists))) {
        return false;
    }
    return exists == TRUE;
}

bool Renderer::CreateTextFormat(
    const std::wstring& family,
    DWRITE_FONT_WEIGHT weight,
    float size,
    DWRITE_TEXT_ALIGNMENT hAlign,
    DWRITE_PARAGRAPH_ALIGNMENT vAlign,
    bool singleLineEllipsis,
    Microsoft::WRL::ComPtr<IDWriteTextFormat>& out
) {
    out.Reset();
    HRESULT hr = m_dwriteFactory->CreateTextFormat(
        family.c_str(),
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        size,
        L"zh-CN",
        &out
    );
    if (FAILED(hr)) {
        return false;
    }
    out->SetTextAlignment(hAlign);
    out->SetParagraphAlignment(vAlign);
    if (singleLineEllipsis) {
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(m_dwriteFactory->CreateEllipsisTrimmingSign(out.Get(), &ellipsis))) {
            DWRITE_TRIMMING trimming{};
            trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            out->SetTrimming(&trimming, ellipsis.Get());
        }
    }
    return true;
}

bool Renderer::CreateFonts(bool checkForUpdates) {
    std::wstring pingFangName;
    static constexpr const wchar_t* kPingFangCandidates[] = {
        L"PingFang UI SC",
        L"PingFang SC",
        L"苹方-简",
        L"PingFang UI TC",
        L"PingFang TC"
    };
    bool firstCheck = checkForUpdates;
    for (const wchar_t* cand : kPingFangCandidates) {
        if (HasFontFamily(cand, firstCheck)) {
            pingFangName = cand;
            break;
        }
        firstCheck = false;
    }
    m_fonts.hasPingFang = !pingFangName.empty();

    if (m_preferPingFang && m_fonts.hasPingFang) {
        m_fonts.displayFamily = pingFangName;
        m_fonts.textFamily = pingFangName;
    } else {
        m_fonts.displayFamily = HasFontFamily(L"Segoe UI Variable Display")
            ? L"Segoe UI Variable Display"
            : L"Segoe UI";
        m_fonts.textFamily = HasFontFamily(L"Segoe UI Variable Text")
            ? L"Segoe UI Variable Text"
            : L"Segoe UI";
    }
    m_fonts.iconFamily = HasFontFamily(L"Segoe Fluent Icons")
        ? L"Segoe Fluent Icons"
        : L"Segoe MDL2 Assets";

    const int tier = std::clamp(m_weightTier, 0, 4);
    static constexpr DWRITE_FONT_WEIGHT kSecondaryWeights[5] = {
        DWRITE_FONT_WEIGHT_EXTRA_LIGHT,
        DWRITE_FONT_WEIGHT_LIGHT,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_WEIGHT_MEDIUM
    };
    static constexpr DWRITE_FONT_WEIGHT kSubEmphWeights[5] = {
        DWRITE_FONT_WEIGHT_LIGHT,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_WEIGHT_SEMI_BOLD
    };
    static constexpr DWRITE_FONT_WEIGHT kPrimaryWeights[5] = {
        DWRITE_FONT_WEIGHT_LIGHT,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_WEIGHT_BOLD
    };
    static constexpr DWRITE_FONT_WEIGHT kHeroWeights[5] = {
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_WEIGHT_BOLD,
        DWRITE_FONT_WEIGHT_EXTRA_BOLD
    };

    const DWRITE_FONT_WEIGHT wSec = kSecondaryWeights[tier];
    const DWRITE_FONT_WEIGHT wSub = kSubEmphWeights[tier];
    const DWRITE_FONT_WEIGHT wPri = kPrimaryWeights[tier];
    const DWRITE_FONT_WEIGHT wHero = kHeroWeights[tier];

    m_fonts.tabularFigures.Reset();
    if (SUCCEEDED(m_dwriteFactory->CreateTypography(&m_fonts.tabularFigures))) {
        DWRITE_FONT_FEATURE feat{};
        feat.nameTag = DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES;
        feat.parameter = 1;
        m_fonts.tabularFigures->AddFontFeature(feat);
    }

    // Rebased so 100% matches the former 110% golden visual proportion
    const float rawScale = std::clamp(static_cast<float>(m_fontScalePercent) / 100.0f, 0.75f, 1.35f);
    const float s = rawScale * 1.10f;
    const float sChrome = 1.0f + (s - 1.0f) * 0.55f;

    bool ok = true;
    ok &= CreateTextFormat(m_fonts.textFamily, wPri, std::clamp(15.5f * s, 12.0f, 22.0f),
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true, m_fonts.title);
    ok &= CreateTextFormat(m_fonts.textFamily, wSec, std::clamp(12.0f * s, 9.8f, 17.5f),
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true, m_fonts.subtitle);
    ok &= CreateTextFormat(m_fonts.textFamily, wPri, std::clamp(11.5f * sChrome, 9.8f, 14.5f),
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true, m_fonts.timeSmall);
    ok &= CreateTextFormat(m_fonts.textFamily, wPri, std::clamp(14.5f * s, 11.5f, 21.0f),
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true, m_fonts.albumTitle);
    ok &= CreateTextFormat(m_fonts.textFamily, wSec, std::clamp(12.0f * s, 9.8f, 17.5f),
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true, m_fonts.appLabel);
    ok &= CreateTextFormat(m_fonts.iconFamily, DWRITE_FONT_WEIGHT_NORMAL, 24.0f,
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fonts.emptyIcon);
    ok &= CreateTextFormat(m_fonts.textFamily, wSec, 11.0f * sChrome,
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fonts.calDay);
    ok &= CreateTextFormat(m_fonts.textFamily, wHero, 15.0f * s,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false, m_fonts.lyricMain);
    if (m_fonts.lyricMain) {
        m_fonts.lyricMain->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    }
    ok &= CreateTextFormat(m_fonts.textFamily, wSub, 11.5f * s,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false, m_fonts.lyricTrans);
    if (m_fonts.lyricTrans) {
        m_fonts.lyricTrans->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    }
    ok &= CreateTextFormat(m_fonts.textFamily, wPri, std::clamp(13.8f * s, 11.0f, 19.5f),
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fonts.activityLyric);
    if (m_fonts.activityLyric) {
        m_fonts.activityLyric->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    ok &= CreateTextFormat(m_fonts.textFamily, wSub, std::clamp(11.6f * sChrome, 10.2f, 14.2f),
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true, m_fonts.clipText);
    ok &= CreateTextFormat(m_fonts.textFamily, wPri, std::clamp(11.5f * sChrome, 10.0f, 13.0f),
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true, m_fonts.settingsValue);
    ok &= CreateTextFormat(m_fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true, m_fonts.notifTitle);
    ok &= CreateTextFormat(m_fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 10.5f,
        DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fonts.notifTag);
    if (m_fonts.notifTag) {
        m_fonts.notifTag->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    ok &= CreateTextFormat(m_fonts.textFamily, DWRITE_FONT_WEIGHT_NORMAL, 12.0f,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true, m_fonts.notifBody);
    ok &= CreateTextFormat(m_fonts.textFamily, DWRITE_FONT_WEIGHT_NORMAL, 12.0f,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, m_fonts.notifBodyFull);
    if (m_fonts.notifBodyFull) {
        m_fonts.notifBodyFull->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    m_widgetFormatCache.clear();
    return ok;
}

IDWriteTextFormat* Renderer::GetWidgetTextFormat(
    const std::wstring& family,
    DWRITE_FONT_WEIGHT weight,
    float sizeDip
) {
    if (!m_dwriteFactory) {
        return nullptr;
    }
    const int keySize = static_cast<int>(std::lround(sizeDip * 100.0f));
    for (const auto& entry : m_widgetFormatCache) {
        if (entry.weight == weight && entry.sizeCentiDip == keySize && entry.family == family) {
            return entry.format.Get();
        }
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(m_dwriteFactory->CreateTextFormat(
        family.c_str(),
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        sizeDip,
        L"zh-CN",
        &fmt
    )) || !fmt) {
        return nullptr;
    }
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    if (m_widgetFormatCache.size() >= 32) {
        m_widgetFormatCache.erase(m_widgetFormatCache.begin());
    }
    m_widgetFormatCache.push_back(CachedWidgetFormat{ family, weight, keySize, fmt });
    return m_widgetFormatCache.back().format.Get();
}

bool Renderer::SetTypography(bool preferPingFang, int weightTier, int fontScalePercent, bool forceReloadSystemFonts) {
    weightTier = std::clamp(weightTier, 0, 4);
    fontScalePercent = std::clamp(fontScalePercent, 75, 135);
    if (!forceReloadSystemFonts &&
        m_preferPingFang == preferPingFang && m_weightTier == weightTier &&
        m_fontScalePercent == fontScalePercent && m_fonts.title) {
        return true;
    }
    m_preferPingFang = preferPingFang;
    m_weightTier = weightTier;
    m_fontScalePercent = fontScalePercent;
    if (!m_dwriteFactory) {
        return false;
    }
    const bool ok = CreateFonts(forceReloadSystemFonts);
    ++m_deviceGeneration;
    Log::Info(L"Typography updated: family='%s' hasPF=%d weightTier=%d scale=%d%%",
        m_fonts.textFamily.c_str(), m_fonts.hasPingFang ? 1 : 0, m_weightTier, m_fontScalePercent);
    return ok;
}

bool Renderer::CreateSurface() {
    ReleaseSurface();

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(m_pixelWidth);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(m_pixelHeight); // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    m_dib = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &m_bits, nullptr, 0);
    if (!m_dib || !m_bits) {
        Log::Error(L"CreateDIBSection failed: %lu", GetLastError());
        ReleaseSurface();
        return false;
    }

    m_memDC = CreateCompatibleDC(nullptr);
    if (!m_memDC) {
        Log::Error(L"CreateCompatibleDC failed: %lu", GetLastError());
        ReleaseSurface();
        return false;
    }
    m_oldBmp = SelectObject(m_memDC, m_dib);

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        m_dpi,
        m_dpi,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT
    );

    HRESULT hr = m_d2dFactory->CreateDCRenderTarget(&props, &m_dcRT);
    if (FAILED(hr)) {
        Log::Error(L"CreateDCRenderTarget failed: 0x%08X", static_cast<unsigned>(hr));
        ReleaseSurface();
        return false;
    }

    RECT bindRect{ 0, 0, static_cast<LONG>(m_pixelWidth), static_cast<LONG>(m_pixelHeight) };
    hr = m_dcRT->BindDC(m_memDC, &bindRect);
    if (FAILED(hr)) {
        Log::Error(L"ID2D1DCRenderTarget::BindDC failed: 0x%08X", static_cast<unsigned>(hr));
        ReleaseSurface();
        return false;
    }

    hr = m_dcRT.As(&m_d2dContext);
    if (FAILED(hr) || !m_d2dContext) {
        Log::Error(L"QueryInterface ID2D1DeviceContext on DCRenderTarget failed: 0x%08X", static_cast<unsigned>(hr));
        ReleaseSurface();
        return false;
    }

    m_d2dContext->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    m_d2dContext->SetUnitMode(D2D1_UNIT_MODE_DIPS);

    hr = m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &m_sharedBrush);
    if (FAILED(hr)) {
        Log::Error(L"CreateSolidColorBrush failed: 0x%08X", static_cast<unsigned>(hr));
        ReleaseSurface();
        return false;
    }

    ++m_deviceGeneration;
    Log::Info(L"D2D software surface created (%ux%u, dpi=%.0f)", m_pixelWidth, m_pixelHeight, m_dpi);
    return true;
}

void Renderer::ReleaseSurface() {
    for (auto& bmp : m_glyphBitmaps) {
        bmp.Reset();
    }
    m_glyphLoadAttempted.fill(false);
    m_sharedBrush.Reset();
    m_d2dContext.Reset();
    m_dcRT.Reset();
    if (m_memDC) {
        if (m_oldBmp) {
            SelectObject(m_memDC, m_oldBmp);
            m_oldBmp = nullptr;
        }
        DeleteDC(m_memDC);
        m_memDC = nullptr;
    }
    if (m_dib) {
        DeleteObject(m_dib);
        m_dib = nullptr;
    }
    m_bits = nullptr;
}

bool Renderer::Resize(uint32_t pixelWidth, uint32_t pixelHeight, float dpi) {
    pixelWidth = std::max(pixelWidth, 1u);
    pixelHeight = std::max(pixelHeight, 1u);
    dpi = (dpi > 0.0f) ? dpi : 96.0f;

    if (pixelWidth == m_pixelWidth && pixelHeight == m_pixelHeight && dpi == m_dpi && m_d2dContext) {
        return true;
    }

    m_pixelWidth = pixelWidth;
    m_pixelHeight = pixelHeight;
    m_dpi = dpi;
    return CreateSurface();
}

bool Renderer::BeginFrame() {
    if (!m_d2dContext) {
        if (!CreateSurface()) {
            return false;
        }
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    m_frameStartQpc = now.QuadPart;

    m_d2dContext->BeginDraw();
    m_d2dContext->SetTransform(D2D1::Matrix3x2F::Identity());
    m_d2dContext->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    return true;
}

bool Renderer::EndFrame() {
    if (!m_d2dContext || !m_memDC || !m_hwnd) {
        return false;
    }

    HRESULT hrDraw = m_d2dContext->EndDraw();
    if (hrDraw == D2DERR_RECREATE_TARGET) {
        Log::Warn(L"D2D EndDraw returned D2DERR_RECREATE_TARGET; recreating software surface");
        CreateSurface();
        return false;
    }
    if (FAILED(hrDraw)) {
        Log::Error(L"D2D EndDraw failed: 0x%08X", static_cast<unsigned>(hrDraw));
        return false;
    }

    GdiFlush();

    RECT winRc{};
    GetWindowRect(m_hwnd, &winRc);
    POINT ptDst{ winRc.left, winRc.top };
    SIZE size{ static_cast<LONG>(m_pixelWidth), static_cast<LONG>(m_pixelHeight) };
    POINT ptSrc{ 0, 0 };
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    if (!UpdateLayeredWindow(m_hwnd, nullptr, &ptDst, &size, m_memDC, &ptSrc, 0, &bf, ULW_ALPHA)) {
        Log::Error(L"UpdateLayeredWindow failed: %lu", GetLastError());
    }

    LARGE_INTEGER endQpc{};
    QueryPerformanceCounter(&endQpc);
    m_lastRenderMs = static_cast<double>(endQpc.QuadPart - m_frameStartQpc) * 1000.0 / static_cast<double>(m_qpcFreq);
    Log::Verbose(L"Frame rendered in %.2f ms", m_lastRenderMs);

    DwmFlush();
    return true;
}

Microsoft::WRL::ComPtr<ID2D1Bitmap1> Renderer::CreateBitmapFromPBGRA(
    const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t stride
) {
    if (!m_d2dContext || !pixels || width == 0 || height == 0) {
        return nullptr;
    }
    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f,
        96.0f
    );
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
    if (FAILED(m_d2dContext->CreateBitmap(D2D1::SizeU(width, height), pixels, stride, &props, &bmp))) {
        return nullptr;
    }
    return bmp;
}

ID2D1Bitmap1* Renderer::GetGlyphBitmap(GlyphIcon icon) {
    const size_t idx = static_cast<size_t>(icon);
    if (idx >= static_cast<size_t>(GlyphIcon::Count) || !m_d2dContext) {
        return nullptr;
    }
    if (m_glyphBitmaps[idx]) {
        return m_glyphBitmaps[idx].Get();
    }
    if (m_glyphLoadAttempted[idx]) {
        return nullptr;
    }
    m_glyphLoadAttempted[idx] = true;

    UINT resId = 0;
    uint32_t tintR = 255;
    uint32_t tintG = 255;
    uint32_t tintB = 255;
    switch (icon) {
    case GlyphIcon::Gamepad:    resId = IDR_ICON_GAMEPAD;    break;
    case GlyphIcon::Mouse:      resId = IDR_ICON_MOUSE;      break;
    case GlyphIcon::Bolt:
        resId = IDR_ICON_BOLT;
        tintR = 48;
        tintG = 209;
        tintB = 88; // iOS Green #30D158
        break;
    case GlyphIcon::Keyboard:   resId = IDR_ICON_KEYBOARD;   break;
    case GlyphIcon::Phone:      resId = IDR_ICON_PHONE;      break;
    case GlyphIcon::Earbuds:    resId = IDR_ICON_EARBUDS;    break;
    case GlyphIcon::Headphones: resId = IDR_ICON_HEADPHONES; break;
    default:                    return nullptr;
    }

    HMODULE hMod = GetModuleHandleW(nullptr);
    HRSRC hRes = FindResourceW(hMod, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hRes) {
        Log::Error(L"Glyph resource %u not found", resId);
        return nullptr;
    }
    const DWORD resSize = SizeofResource(hMod, hRes);
    HGLOBAL hGlobal = LoadResource(hMod, hRes);
    const void* resData = hGlobal ? LockResource(hGlobal) : nullptr;
    if (!resData || resSize == 0) {
        Log::Error(L"Failed to lock glyph resource %u", resId);
        return nullptr;
    }

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&wic)
    );
    if (FAILED(hr) || !wic) {
        Log::Error(L"CoCreateInstance WICImagingFactory failed: 0x%08X", static_cast<unsigned>(hr));
        return nullptr;
    }

    Microsoft::WRL::ComPtr<IWICStream> stream;
    hr = wic->CreateStream(&stream);
    if (FAILED(hr) || !stream) {
        return nullptr;
    }
    hr = stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<void*>(resData)), resSize);
    if (FAILED(hr)) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    hr = wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
    if (FAILED(hr) || !decoder) {
        Log::Error(L"WIC decode failed for glyph resource %u: 0x%08X", resId, static_cast<unsigned>(hr));
        return nullptr;
    }

    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || !frame) {
        return nullptr;
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    hr = wic->CreateFormatConverter(&converter);
    if (FAILED(hr) || !converter) {
        return nullptr;
    }
    hr = converter->Initialize(
        frame.Get(),
        GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeCustom
    );
    if (FAILED(hr)) {
        return nullptr;
    }

    UINT w = 0;
    UINT h = 0;
    if (FAILED(converter->GetSize(&w, &h)) || w == 0 || h == 0) {
        return nullptr;
    }

    const UINT rawStride = w * 4;
    std::vector<uint8_t> raw(static_cast<size_t>(rawStride) * h);
    hr = converter->CopyPixels(nullptr, rawStride, static_cast<UINT>(raw.size()), raw.data());
    if (FAILED(hr)) {
        return nullptr;
    }

    // Auto-crop transparent padding so every icon has exact optical sizing & centering
    UINT minX = w;
    UINT minY = h;
    UINT maxX = 0;
    UINT maxY = 0;
    bool found = false;
    for (UINT y = 0; y < h; ++y) {
        const size_t rowBase = static_cast<size_t>(y) * rawStride;
        for (UINT x = 0; x < w; ++x) {
            if (raw[rowBase + static_cast<size_t>(x) * 4 + 3] > 6) {
                if (!found) {
                    minX = maxX = x;
                    minY = maxY = y;
                    found = true;
                } else {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            }
        }
    }
    if (!found) {
        Log::Error(L"Glyph resource %u is fully transparent", resId);
        return nullptr;
    }

    if (minX > 0) --minX;
    if (minY > 0) --minY;
    if (maxX + 1 < w) ++maxX;
    if (maxY + 1 < h) ++maxY;

    const uint32_t cropW = maxX - minX + 1;
    const uint32_t cropH = maxY - minY + 1;
    const uint32_t cropStride = cropW * 4;
    std::vector<uint8_t> cropped(static_cast<size_t>(cropStride) * cropH);

    for (uint32_t y = 0; y < cropH; ++y) {
        const size_t srcRow = static_cast<size_t>(minY + y) * rawStride;
        const size_t dstRow = static_cast<size_t>(y) * cropStride;
        for (uint32_t x = 0; x < cropW; ++x) {
            const uint32_t a = raw[srcRow + static_cast<size_t>(minX + x) * 4 + 3];
            uint8_t* dst = &cropped[dstRow + static_cast<size_t>(x) * 4];
            dst[0] = static_cast<uint8_t>((tintB * a + 127) / 255);
            dst[1] = static_cast<uint8_t>((tintG * a + 127) / 255);
            dst[2] = static_cast<uint8_t>((tintR * a + 127) / 255);
            dst[3] = static_cast<uint8_t>(a);
        }
    }

    m_glyphBitmaps[idx] = CreateBitmapFromPBGRA(cropped.data(), cropW, cropH, cropStride);
    return m_glyphBitmaps[idx].Get();
}

Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> Renderer::Brush(D2D1_COLOR_F color) {
    if (m_sharedBrush) {
        m_sharedBrush->SetColor(color);
        return m_sharedBrush;
    }
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> b;
    if (m_d2dContext) {
        m_d2dContext->CreateSolidColorBrush(color, &b);
    }
    return b;
}

} // namespace yland
