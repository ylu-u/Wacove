#include "ui/Pages.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <string>
#include <vector>

namespace yland {

namespace {

constexpr float kClipboardColW = 156.0f;
constexpr float kSplitGap = 12.0f;
constexpr float kHeaderH = 22.0f;
constexpr float kCardW = 56.0f;
constexpr float kCardH = 62.0f;
constexpr float kGroupGap = 14.0f;
constexpr float kGroupLabelH = 14.0f;
constexpr float kClipTextH = 25.0f;
constexpr float kClipImageH = 33.0f;
constexpr float kClipTextStride = 15.8f;  // exposes upper ~2/3-3/4 of clipText glyphs cleanly
constexpr float kClipImageStride = 21.5f;
constexpr float kClipBoxInsetX = 3.5f;
constexpr float kClipBoxRadius = 6.4f;
constexpr float kClipGroupLabelH = 14.0f;
constexpr float kClipGroupGap = 5.0f;
constexpr float kBaseObliqueTilt = -8.5f; // unified 3D tilt across all stacked drawer cards
constexpr float kBaseObliqueSkew = -6.0f;

Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> CreateClipVignetteBrush(
    ID2D1DeviceContext* dc,
    float top,
    float bottom,
    float topFadeAlpha,
    float bottomFadeAlpha
) {
    if (!dc || bottom <= top + 2.0f) {
        return nullptr;
    }
    const float h = bottom - top;
    const float feather = std::min(10.0f, h * 0.25f);
    const float f = std::clamp(feather / h, 0.01f, 0.45f);
    const D2D1_GRADIENT_STOP stops[4] = {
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

uint64_t NowUtcFileTimeTicks() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
}

std::wstring FormatClipHeaderTime(uint64_t ticks, bool isLive, bool isPinned) {
    const wchar_t* prefix = isLive ? (isPinned ? L"当前已固定" : L"当前") : (isPinned ? L"已固定" : L"历史");
    if (ticks == 0) return prefix;

    const uint64_t nowTicks = NowUtcFileTimeTicks();
    if (nowTicks >= ticks && (nowTicks - ticks) < 60ull * 10000000ull) {
        return std::wstring(prefix) + L" · 刚刚";
    }
    FILETIME ftUtc{};
    ftUtc.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFull);
    ftUtc.dwHighDateTime = static_cast<DWORD>((ticks >> 32) & 0xFFFFFFFFull);
    FILETIME ftLocal{};
    SYSTEMTIME stItem{};
    SYSTEMTIME stNow{};
    GetLocalTime(&stNow);
    if (!FileTimeToLocalFileTime(&ftUtc, &ftLocal) || !FileTimeToSystemTime(&ftLocal, &stItem)) {
        return prefix;
    }
    wchar_t buf[64]{};
    if (stItem.wYear == stNow.wYear && stItem.wMonth == stNow.wMonth && stItem.wDay == stNow.wDay) {
        _snwprintf_s(buf, _TRUNCATE, L"%s · %02u:%02u", prefix, stItem.wHour, stItem.wMinute);
    } else {
        _snwprintf_s(buf, _TRUNCATE, L"%s · %u/%u", prefix, stItem.wMonth, stItem.wDay);
    }
    return buf;
}

enum class ClipSection : int {
    Pinned = 0,
    JustNow = 1,
    Today = 2,
    Yesterday = 3,
    Earlier = 4
};

const wchar_t* ClipSectionLabel(ClipSection s) {
    switch (s) {
    case ClipSection::Pinned:    return L"已固定";
    case ClipSection::JustNow:   return L"刚刚";
    case ClipSection::Today:     return L"今天";
    case ClipSection::Yesterday: return L"昨天";
    case ClipSection::Earlier:
    default:                     return L"更早";
    }
}

ClipSection TimeGroupToClipSection(DrawerTimeGroup g) {
    switch (g) {
    case DrawerTimeGroup::JustNow:   return ClipSection::JustNow;
    case DrawerTimeGroup::Today:     return ClipSection::Today;
    case DrawerTimeGroup::Yesterday: return ClipSection::Yesterday;
    case DrawerTimeGroup::Earlier:
    default:                         return ClipSection::Earlier;
    }
}

struct DisplayClipItem {
    const ClipboardEntry* entry = nullptr;
    bool isLive = false;
    bool isPinned = false;
    int pinnedIdx = -1;
    int historyIdx = -1;
    uint64_t displayTicks = 0;
    ClipSection section = ClipSection::JustNow;
};

bool MatchesClipContent(const ClipboardEntry& a, const ClipboardEntry& b) {
    if (a.kind == ClipContentKind::None || a.kind != b.kind) return false;
    if (a.contentKey == 0 || a.contentKey != b.contentKey) return false;
    return (a.kind != ClipContentKind::Text) || (a.text == b.text);
}

std::vector<DisplayClipItem> BuildDisplayClipOrder(const DrawerSnapshot& drawer) {
    std::vector<DisplayClipItem> out;
    out.reserve(drawer.historyClips.size() + drawer.pinnedClips.size());

    SYSTEMTIME stNow{};
    GetLocalTime(&stNow);

    // 1. Pinned items always stay on top under the "已固定" section
    for (size_t pi = 0; pi < drawer.pinnedClips.size(); ++pi) {
        const auto& p = drawer.pinnedClips[pi];
        const bool isLive = (!drawer.historyClips.empty() && MatchesClipContent(drawer.historyClips[0], p));
        const uint64_t ticks = isLive ? drawer.historyClips[0].writeTimeTicks : p.writeTimeTicks;
        out.push_back(DisplayClipItem{
            &p, isLive, true, static_cast<int>(pi), isLive ? 0 : -1,
            ticks, ClipSection::Pinned
        });
    }

    // 2. Unpinned history items below, grouped strictly by day/time (刚刚 / 今天 / 昨天 / 更早)
    for (size_t hi = 0; hi < drawer.historyClips.size(); ++hi) {
        const auto& h = drawer.historyClips[hi];
        if (h.kind == ClipContentKind::None) continue;

        bool alreadyPinned = false;
        for (const auto& p : drawer.pinnedClips) {
            if (MatchesClipContent(h, p)) {
                alreadyPinned = true;
                break;
            }
        }
        if (alreadyPinned) continue;

        const DrawerTimeGroup tg = DrawerService::ClassifyTimeGroup(h.writeTimeTicks, stNow);
        out.push_back(DisplayClipItem{
            &h, (hi == 0), false, -1, static_cast<int>(hi),
            h.writeTimeTicks, TimeGroupToClipSection(tg)
        });
    }

    std::stable_sort(out.begin(), out.end(), [](const DisplayClipItem& a, const DisplayClipItem& b) {
        if (a.section != b.section) {
            return static_cast<int>(a.section) < static_cast<int>(b.section);
        }
        if (a.isLive != b.isLive) {
            return a.isLive;
        }
        return a.displayTicks > b.displayTicks;
    });
    return out;
}

std::wstring TruncateWithEllipsis(const std::wstring& s, size_t maxChars) {
    std::wstring clean;
    clean.reserve(std::min(s.size(), maxChars + 4u));
    for (wchar_t ch : s) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') {
            if (!clean.empty() && clean.back() != L' ') clean.push_back(L' ');
            continue;
        }
        clean.push_back(ch);
        if (clean.size() >= maxChars) break;
    }
    if (s.size() > maxChars) {
        while (!clean.empty() && std::iswspace(clean.back())) clean.pop_back();
        clean += L"…";
    }
    return clean;
}

std::wstring UpperExtTag(const std::wstring& extLower) {
    if (extLower.size() <= 1) return L"FILE";
    std::wstring s = extLower.substr(1);
    if (s.size() > 4) s.resize(4);
    for (wchar_t& ch : s) ch = static_cast<wchar_t>(std::towupper(ch));
    return s;
}

