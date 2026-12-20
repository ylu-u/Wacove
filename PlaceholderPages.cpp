#include "ui/Pages.h"

namespace yland {

namespace {

void DrawDashedPlaceholder(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    wchar_t glyph,
    const wchar_t* title,
    const wchar_t* subtitle
) {
    auto* dc = renderer.DC();
    const auto& fonts = renderer.Fonts();

    D2D1_RECT_F boxRect = D2D1::RectF(
        contentRect.left + 4.0f,
        contentRect.top + 4.0f,
        contentRect.right - 4.0f,
        contentRect.bottom - 4.0f
    );

    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dashedStyle;
    D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND,
        10.0f,
        D2D1_DASH_STYLE_CUSTOM,
        0.0f
    );
    const float dashes[] = { 4.0f, 4.0f };
    renderer.D2DFactory()->CreateStrokeStyle(props, dashes, 2, &dashedStyle);

    auto borderBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(boxRect, 15.0f, 15.0f), borderBrush.Get(), 1.5f, dashedStyle.Get());

    const float midY = (boxRect.top + boxRect.bottom) * 0.5f;

    D2D1_RECT_F iconRect = D2D1::RectF(boxRect.left, midY - 32.0f, boxRect.right, midY - 4.0f);
    auto iconBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.48f));
    wchar_t g[2] = { glyph, L'\0' };
    dc->DrawTextW(g, 1, fonts.emptyIcon.Get(), iconRect, iconBrush.Get());

    D2D1_RECT_F titleRect = D2D1::RectF(boxRect.left, midY + 1.0f, boxRect.right, midY + 21.0f);
    auto titleBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.88f));
    dc->DrawTextW(title, static_cast<UINT32>(wcslen(title)), fonts.emptyTitle.Get(), titleRect, titleBrush.Get());

    D2D1_RECT_F subRect = D2D1::RectF(boxRect.left, midY + 22.0f, boxRect.right, midY + 40.0f);
    auto subBrush = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.45f));
    dc->DrawTextW(subtitle, static_cast<UINT32>(wcslen(subtitle)), fonts.emptySubtitle.Get(), subRect, subBrush.Get());
}

} // namespace

void DrawFilesPlaceholderPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect
) {
    DrawDashedPlaceholder(
        renderer,
        contentRect,
        L'\uE8B7',
        L"文件中转站",
        L"拖放文件暂存 · 下一阶段开放"
    );
}

} // namespace yland