void DrawIosPinGlyph(
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundStroke,
    float cx,
    float cy,
    float s,
    float rawPinMix,
    D2D1_COLOR_F color
) {
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> br;
    if (FAILED(dc->CreateSolidColorBrush(color, &br)) || !br) return;

    // Exact SettingsWindow thumbtack rotation & vector geometry (unclamped rawPinMix allows elastic overshoot)
    const float deg = 38.0f * (1.0f - rawPinMix);
    const bool filled = (rawPinMix >= 0.5f);
    D2D1_MATRIX_3X2_F prevTf{};
    dc->GetTransform(&prevTf);
    dc->SetTransform(D2D1::Matrix3x2F::Rotation(deg, D2D1::Point2F(cx, cy)) * prevTf);

    // Top bar
    dc->DrawLine(D2D1::Point2F(cx - 2.3f * s, cy - 3.4f * s),
                 D2D1::Point2F(cx + 2.3f * s, cy - 3.4f * s), br.Get(), 1.3f * s, roundStroke);
    // Body
    const D2D1_RECT_F body = D2D1::RectF(cx - 1.6f * s, cy - 3.2f * s, cx + 1.6f * s, cy + 0.5f * s);
    if (filled) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(body, 0.7f * s, 0.7f * s), br.Get());
    } else {
        dc->DrawRoundedRectangle(D2D1::RoundedRect(body, 0.7f * s, 0.7f * s), br.Get(), 1.15f * s);
    }
    // Collar + needle
    dc->DrawLine(D2D1::Point2F(cx - 2.9f * s, cy + 0.5f * s),
                 D2D1::Point2F(cx + 2.9f * s, cy + 0.5f * s), br.Get(), 1.3f * s, roundStroke);
    dc->DrawLine(D2D1::Point2F(cx, cy + 0.6f * s),
                 D2D1::Point2F(cx, cy + 4.1f * s), br.Get(), 1.2f * s, roundStroke);

    dc->SetTransform(prevTf);
}

struct DrawerGroupSpan {
    DrawerTimeGroup group = DrawerTimeGroup::JustNow;
    std::vector<size_t> fileIndices;
    float startX = 0.0f;
    float width = 0.0f;
    float cardStride = 44.0f;
};

std::vector<DrawerGroupSpan> BuildGroups(const DrawerSnapshot& drawer, float stageWidth) {
    std::vector<DrawerGroupSpan> groups;
    for (size_t i = 0; i < drawer.files.size(); ++i) {
        const DrawerTimeGroup g = drawer.files[i].timeGroup;
        if (groups.empty() || groups.back().group != g) {
            DrawerGroupSpan sp{};
            sp.group = g;
            groups.push_back(std::move(sp));
        }
        groups.back().fileIndices.push_back(i);
    }
    if (groups.empty()) return groups;

    const float totalGroupGaps = (groups.size() > 1)
        ? (kGroupGap * static_cast<float>(groups.size() - 1))
        : 0.0f;
    const size_t totalFiles = drawer.files.size();
    const float desiredStride = (totalFiles <= 3) ? 31.0f : ((totalFiles <= 6) ? 24.0f : 19.0f);
    const float availForCards = std::max(80.0f, stageWidth - totalGroupGaps - 16.0f);

    // Compute natural width; if too wide, compress strides gracefully down to 15 DIP tight 3D oblique stack
    float totalNat = 0.0f;
    for (const auto& g : groups) {
        const float n = static_cast<float>(g.fileIndices.size());
        totalNat += kCardW + std::max(0.0f, n - 1.0f) * desiredStride;
    }

    float chosenStride = desiredStride;
    if (totalNat > availForCards) {
        float extraCards = 0.0f;
        for (const auto& g : groups) {
            if (g.fileIndices.size() > 1) extraCards += static_cast<float>(g.fileIndices.size() - 1);
        }
        const float baseCardsW = kCardW * static_cast<float>(groups.size());
        if (extraCards > 0.0f) {
            chosenStride = std::clamp((availForCards - baseCardsW) / extraCards, 15.0f, desiredStride);
        }
    }

    float x = 8.0f;
    for (auto& g : groups) {
        const float n = static_cast<float>(g.fileIndices.size());
        g.startX = x;
        g.cardStride = chosenStride;
        g.width = kCardW + std::max(0.0f, n - 1.0f) * chosenStride;
        x += g.width + kGroupGap;
    }
    return groups;
}

void DrawClipTextRow(
    Renderer& renderer,
    const D2D1_RECT_F& rect,
    const std::wstring& text,
    IDWriteTextFormat* fmt,
    D2D1_COLOR_F color
) {
    auto* dc = renderer.DC();
    auto* dw = renderer.DWriteFactory();
    if (!dc || !dw || !fmt || text.empty()) return;

    const float w = std::max(8.0f, rect.right - rect.left);
    const float h = std::max(8.0f, rect.bottom - rect.top);
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, w, h, &layout)) || !layout) {
        return;
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt, &ellipsis)) && ellipsis) {
        layout->SetTrimming(&trim, ellipsis.Get());
    }
    auto br = renderer.Brush(color);
    dc->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void DrawDrawerCardContent(
    Renderer& renderer,
    const D2D1_RECT_F& cardRect,
    const DrawerFileItem& item,
    const UiRenderState& state,
    float alpha
) {
    auto* dc = renderer.DC();
    const auto& fonts = renderer.Fonts();
    constexpr float kR = 9.0f;

    // Tactile frosted obsidian card base
    const D2D1_COLOR_F bg = (item.kind == DrawerItemKind::Text)
        ? D2D1::ColorF(0.95f, 0.96f, 0.98f, 0.14f * alpha)
        : D2D1::ColorF(0.14f, 0.15f, 0.18f, 0.94f * alpha);
    dc->FillRoundedRectangle(D2D1::RoundedRect(cardRect, kR, kR), renderer.Brush(bg).Get());

    ID2D1Bitmap1* bmp = nullptr;
    if (state.resolveDrawerBitmap && item.thumbPixels && item.thumbW > 0 && item.thumbH > 0) {
        bmp = state.resolveDrawerBitmap(item.id, item.thumbPixels->data(), item.thumbW, item.thumbH);
    }

    if (item.kind == DrawerItemKind::Image && bmp) {
        Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
        if (SUCCEEDED(renderer.D2DFactory()->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(cardRect, kR, kR), &clipGeo)) && clipGeo) {
            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                cardRect, clipGeo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(), alpha, nullptr, D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);
            const D2D1_SIZE_F sz = bmp->GetSize();
            const float cw = cardRect.right - cardRect.left;
            const float ch = cardRect.bottom - cardRect.top;
            const float s = std::max(cw / std::max(sz.width, 1.0f), ch / std::max(sz.height, 1.0f));
            const float dw = sz.width * s;
            const float dh = sz.height * s;
            const D2D1_RECT_F dst = D2D1::RectF(
                (cardRect.left + cardRect.right - dw) * 0.5f,
                (cardRect.top + cardRect.bottom - dh) * 0.5f,
                (cardRect.left + cardRect.right + dw) * 0.5f,
                (cardRect.top + cardRect.bottom + dh) * 0.5f
            );
            dc->DrawBitmap(bmp, dst, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            dc->PopLayer();
        }
    } else if (item.kind == DrawerItemKind::Text) {
        // Minimalist Apple Notes / text-card preview
        const float px = cardRect.left + 7.0f;
        const float pr = cardRect.right - 7.0f;
        auto lineBr = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f * alpha));
        const std::wstring snip = TruncateWithEllipsis(item.textPreview.empty() ? item.name : item.textPreview, 42);
        auto* txtFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_NORMAL, 8.2f);
        if (txtFmt) {
            txtFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            txtFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            txtFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            dc->DrawTextW(snip.c_str(), static_cast<UINT32>(snip.size()), txtFmt,
                          D2D1::RectF(px, cardRect.top + 8.0f, pr, cardRect.bottom - 18.0f),
                          lineBr.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        // Subtle bottom extension chip
        const std::wstring extTag = UpperExtTag(item.extLower);
        auto* tagFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 7.2f);
        if (tagFmt) {
            tagFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            tagFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const D2D1_RECT_F chip = D2D1::RectF(px, cardRect.bottom - 15.0f, px + 26.0f, cardRect.bottom - 5.0f);
            dc->FillRoundedRectangle(D2D1::RoundedRect(chip, 3.0f, 3.0f),
                                     renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * alpha)).Get());
            dc->DrawTextW(extTag.c_str(), static_cast<UINT32>(extTag.size()), tagFmt, chip,
                          renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.88f * alpha)).Get());
        }
    } else {
        // Generic File / Folder high-DPI Shell icon + subtle type chip
        if (bmp) {
            const float icSz = 31.0f;
            const float cx = (cardRect.left + cardRect.right) * 0.5f;
            const float cy = cardRect.top + 24.0f;
            dc->DrawBitmap(bmp,
                           D2D1::RectF(cx - icSz * 0.5f, cy - icSz * 0.5f, cx + icSz * 0.5f, cy + icSz * 0.5f),
                           alpha, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        } else {
            DrawIosTrayIcon(dc, renderer.D2DFactory(),
                            D2D1::RectF(cardRect.left + 16.0f, cardRect.top + 13.0f, cardRect.right - 16.0f, cardRect.top + 35.0f),
                            D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.7f * alpha));
        }

        const std::wstring extTag = (item.kind == DrawerItemKind::Folder) ? L"DIR" : UpperExtTag(item.extLower);
        auto* tagFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 7.6f);
        if (tagFmt) {
            tagFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            tagFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const D2D1_RECT_F chip = D2D1::RectF(cardRect.left + 10.0f, cardRect.bottom - 17.5f,
                                                 cardRect.right - 10.0f, cardRect.bottom - 6.0f);
            dc->FillRoundedRectangle(D2D1::RoundedRect(chip, 3.8f, 3.8f),
                                     renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * alpha)).Get());
            dc->DrawTextW(extTag.c_str(), static_cast<UINT32>(extTag.size()), tagFmt, chip,
                          renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.86f * alpha)).Get());
        }
    }

    // Crisp Apple glass inner rim
    dc->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, kR, kR),
                             renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f * alpha)).Get(), 0.9f);
}

} // namespace

// 1:1 Direct2D vector replica of the user's iOS Drawer Tray glyph (tray.fill)
void DrawIosTrayIcon(
    ID2D1DeviceContext* dc,
    ID2D1Factory1* factory,
    const D2D1_RECT_F& rect,
    D2D1_COLOR_F color
) {
    if (!dc || !factory) return;
    const float rw = rect.right - rect.left;
    const float rh = rect.bottom - rect.top;
    if (rw <= 1.0f || rh <= 1.0f) return;

    // Preserve aspect ratio (~1.22:1)
    const float scale = std::min(rw / 24.0f, rh / 19.5f);
    const float ox = (rect.left + rect.right - 24.0f * scale) * 0.5f;
    const float oy = (rect.top + rect.bottom - 19.5f * scale) * 0.5f;
    auto pt = [&](float x, float y) -> D2D1_POINT_2F {
        return D2D1::Point2F(ox + x * scale, oy + y * scale);
    };

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo || FAILED(geo->Open(&sink)) || !sink) {
        return;
    }

    // ALTERNATE fill mode cuts the hollow upper sloped trapezoid cleanly out of the outer tray body
    sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);

    // Outer solid tray silhouette with rounded sloped shoulders and rounded bottom corners
    sink->BeginFigure(pt(6.2f, 1.0f), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(pt(17.8f, 1.0f));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pt(19.6f, 1.0f), pt(20.4f, 2.5f)));
    sink->AddLine(pt(22.9f, 9.0f));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pt(23.2f, 9.9f), pt(23.2f, 10.9f)));
    sink->AddLine(pt(23.2f, 15.1f));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pt(23.2f, 18.5f), pt(19.8f, 18.5f)));
    sink->AddLine(pt(4.2f, 18.5f));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pt(0.8f, 18.5f), pt(0.8f, 15.1f)));
    sink->AddLine(pt(0.8f, 10.9f));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pt(0.8f, 9.9f), pt(1.1f, 9.0f)));
    sink->AddLine(pt(3.6f, 2.5f));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pt(4.4f, 1.0f), pt(6.2f, 1.0f)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);

    // Inner hollow trapezoid opening + central semicircular thumb scoop cutout
    sink->BeginFigure(pt(6.9f, 3.2f), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(pt(17.1f, 3.2f));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pt(18.1f, 3.2f), pt(18.6f, 4.1f)));
    sink->AddLine(pt(20.6f, 9.2f));
    sink->AddLine(pt(15.6f, 9.2f));
    sink->AddArc(D2D1::ArcSegment(
        pt(8.4f, 9.2f),
        D2D1::SizeF(3.6f * scale, 3.6f * scale),
        0.0f,
        D2D1_SWEEP_DIRECTION_CLOCKWISE,
        D2D1_ARC_SIZE_SMALL
    ));
    sink->AddLine(pt(3.4f, 9.2f));
    sink->AddLine(pt(5.4f, 4.1f));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pt(5.9f, 3.2f), pt(6.9f, 3.2f)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);

    if (SUCCEEDED(sink->Close())) {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> br;
        if (SUCCEEDED(dc->CreateSolidColorBrush(color, &br)) && br) {
            dc->FillGeometry(geo.Get(), br.Get());
        }
    }
}

float ComputeDrawerDesiredExpandedWidth(
    const DrawerSnapshot& drawer,
    const LayoutMetrics& metrics
) {
    if (drawer.files.empty()) {
        return std::max(metrics.expandedWidth, 524.0f);
    }
    size_t groupCount = 0;
    DrawerTimeGroup lastG = DrawerTimeGroup::JustNow;
    for (size_t i = 0; i < drawer.files.size(); ++i) {
        if (i == 0 || drawer.files[i].timeGroup != lastG) {
            ++groupCount;
            lastG = drawer.files[i].timeGroup;
        }
    }
    const float desiredStageW = 16.0f +
        static_cast<float>(groupCount) * kCardW +
        static_cast<float>(drawer.files.size() > groupCount ? drawer.files.size() - groupCount : 0) * 26.0f +
        static_cast<float>(groupCount > 1 ? groupCount - 1 : 0) * kGroupGap;
    const float totalW = 36.0f + desiredStageW + kSplitGap + kClipboardColW;
    return std::clamp(totalW, std::max(metrics.expandedWidth, 524.0f), metrics.maxDrawerExpandedWidth);
}

float ComputeDrawerMaxScrollX(
    const DrawerSnapshot& drawer,
    float stageWidth
) {
    if (drawer.files.empty()) return 0.0f;
    const auto groups = BuildGroups(drawer, stageWidth);
    if (groups.empty()) return 0.0f;
    const float contentW = groups.back().startX + groups.back().width + 10.0f;
    return std::max(0.0f, contentW - stageWidth);
}

float ComputeClipboardMaxScrollY(
    const DrawerSnapshot& drawer,
    float listViewportH
) {
    const auto items = BuildDisplayClipOrder(drawer);
    if (items.empty()) return 0.0f;
    float totalH = 2.0f;
    for (size_t i = 0; i < items.size(); ++i) {
        const bool isNewGroup = (i == 0 || items[i].section != items[i - 1].section);
        if (isNewGroup) {
            if (i > 0) totalH += kClipGroupGap;
            totalH += kClipGroupLabelH + 1.5f;
        }
        const bool isImg = (items[i].entry->kind == ClipContentKind::Image);
        const float rowH = isImg ? kClipImageH : kClipTextH;
        const float stride = isImg ? kClipImageStride : kClipTextStride;
        const bool groupEndsHere = (i + 1 >= items.size() || items[i + 1].section != items[i].section);
        if (groupEndsHere) {
            totalH += rowH;
        } else {
            totalH += stride;
        }
    }
    return std::max(0.0f, totalH + 6.0f - std::max(1.0f, listViewportH));
}

void DrawDrawerPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits
) {
    auto* dc = renderer.DC();
    const auto& fonts = renderer.Fonts();
    if (!dc || !state.drawer) return;

    const DrawerSnapshot& drawer = *state.drawer;
    const float dropMix = std::clamp(state.dropHighlightMix, 0.0f, 1.0f);
    const float pulse = state.drawerDropPulse;
    const float pulseScale = (pulse < 0.99f) ? (1.0f + 0.04f * std::sin(std::clamp(pulse, 0.0f, 1.0f) * 3.14159265f)) : 1.0f;

    const D2D1_RECT_F clipRect = D2D1::RectF(
        contentRect.right - kClipboardColW,
        contentRect.top,
        contentRect.right,
        contentRect.bottom
    );
    const D2D1_RECT_F stageRect = D2D1::RectF(
        contentRect.left,
        contentRect.top,
        clipRect.left - kSplitGap,
        contentRect.bottom
    );
    const float stageW = std::max(120.0f, stageRect.right - stageRect.left);

    // Subtle vertical divider between File Drawer stage & Clipboard column
    dc->DrawLine(
        D2D1::Point2F(clipRect.left - kSplitGap * 0.5f, contentRect.top + 4.0f),
        D2D1::Point2F(clipRect.left - kSplitGap * 0.5f, contentRect.bottom - 4.0f),
        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f)).Get(),
        0.85f
    );

    // -------------------------------------------------------------------------
    // LEFT: File Drawer Stage (3D oblique cards grouped by time)
    // -------------------------------------------------------------------------
    {
        // Header row
        const D2D1_RECT_F hdrTrayRc = D2D1::RectF(stageRect.left + 2.0f, stageRect.top + 2.5f,
                                                  stageRect.left + 17.5f, stageRect.top + 15.5f);
        DrawIosTrayIcon(dc, renderer.D2DFactory(), hdrTrayRc, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f));

        auto* hdrFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f);
        if (hdrFmt) {
            hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            dc->DrawTextW(L"文件抽屉", 4, hdrFmt,
                          D2D1::RectF(hdrTrayRc.right + 5.5f, stageRect.top - 1.0f, stageRect.left + 84.0f, stageRect.top + kHeaderH - 2.0f),
                          renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f)).Get());
        }

        if (!drawer.files.empty()) {
            wchar_t cntBuf[24]{};
            _snwprintf_s(cntBuf, _TRUNCATE, L"%zu 项", drawer.files.size());
            auto* cntFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 9.5f);
            if (cntFmt) {
                cntFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                cntFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                const D2D1_RECT_F cntPill = D2D1::RectF(stageRect.left + 72.0f, stageRect.top + 2.0f,
                                                        stageRect.left + 106.0f, stageRect.top + 16.5f);
                dc->FillRoundedRectangle(D2D1::RoundedRect(cntPill, 7.0f, 7.0f),
                                         renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f)).Get());
                dc->DrawTextW(cntBuf, static_cast<UINT32>(wcslen(cntBuf)), cntFmt, cntPill,
                              renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f)).Get());
            }
        }

        // Right-aligned header pills: [文件夹] and (if non-empty) [清空 / 确认清空]
        auto* pillFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 9.5f);
        if (pillFmt) {
            pillFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            pillFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        float btnRight = stageRect.right;
        if (!drawer.files.empty()) {
            const wchar_t* clrLabel = state.drawerConfirmClearArmed ? L"确认清空" : L"清空";
            const float clrW = state.drawerConfirmClearArmed ? 52.0f : 36.0f;
            const D2D1_RECT_F clrRc = D2D1::RectF(btnRight - clrW, stageRect.top + 0.5f, btnRight, stageRect.top + 17.5f);
            const bool hovClr = (state.hoveredHit == HitId::DrawerClearAll);
            const D2D1_COLOR_F clrBg = state.drawerConfirmClearArmed
                ? D2D1::ColorF(1.0f, 0.27f, 0.23f, hovClr ? 0.92f : 0.80f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, hovClr ? 0.18f : 0.10f);
            dc->FillRoundedRectangle(D2D1::RoundedRect(clrRc, 8.5f, 8.5f), renderer.Brush(clrBg).Get());
            if (pillFmt) {
                dc->DrawTextW(clrLabel, static_cast<UINT32>(wcslen(clrLabel)), pillFmt, clrRc,
                              renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, state.drawerConfirmClearArmed ? 0.98f : 0.82f)).Get());
            }
            outHits.push_back(HitTarget{ HitId::DrawerClearAll, clrRc, false, 0 });
            btnRight = clrRc.left - 5.0f;
        }
        {
            const D2D1_RECT_F dirRc = D2D1::RectF(btnRight - 42.0f, stageRect.top + 0.5f, btnRight, stageRect.top + 17.5f);
            const bool hovDir = (state.hoveredHit == HitId::DrawerOpenFolder);
            dc->FillRoundedRectangle(D2D1::RoundedRect(dirRc, 8.5f, 8.5f),
                                     renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, hovDir ? 0.18f : 0.10f)).Get());
            if (pillFmt) {
                dc->DrawTextW(L"文件夹", 3, pillFmt, dirRc,
                              renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.84f)).Get());
            }
            outHits.push_back(HitTarget{ HitId::DrawerOpenFolder, dirRc, false, 0 });
        }

        // Stage body box
        const D2D1_RECT_F shelfRc = D2D1::RectF(stageRect.left, stageRect.top + kHeaderH, stageRect.right, stageRect.bottom);
        const D2D1_COLOR_F shelfBg = D2D1::ColorF(
            0.04f * dropMix + 1.0f * (1.0f - dropMix),
            0.52f * dropMix + 1.0f * (1.0f - dropMix),
            1.0f,
            0.042f + 0.11f * dropMix
        );
        dc->FillRoundedRectangle(D2D1::RoundedRect(shelfRc, 13.0f, 13.0f), renderer.Brush(shelfBg).Get());

        if (dropMix > 0.01f) {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(shelfRc, 13.0f, 13.0f),
                                     renderer.Brush(D2D1::ColorF(0.18f, 0.62f, 1.0f, 0.85f * dropMix)).Get(), 1.6f);
        }

        if (drawer.files.empty()) {
            const float cx = (shelfRc.left + shelfRc.right) * 0.5f;
            const float cy = (shelfRc.top + shelfRc.bottom) * 0.5f;
            const float lift = 4.0f * dropMix;
            const D2D1_COLOR_F trayCol = (dropMix > 0.05f)
                ? D2D1::ColorF(0.35f + 0.65f * (1.0f - dropMix), 0.72f + 0.28f * (1.0f - dropMix), 1.0f, 0.94f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.56f);
            DrawIosTrayIcon(dc, renderer.D2DFactory(),
                            D2D1::RectF(cx - 18.0f, cy - 26.0f - lift, cx + 18.0f, cy + 3.0f - lift), trayCol);

            auto* tFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.2f);
            auto* sFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_NORMAL, 9.4f);
            if (tFmt) {
                tFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                tFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                const wchar_t* title = (dropMix > 0.2f) ? L"松开即可暂存至抽屉" : L"拖放文件、图片或文本至此";
                dc->DrawTextW(title, static_cast<UINT32>(wcslen(title)), tFmt,
                              D2D1::RectF(shelfRc.left + 8.0f, cy + 5.0f, shelfRc.right - 8.0f, cy + 23.0f),
                              renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.86f)).Get());
            }
            if (sFmt) {
                sFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                sFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                static constexpr const wchar_t* kDrawerSub = L"支持浏览器 / 微信拖拽 · 自动按时间分组";
                dc->DrawTextW(kDrawerSub, static_cast<UINT32>(wcslen(kDrawerSub)), sFmt,
                              D2D1::RectF(shelfRc.left + 8.0f, cy + 22.0f, shelfRc.right - 8.0f, cy + 38.0f),
                              renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.44f)).Get());
            }
        } else {
            const auto groups = BuildGroups(drawer, stageW);
            dc->PushAxisAlignedClip(shelfRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

            auto* grpFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 8.8f);
            if (grpFmt) {
                grpFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                grpFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }

            // Identify topmost hovered card for z-order rendering while parting uses continuous superposition
            size_t topHoverFileIdx = static_cast<size_t>(-1);
            float maxHoverVal = 0.08f;
            for (const auto& grp : groups) {
                for (size_t pi = 0; pi < grp.fileIndices.size(); ++pi) {
                    const size_t fi = grp.fileIndices[pi];
                    const float hv = state.getDrawerCardHover ? state.getDrawerCardHover(drawer.files[fi].id) : 0.0f;
                    if (hv > maxHoverVal) {
                        maxHoverVal = hv;
                        topHoverFileIdx = fi;
                    }
                }
            }

            struct RenderCardCmd {
                size_t fileIdx = 0;
                float cx = 0.0f;
                float cy = 0.0f;
                float rotDeg = 0.0f;
                float skewX = 0.0f;
                float scale = 1.0f;
                float hoverMix = 0.0f;
                bool isStackedBehind = false;
                D2D1_RECT_F hitRect{};
            };
            std::vector<RenderCardCmd> drawList;
            drawList.reserve(drawer.files.size());

            const float baseCardCy = shelfRc.top + kGroupLabelH + 43.0f;
            const float scrollX = state.drawerScrollX;

            for (size_t gi = 0; gi < groups.size(); ++gi) {
                const auto& grp = groups[gi];
                const float gx0 = shelfRc.left + grp.startX - scrollX;

                if (gi > 0) {
                    dc->DrawLine(
                        D2D1::Point2F(gx0 - kGroupGap * 0.5f, shelfRc.top + 8.0f),
                        D2D1::Point2F(gx0 - kGroupGap * 0.5f, shelfRc.bottom - 10.0f),
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f)).Get(), 0.75f
                    );
                }

                if (grpFmt) {
                    const wchar_t* lbl = DrawerService::TimeGroupLabel(grp.group);
                    dc->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), grpFmt,
                                  D2D1::RectF(gx0 + 1.0f, shelfRc.top + 4.0f, gx0 + std::max(44.0f, grp.width), shelfRc.top + 4.0f + kGroupLabelH),
                                  renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.50f)).Get());
                }

                // Pre-gather group spring hover values for smooth continuous superposition parting
                std::vector<float> grpHv(grp.fileIndices.size(), 0.0f);
                for (size_t pi = 0; pi < grp.fileIndices.size(); ++pi) {
                    grpHv[pi] = state.getDrawerCardHover
                        ? state.getDrawerCardHover(drawer.files[grp.fileIndices[pi]].id)
                        : 0.0f;
                }

                for (size_t pi = 0; pi < grp.fileIndices.size(); ++pi) {
                    const size_t fi = grp.fileIndices[pi];
                    const float hv = grpHv[pi];
                    const float hvClamped = std::clamp(hv, 0.0f, 1.0f);

                    // Continuous distance-weighted neighbor parting across all cards' active spring values
                    float partX = 0.0f;
                    for (size_t q = 0; q < grp.fileIndices.size(); ++q) {
                        if (q == pi) continue;
                        const float qHv = std::clamp(grpHv[q], 0.0f, 1.12f);
                        if (qHv <= 0.002f) continue;
                        const float dir = (pi < q) ? -1.0f : 1.0f;
                        const float dist = static_cast<float>(pi < q ? (q - pi) : (pi - q));
                        partX += dir * (17.5f / (1.0f + 0.38f * (dist - 1.0f))) * qHv;
                    }

                    const float anchorCx = gx0 + kCardW * 0.5f + static_cast<float>(pi) * grp.cardStride;
                    const float depthY = 2.2f - std::min(static_cast<float>(pi), 5.0f) * 1.1f;

                    RenderCardCmd cmd{};
                    cmd.fileIdx = fi;
                    cmd.cx = anchorCx + partX;
                    cmd.cy = baseCardCy + depthY - 6.2f * hv;
                    cmd.rotDeg = kBaseObliqueTilt * (1.0f - hvClamped);
                    cmd.skewX = kBaseObliqueSkew * (1.0f - hvClamped);
                    cmd.scale = (1.0f + 0.22f * hv) * ((fi == 0 && pulse < 0.99f) ? pulseScale : 1.0f);
                    cmd.hoverMix = hvClamped;
                    cmd.isStackedBehind = (pi > 0);

                    // Stationary unperturbed anchor hit strips prevent horizontal hover oscillation during sweeping
                    const float hitLeft = (pi == 0)
                        ? (anchorCx - kCardW * 0.5f)
                        : (anchorCx - grp.cardStride * 0.5f);
                    const float hitRight = (pi + 1 < grp.fileIndices.size())
                        ? (anchorCx + grp.cardStride * 0.5f)
                        : (anchorCx + kCardW * 0.5f);
                    cmd.hitRect = D2D1::RectF(
                        hitLeft,
                        baseCardCy + depthY - kCardH * 0.5f - 8.0f,
                        hitRight,
                        baseCardCy + depthY + kCardH * 0.5f + 4.0f
                    );
                    drawList.push_back(cmd);
                }
            }

            // Draw non-hovered cards back-to-front, then draw topmost hovered card strictly on top!
            auto renderOne = [&](const RenderCardCmd& cmd) {
                const DrawerFileItem& item = drawer.files[cmd.fileIdx];
                const D2D1_RECT_F localRc = D2D1::RectF(-kCardW * 0.5f, -kCardH * 0.5f, kCardW * 0.5f, kCardH * 0.5f);

                D2D1_MATRIX_3X2_F prevTf{};
                dc->GetTransform(&prevTf);
                const D2D1_MATRIX_3X2_F cardTf =
                    D2D1::Matrix3x2F::Scale(cmd.scale, cmd.scale) *
                    D2D1::Matrix3x2F::Skew(cmd.skewX, 0.0f) *
                    D2D1::Matrix3x2F::Rotation(cmd.rotDeg) *
                    D2D1::Matrix3x2F::Translation(cmd.cx, cmd.cy);
                dc->SetTransform(cardTf * prevTf);

                // Tactile left-edge depth shadow for overlapping cards along the unified oblique stack
                if (cmd.isStackedBehind) {
                    dc->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(localRc.left - 3.6f, localRc.top + 1.5f,
                                                      localRc.right - 2.0f, localRc.bottom + 2.8f),
                                          10.0f, 10.0f),
                        renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.30f * (1.0f - 0.5f * cmd.hoverMix))).Get()
                    );
                }

                // Soft elevated contact shadow (deeper when hovered!)
                const float shSpread = 1.6f + 4.8f * cmd.hoverMix;
                const float shY = 2.2f + 5.2f * cmd.hoverMix;
                dc->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(localRc.left - shSpread * 0.4f, localRc.top + shY,
                                                  localRc.right + shSpread * 0.4f, localRc.bottom + shY + shSpread * 0.4f),
                                      10.0f, 10.0f),
                    renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.36f + 0.22f * cmd.hoverMix)).Get()
                );

                DrawDrawerCardContent(renderer, localRc, item, state, 1.0f);
                dc->SetTransform(prevTf);

                outHits.push_back(HitTarget{ HitId::DrawerFileCard, cmd.hitRect, false, static_cast<int>(cmd.fileIdx) });

                if (cmd.hoverMix > 0.22f) {
                    const float hA = std::clamp((cmd.hoverMix - 0.22f) / 0.55f, 0.0f, 1.0f);
                    // Top-right circular '×' remove badge on zoomed card
                    const float rx = cmd.cx + kCardW * 0.5f * cmd.scale - 3.0f;
                    const float ry = cmd.cy - kCardH * 0.5f * cmd.scale + 3.0f;
                    const D2D1_RECT_F rmRc = D2D1::RectF(rx - 8.5f, ry - 8.5f, rx + 8.5f, ry + 8.5f);
                    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rx, ry), 7.8f, 7.8f),
                                    renderer.Brush(D2D1::ColorF(0.16f, 0.16f, 0.19f, 0.94f * hA)).Get());
                    dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rx, ry), 7.8f, 7.8f),
                                    renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.32f * hA)).Get(), 0.85f);
                    auto xb = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f * hA));
                    dc->DrawLine(D2D1::Point2F(rx - 2.6f, ry - 2.6f), D2D1::Point2F(rx + 2.6f, ry + 2.6f),
                                 xb.Get(), 1.25f, renderer.RoundStrokeStyle());
                    dc->DrawLine(D2D1::Point2F(rx + 2.6f, ry - 2.6f), D2D1::Point2F(rx - 2.6f, ry + 2.6f),
                                 xb.Get(), 1.25f, renderer.RoundStrokeStyle());
                    outHits.push_back(HitTarget{ HitId::DrawerRemoveFile, rmRc, true, static_cast<int>(cmd.fileIdx) });

                    // Filename tooltip pill along bottom edge of shelf
                    const std::wstring shortName = TruncateWithEllipsis(item.name, 20);
                    auto* nFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 9.0f);
                    if (nFmt) {
                        nFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                        nFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        const float pillW = std::min(stageW - 16.0f, std::max(64.0f, static_cast<float>(shortName.size()) * 7.2f + 16.0f));
                        const float px = std::clamp(cmd.cx, shelfRc.left + 8.0f + pillW * 0.5f, shelfRc.right - 8.0f - pillW * 0.5f);
                        const D2D1_RECT_F nameRc = D2D1::RectF(px - pillW * 0.5f, shelfRc.bottom - 18.0f,
                                                               px + pillW * 0.5f, shelfRc.bottom - 3.0f);
                        dc->FillRoundedRectangle(D2D1::RoundedRect(nameRc, 7.5f, 7.5f),
                                                 renderer.Brush(D2D1::ColorF(0.08f, 0.09f, 0.11f, 0.90f * hA)).Get());
                        dc->DrawTextW(shortName.c_str(), static_cast<UINT32>(shortName.size()), nFmt, nameRc,
                                      renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f * hA)).Get(),
                                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                }
            };

            for (const auto& cmd : drawList) {
                if (cmd.fileIdx != topHoverFileIdx) renderOne(cmd);
            }
            for (const auto& cmd : drawList) {
                if (cmd.fileIdx == topHoverFileIdx) renderOne(cmd);
            }

            dc->PopAxisAlignedClip();
        }
    }

    // -------------------------------------------------------------------------
    // RIGHT: Unified Clipboard Stack (left Clear pill + day/time groups below)
    // -------------------------------------------------------------------------
    {
        const auto displayClips = BuildDisplayClipOrder(drawer);
        const float boxLeft = clipRect.left + kClipBoxInsetX;
        const float boxRight = clipRect.right - kClipBoxInsetX;

        // Find hovered card for subtle clock/status readout on right side of header
        int hoveredDisplayIdx = -1;
        for (size_t i = 0; i < displayClips.size(); ++i) {
            const auto& dcItem = displayClips[i];
            const bool isCardHit = dcItem.isPinned
                ? ((state.hoveredHit == HitId::ClipboardPinnedCard || state.hoveredHit == HitId::ClipboardPinnedUnpin) &&
                   state.hoveredHitPayload == dcItem.pinnedIdx)
                : ((state.hoveredHit == HitId::ClipboardLiveCard || state.hoveredHit == HitId::ClipboardLivePin) &&
                   state.hoveredHitPayload == dcItem.historyIdx);
            if (isCardHit) {
                hoveredDisplayIdx = static_cast<int>(i);
                break;
            }
        }

        auto* hdrFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.2f);
        if (hdrFmt) {
            hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            dc->DrawTextW(L"剪贴板", 3, hdrFmt,
                          D2D1::RectF(boxLeft, clipRect.top - 1.0f, boxLeft + 40.0f, clipRect.top + kHeaderH - 2.0f),
                          renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f)).Get());
        }

        // Left-side [清空 / 确认清空] pill matching File Drawer's exact UI (only clears unpinned history)
        bool hasUnpinnedHistory = false;
        for (const auto& d : displayClips) {
            if (!d.isPinned) { hasUnpinnedHistory = true; break; }
        }
        float statusLeft = boxLeft + 44.0f;
        if (hasUnpinnedHistory) {
            const wchar_t* clrLabel = state.clipConfirmClearArmed ? L"确认清空" : L"清空";
            const float clrW = state.clipConfirmClearArmed ? 52.0f : 36.0f;
            const D2D1_RECT_F clrRc = D2D1::RectF(boxLeft + 41.0f, clipRect.top + 0.5f,
                                                  boxLeft + 41.0f + clrW, clipRect.top + 17.5f);
            const bool hovClr = (state.hoveredHit == HitId::ClipboardClearAll);
            const D2D1_COLOR_F clrBg = state.clipConfirmClearArmed
                ? D2D1::ColorF(1.0f, 0.27f, 0.23f, hovClr ? 0.92f : 0.80f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, hovClr ? 0.18f : 0.10f);
            dc->FillRoundedRectangle(D2D1::RoundedRect(clrRc, 8.5f, 8.5f), renderer.Brush(clrBg).Get());
            auto* pillFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 9.5f);
            if (pillFmt) {
                pillFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                pillFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                dc->DrawTextW(clrLabel, static_cast<UINT32>(wcslen(clrLabel)), pillFmt, clrRc,
                              renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, state.clipConfirmClearArmed ? 0.98f : 0.82f)).Get());
            }
            outHits.push_back(HitTarget{ HitId::ClipboardClearAll, clrRc, false, 0 });
            statusLeft = clrRc.right + 4.0f;
        }

        // Right-aligned compact count / hover timestamp (hidden when armed so 确认清空 never collides)
        if (!state.clipConfirmClearArmed) {
            auto* tagFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 8.7f);
            if (tagFmt) {
                tagFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                tagFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                std::wstring statusStr;
                if (!state.clipboardSyncEnabled && displayClips.empty()) {
                    statusStr = L"已停用";
                } else if (hoveredDisplayIdx >= 0) {
                    const auto& hItem = displayClips[static_cast<size_t>(hoveredDisplayIdx)];
                    statusStr = FormatClipHeaderTime(hItem.displayTicks, hItem.isLive, hItem.isPinned);
                } else if (!displayClips.empty()) {
                    wchar_t buf[24]{};
                    _snwprintf_s(buf, _TRUNCATE, L"%zu 项", displayClips.size());
                    statusStr = buf;
                } else {
                    statusStr = state.clipboardSyncEnabled ? L"实时同步" : L"已停用";
                }
                if (boxRight > statusLeft + 18.0f) {
                    dc->DrawTextW(statusStr.c_str(), static_cast<UINT32>(statusStr.size()), tagFmt,
                                  D2D1::RectF(statusLeft, clipRect.top - 1.0f, boxRight, clipRect.top + kHeaderH - 2.0f),
                                  renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (hoveredDisplayIdx >= 0) ? 0.72f : (state.clipboardSyncEnabled ? 0.48f : 0.30f))).Get(),
                                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        }

        const float listTop = clipRect.top + kHeaderH + 1.0f;
        const float listBot = clipRect.bottom - 1.0f;
        const D2D1_RECT_F listClip = D2D1::RectF(clipRect.left, listTop, clipRect.right, listBot);
        const float maxScrollY = ComputeClipboardMaxScrollY(drawer, listBot - listTop);
        const float scrollY = std::clamp(state.clipboardScrollY, 0.0f, maxScrollY);

        if (displayClips.empty()) {
            dc->PushAxisAlignedClip(listClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            const D2D1_RECT_F emptyRc = D2D1::RectF(boxLeft, listTop + 4.5f, boxRight, listTop + 4.5f + kClipTextH + 6.0f);
            dc->FillRoundedRectangle(D2D1::RoundedRect(emptyRc, kClipBoxRadius, kClipBoxRadius),
                                     renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.045f)).Get());
            dc->DrawRoundedRectangle(D2D1::RoundedRect(emptyRc, kClipBoxRadius, kClipBoxRadius),
                                     renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.085f)).Get(), 0.75f);
            auto* eFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_NORMAL, 9.8f);
            if (eFmt) {
                eFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                eFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                const wchar_t* msg = state.clipboardSyncEnabled ? L"当前剪贴板为空" : L"已在设置中关闭同步";
                dc->DrawTextW(msg, static_cast<UINT32>(wcslen(msg)), eFmt, emptyRc,
                              renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f)).Get());
            }
            dc->PopAxisAlignedClip();
        } else {
            const size_t n = displayClips.size();
            std::vector<ClipCardVisualAnim> anims(n);
            std::vector<float> rowHeights(n, kClipTextH);
            std::vector<float> strides(n, kClipTextStride);
            std::vector<float> baseTops(n, 0.0f);
            std::vector<bool> startsNewGroup(n, false);
            std::vector<float> groupLabelBaseTops(n, 0.0f);

            float yCursor = listTop + 2.0f - scrollY;
            for (size_t i = 0; i < n; ++i) {
                const auto& item = displayClips[i];
                const bool isNewGroup = (i == 0 || item.section != displayClips[i - 1].section);
                startsNewGroup[i] = isNewGroup;
                if (isNewGroup) {
                    if (i > 0) yCursor += kClipGroupGap;
                    groupLabelBaseTops[i] = yCursor;
                    yCursor += kClipGroupLabelH + 1.5f;
                }
                baseTops[i] = yCursor;
                const float contentY = yCursor + scrollY - listTop;
                if (state.onClipCardLayout && item.entry->contentKey != 0) {
                    state.onClipCardLayout(item.entry->contentKey, contentY);
                }
                if (state.getClipCardAnim) {
                    anims[i] = state.getClipCardAnim(item.entry->contentKey, item.isPinned);
                } else {
                    anims[i].rawPinMix = item.isPinned ? 1.0f : 0.0f;
                    anims[i].settleY = item.isPinned ? 0.0f : -1.0f;
                    anims[i].pinBtnScale = 1.0f;
                    anims[i].hoverMix = (static_cast<int>(i) == hoveredDisplayIdx) ? 1.0f : 0.0f;
                }
                const bool isImg = (item.entry->kind == ClipContentKind::Image);
                rowHeights[i] = isImg ? kClipImageH : kClipTextH;
                strides[i] = isImg ? kClipImageStride : kClipTextStride;
                const bool groupEndsHere = (i + 1 >= n || displayClips[i + 1].section != item.section);
                if (groupEndsHere) {
                    yCursor += rowHeights[i];
                } else {
                    yCursor += strides[i];
                }
            }

            // Downward-only accordion parting so upper cards never push into headers above them
            std::vector<float> drawShifts(n, 0.0f);
            std::vector<float> drawTops(n, 0.0f);
            for (size_t i = 0; i < n; ++i) {
                float shiftY = 0.0f;
                for (size_t q = 0; q < i; ++q) {
                    const float qHv = std::clamp(anims[q].hoverMix, 0.0f, 1.08f);
                    if (qHv <= 0.002f) continue;
                    const bool qGroupEnds = (q + 1 >= n || displayClips[q + 1].section != displayClips[q].section);
                    if (!qGroupEnds) {
                        shiftY += ((rowHeights[q] - strides[q]) + 4.0f) * qHv;
                    }
                }
                drawShifts[i] = shiftY;
                const float clampedSettleY = std::clamp(anims[i].settleY, -2.2f, 2.5f);
                drawTops[i] = baseTops[i] + shiftY + clampedSettleY + anims[i].offsetY;
            }

            const float topFade = std::clamp(scrollY / 9.0f, 0.0f, 1.0f);
            const float maxBottom = drawTops.back() + rowHeights.back() + 2.0f;
            const float botFade = std::clamp((maxBottom - listBot) / 10.0f, 0.0f, 1.0f);
            bool pushedMaskLayer = false;
            if (topFade > 0.01f || botFade > 0.01f) {
                if (auto mask = CreateClipVignetteBrush(dc, listTop, listBot, topFade, botFade)) {
                    D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                        listClip, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                        D2D1::IdentityMatrix(), 1.0f, mask.Get(), D2D1_LAYER_OPTIONS1_NONE
                    );
                    dc->PushLayer(lp, nullptr);
                    pushedMaskLayer = true;
                }
            }
            if (!pushedMaskLayer) {
                dc->PushAxisAlignedClip(listClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            }

            auto renderClipBox = [&](size_t i) {
                const auto& item = displayClips[i];
                const ClipboardEntry& entry = *item.entry;
                const ClipCardVisualAnim& an = anims[i];
                const float pinMix = std::clamp(an.rawPinMix, 0.0f, 1.0f);
                const float floatAmt = 1.0f - pinMix;
                const float hv = std::clamp(an.hoverMix, 0.0f, 1.08f);
                const float hvClamped = std::clamp(hv, 0.0f, 1.0f);
                const float lift = std::clamp(an.floatLift, 0.0f, 1.18f);
                const float liftClamped = std::clamp(lift, 0.0f, 1.0f);
                const float rowH = rowHeights[i];

                const float liftScale = 1.0f + 0.007f * floatAmt + 0.015f * hv + 0.068f * lift;
                const float liftY = -0.75f * hv - 2.0f * liftClamped;
                const float cx = (boxLeft + boxRight) * 0.5f;
                const float cy0 = drawTops[i] + rowH * 0.5f;
                const float cy = cy0 + liftY;
                const D2D1_RECT_F rowRc = D2D1::RectF(boxLeft, drawTops[i], boxRight, drawTops[i] + rowH);

                if (rowRc.bottom < listTop - 12.0f || rowRc.top > listBot + 12.0f) {
                    return;
                }

                const HitId cardHit = item.isPinned ? HitId::ClipboardPinnedCard : HitId::ClipboardLiveCard;
                const HitId pinHit = item.isPinned ? HitId::ClipboardPinnedUnpin : HitId::ClipboardLivePin;
                const int payloadIdx = item.isPinned ? item.pinnedIdx : item.historyIdx;
                const bool hovCard = (state.hoveredHit == cardHit) && (state.hoveredHitPayload == payloadIdx);
                const bool hovPin  = (state.hoveredHit == pinHit)  && (state.hoveredHitPayload == payloadIdx);
                const bool showCopied = (entry.id != 0 && state.copiedClipFeedbackId == entry.id);

                D2D1_MATRIX_3X2_F prevTf{};
                dc->GetTransform(&prevTf);
                if (std::fabs(liftScale - 1.0f) > 0.001f || std::fabs(liftY) > 0.01f) {
                    dc->SetTransform(
                        D2D1::Matrix3x2F::Scale(liftScale, liftScale, D2D1::Point2F(cx, cy0)) *
                        D2D1::Matrix3x2F::Translation(0.0f, liftY) * prevTf
                    );
                }

                // Compact soft elevation shadow (deepens noticeably while flying up into Pinned section)
                const float shY = 0.5f + 1.3f * floatAmt + 1.1f * hv + 5.5f * liftClamped;
                const float shSp = 0.35f + 0.75f * floatAmt + 0.75f * hv + 3.2f * liftClamped;
                const float shAlpha = 0.20f + 0.14f * floatAmt + 0.14f * hvClamped + 0.26f * liftClamped;
                dc->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(rowRc.left - shSp * 0.35f, rowRc.top + shY,
                                                  rowRc.right + shSp * 0.35f, rowRc.bottom + shY + shSp * 0.25f),
                                      kClipBoxRadius + 0.4f, kClipBoxRadius + 0.4f),
                    renderer.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, shAlpha)).Get()
                );

                // Authentic iOS dark-mode text box: opaque dark base + restrained neutral surface tint + crisp hairline
                dc->FillRoundedRectangle(D2D1::RoundedRect(rowRc, kClipBoxRadius, kClipBoxRadius),
                                         renderer.Brush(D2D1::ColorF(0.086f, 0.086f, 0.096f, 0.985f)).Get());
                const float fillAlpha = 0.055f + 0.040f * floatAmt + 0.042f * hvClamped + 0.055f * liftClamped + (hovCard ? 0.018f : 0.0f);
                dc->FillRoundedRectangle(D2D1::RoundedRect(rowRc, kClipBoxRadius, kClipBoxRadius),
                                         renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, fillAlpha)).Get());
                const float rimAlpha = 0.095f + 0.055f * floatAmt + 0.085f * hvClamped + 0.16f * liftClamped;
                const D2D1_COLOR_F rimCol = (liftClamped > 0.05f)
                    ? D2D1::ColorF(0.32f * liftClamped + (1.0f - liftClamped),
                                   0.66f * liftClamped + (1.0f - liftClamped),
                                   1.0f, rimAlpha)
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, rimAlpha);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(rowRc, kClipBoxRadius, kClipBoxRadius),
                                         renderer.Brush(rimCol).Get(), 0.75f + 0.35f * liftClamped);

                const float pinBtnSz = 16.5f;
                const D2D1_RECT_F pinRc = D2D1::RectF(
                    rowRc.right - 4.0f - pinBtnSz,
                    (rowRc.top + rowRc.bottom - pinBtnSz) * 0.5f,
                    rowRc.right - 4.0f,
                    (rowRc.top + rowRc.bottom + pinBtnSz) * 0.5f
                );
                const D2D1_RECT_F bodyRc = D2D1::RectF(rowRc.left, rowRc.top, pinRc.left - 2.0f, rowRc.bottom);

                if (showCopied) {
                    auto* okFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.6f);
                    if (okFmt) {
                        okFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                        okFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        dc->DrawTextW(L"✓ 已复制", 5, okFmt, bodyRc,
                                      renderer.Brush(D2D1::ColorF(0.20f, 0.85f, 0.45f, 0.96f)).Get());
                    }
                } else if (entry.kind == ClipContentKind::Image) {
                    const float thumbH = rowH - 7.0f;
                    const float thumbW = std::min(52.0f, thumbH * 1.48f);
                    const D2D1_RECT_F tRc = D2D1::RectF(rowRc.left + 5.5f, (rowRc.top + rowRc.bottom - thumbH) * 0.5f,
                                                        rowRc.left + 5.5f + thumbW, (rowRc.top + rowRc.bottom + thumbH) * 0.5f);
                    if (state.resolveDrawerBitmap && entry.thumbPixels && entry.thumbW > 0 && entry.thumbH > 0) {
                        const uint64_t bmpKey = !item.isPinned
                            ? (0x8000000000000000ull | entry.imageVersion)
                            : entry.id;
                        if (ID2D1Bitmap1* bmp = state.resolveDrawerBitmap(bmpKey, entry.thumbPixels->data(), entry.thumbW, entry.thumbH)) {
                            Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> cg;
                            if (SUCCEEDED(renderer.D2DFactory()->CreateRoundedRectangleGeometry(
                                D2D1::RoundedRect(tRc, 4.2f, 4.2f), &cg)) && cg) {
                                D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                                    tRc, cg.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                    D2D1::IdentityMatrix(), 1.0f, nullptr, D2D1_LAYER_OPTIONS1_NONE
                                );
                                dc->PushLayer(lp, nullptr);
                                const D2D1_SIZE_F sz = bmp->GetSize();
                                const float sc = std::max((tRc.right - tRc.left) / std::max(sz.width, 1.0f),
                                                          (tRc.bottom - tRc.top) / std::max(sz.height, 1.0f));
                                const float dw = sz.width * sc;
                                const float dh = sz.height * sc;
                                dc->DrawBitmap(bmp, D2D1::RectF(
                                    (tRc.left + tRc.right - dw) * 0.5f,
                                    (tRc.top + tRc.bottom - dh) * 0.5f,
                                    (tRc.left + tRc.right + dw) * 0.5f,
                                    (tRc.top + tRc.bottom + dh) * 0.5f
                                ), 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                                dc->PopLayer();
                            }
                        }
                    }
                    auto* lblFmt = fonts.clipText ? fonts.clipText.Get() : renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 11.4f);
                    if (lblFmt) {
                        const wchar_t* imgLbl = item.isPinned ? L"图片" : (item.isLive ? L"剪贴板图片" : L"历史图片");
                        dc->DrawTextW(imgLbl, static_cast<UINT32>(wcslen(imgLbl)), lblFmt,
                                      D2D1::RectF(tRc.right + 6.0f, rowRc.top, pinRc.left - 2.0f, rowRc.bottom),
                                      renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f)).Get(),
                                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                } else {
                    auto* cFmt = fonts.clipText ? fonts.clipText.Get() : renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 11.6f);
                    if (cFmt) {
                        DrawClipTextRow(renderer,
                                        D2D1::RectF(rowRc.left + 8.0f, rowRc.top, pinRc.left - 3.0f, rowRc.bottom),
                                        entry.text, cFmt, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f));
                    }
                }

                // Concentric inline thumbtack button preserving SettingsWindow elastic rotation & pop
                const float pcx = (pinRc.left + pinRc.right) * 0.5f;
                const float pcy = (pinRc.top + pinRc.bottom) * 0.5f;
                D2D1_MATRIX_3X2_F pinPrevTf{};
                dc->GetTransform(&pinPrevTf);
                if (std::fabs(an.pinBtnScale - 1.0f) > 0.002f) {
                    dc->SetTransform(D2D1::Matrix3x2F::Scale(an.pinBtnScale, an.pinBtnScale, D2D1::Point2F(pcx, pcy)) * pinPrevTf);
                }
                const float pinPadAlpha = 0.16f * pinMix + (hovPin ? 0.10f : 0.0f);
                if (pinPadAlpha > 0.005f) {
                    const D2D1_COLOR_F pinPadCol = D2D1::ColorF(
                        1.0f * floatAmt + 0.04f * pinMix,
                        1.0f * floatAmt + 0.52f * pinMix,
                        1.0f,
                        pinPadAlpha
                    );
                    dc->FillRoundedRectangle(D2D1::RoundedRect(pinRc, 4.4f, 4.4f),
                                             renderer.Brush(pinPadCol).Get());
                }
                const float unpinnedAlpha = hovPin ? 0.88f : 0.46f;
                const D2D1_COLOR_F pinGlyphCol = D2D1::ColorF(
                    1.0f * floatAmt + 0.16f * pinMix,
                    1.0f * floatAmt + 0.58f * pinMix,
                    1.0f,
                    unpinnedAlpha * floatAmt + 0.98f * pinMix
                );
                DrawIosPinGlyph(dc, renderer.RoundStrokeStyle(), pcx, pcy, 0.88f, an.rawPinMix, pinGlyphCol);
                dc->SetTransform(pinPrevTf);

                dc->SetTransform(prevTf);

                const float halfScaledH = rowH * 0.5f * liftScale;
                const float hTop = std::max(listTop, cy - halfScaledH);
                const float hBot = std::min(listBot, cy + halfScaledH);
                if (hBot > hTop + 1.0f) {
                    outHits.push_back(HitTarget{ cardHit, D2D1::RectF(rowRc.left, hTop, pinRc.left - 2.0f, hBot), false, payloadIdx });
                    outHits.push_back(HitTarget{ pinHit, D2D1::RectF(pinRc.left - 2.0f, hTop, rowRc.right, hBot), false, payloadIdx });
                }
            };

            // Pass 1: section headers + resting cards back-to-front; Pass 2: flying pinned card(s) strictly on top
            auto* clipGrpFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 8.8f);
            if (clipGrpFmt) {
                clipGrpFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                clipGrpFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            for (size_t i = 0; i < n; ++i) {
                if (startsNewGroup[i] && clipGrpFmt) {
                    const float lblY = groupLabelBaseTops[i] + drawShifts[i];
                    if (lblY + kClipGroupLabelH >= listTop - 4.0f && lblY <= listBot + 4.0f) {
                        const wchar_t* lbl = ClipSectionLabel(displayClips[i].section);
                        const bool isPinnedHdr = (displayClips[i].section == ClipSection::Pinned);
                        dc->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), clipGrpFmt,
                                      D2D1::RectF(boxLeft + 2.0f, lblY, boxRight - 2.0f, lblY + kClipGroupLabelH),
                                      renderer.Brush(isPinnedHdr
                                          ? D2D1::ColorF(0.36f, 0.70f, 1.0f, 0.78f)
                                          : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.50f)).Get(),
                                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                }
                if (anims[i].floatLift <= 0.02f) {
                    renderClipBox(i);
                }
            }
            for (size_t i = 0; i < n; ++i) {
                if (anims[i].floatLift > 0.02f) {
                    renderClipBox(i);
                }
            }

            if (pushedMaskLayer) {
                dc->PopLayer();
            } else {
                dc->PopAxisAlignedClip();
            }
        }
    }
}

} // namespace yland
