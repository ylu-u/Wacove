#include "ui/Pages.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace yland {

namespace {

constexpr float kBlockH = 116.0f;
constexpr float kRowH = 26.0f;
constexpr float kRowGap = 2.0f;
constexpr float kPadY = 2.0f;

constexpr D2D1_COLOR_F kIosRed = { 253.0f / 255.0f, 68.0f / 255.0f, 57.0f / 255.0f, 1.0f };
constexpr D2D1_COLOR_F kIosGray = { 142.0f / 255.0f, 142.0f / 255.0f, 147.0f / 255.0f, 1.0f };

float SmoothstepF(float e0, float e1, float v) {
    const float u = std::clamp((v - e0) / std::max(e1 - e0, 1e-4f), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> CreateVignetteBrush(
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

void DrawExclamationBadge(
    Renderer& renderer,
    float cx,
    float cy,
    float r
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    if (!dc || !factory) return;

    D2D1_GRADIENT_STOP stops[3] = {
        { 0.0f,  D2D1::ColorF(255.0f / 255.0f, 84.0f / 255.0f, 72.0f / 255.0f, 1.0f) },
        { 0.55f, kIosRed },
        { 1.0f,  D2D1::ColorF(235.0f / 255.0f, 50.0f / 255.0f, 40.0f / 255.0f, 1.0f) }
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> gradBr;
    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 3, &coll)) &&
        SUCCEEDED(dc->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, cy - r), D2D1::Point2F(cx, cy + r)),
            coll.Get(), &gradBr))) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), gradBr.Get());
    } else {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), renderer.Brush(kIosRed).Get());
    }

    auto whiteBr = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f));
    constexpr float kTopY = -5.1f;
    constexpr float kTopR = 2.45f;
    constexpr float kBotY = 0.7f;
    constexpr float kBotR = 1.45f;

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> stem;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(factory->CreatePathGeometry(&stem)) && SUCCEEDED(stem->Open(&sink))) {
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        sink->BeginFigure(D2D1::Point2F(cx - kTopR, cy + kTopY), D2D1_FIGURE_BEGIN_FILLED);
        D2D1_ARC_SEGMENT topArc{};
        topArc.point = D2D1::Point2F(cx + kTopR, cy + kTopY);
        topArc.size = D2D1::SizeF(kTopR, kTopR);
        topArc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
        topArc.arcSize = D2D1_ARC_SIZE_SMALL;
        sink->AddArc(topArc);
        sink->AddLine(D2D1::Point2F(cx + kBotR, cy + kBotY));
        D2D1_ARC_SEGMENT botArc{};
        botArc.point = D2D1::Point2F(cx - kBotR, cy + kBotY);
        botArc.size = D2D1::SizeF(kBotR, kBotR);
        botArc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
        botArc.arcSize = D2D1_ARC_SIZE_SMALL;
        sink->AddArc(botArc);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(sink->Close())) {
            dc->FillGeometry(stem.Get(), whiteBr.Get());
        }
    }

    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 5.85f), 2.15f, 2.15f), whiteBr.Get());
}

void DrawIosInfoIcon(
    Renderer& renderer,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    bool active,
    bool hovered,
    bool rowHovered
) {
    auto* dc = renderer.DC();
    if (!dc) return;

    constexpr float r = 6.2f;
    if (active) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), renderer.Brush(kIosRed).Get());
        auto whiteBr = renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 2.65f), 0.95f, 0.95f), whiteBr.Get());
        dc->DrawLine(D2D1::Point2F(cx, cy - 0.5f), D2D1::Point2F(cx, cy + 3.05f), whiteBr.Get(), 1.45f, roundCap);
    } else {
        const D2D1_COLOR_F col = hovered
            ? D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.92f)
            : (rowHovered
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.58f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.26f));
        auto br = renderer.Brush(col);
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), br.Get(), 1.25f);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 2.6f), 0.85f, 0.85f), br.Get());
        dc->DrawLine(D2D1::Point2F(cx, cy - 0.45f), D2D1::Point2F(cx, cy + 2.9f), br.Get(), 1.30f, roundCap);
    }
}

void DrawChevron(
    ID2D1DeviceContext* dc,
    ID2D1StrokeStyle* roundCap,
    float cx,
    float cy,
    int dir,
    ID2D1Brush* brush
) {
    if (!dc || !brush) return;
    const float dx = (dir < 0) ? -2.2f : 2.2f;
    dc->DrawLine(D2D1::Point2F(cx - dx, cy - 3.6f), D2D1::Point2F(cx + dx, cy), brush, 1.45f, roundCap);
    dc->DrawLine(D2D1::Point2F(cx + dx, cy), D2D1::Point2F(cx - dx, cy + 3.6f), brush, 1.45f, roundCap);
}

float MeasureSingleLineWidth(IDWriteFactory* dwrite, IDWriteTextFormat* fmt, const std::wstring& text) {
    if (!dwrite || !fmt || text.empty()) {
        return 0.0f;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), fmt, 2048.0f, 32.0f, &layout)) || !layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS tm{};
    return SUCCEEDED(layout->GetMetrics(&tm)) ? tm.widthIncludingTrailingWhitespace : 0.0f;
}

Microsoft::WRL::ComPtr<ID2D1StrokeStyle> CreateDashedCircleStroke(ID2D1Factory1* factory) {
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> style;
    if (!factory) {
        return style;
    }
    const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND,
        10.0f,
        D2D1_DASH_STYLE_CUSTOM,
        0.0f
    );
    const float dashes[] = { 1.45f, 1.85f };
    factory->CreateStrokeStyle(props, dashes, 2, &style);
    return style;
}

} // namespace

float ComputeRemindersMaxScrollY(size_t activeItemCount, float viewportH) {
    const size_t totalRows = activeItemCount + 1;
    const float totalH = 2.0f * kPadY +
                         static_cast<float>(totalRows) * kRowH +
                         static_cast<float>(totalRows - 1) * kRowGap;
    return std::max(0.0f, totalH - std::max(1.0f, viewportH));
}

void DrawRemindersPage(
    Renderer& renderer,
    const D2D1_RECT_F& contentRect,
    const UiRenderState& state,
    std::vector<HitTarget>& outHits,
    D2D1_POINT_2F* outCaretDip
) {
    auto* dc = renderer.DC();
    auto* factory = renderer.D2DFactory();
    auto* dwrite = renderer.DWriteFactory();
    const auto& fonts = renderer.Fonts();
    ID2D1StrokeStyle* roundCap = renderer.RoundStrokeStyle();
    if (!dc || !factory || !dwrite) {
        return;
    }

    const float x = contentRect.left;
    const float totalH = contentRect.bottom - contentRect.top;
    const float y = contentRect.top + std::max(0.0f, (totalH - kBlockH) * 0.5f);

    // Left-anchored iOS medium widget module [x+4 .. x+292]; inspector blooms right into [x+302 .. right-2]
    DrawExclamationBadge(renderer, x + 20.5f, y + 20.5f, 14.5f);

    const std::wstring countStr = std::to_wstring(std::max(0, state.activeReminderCount));
    if (IDWriteTextFormat* countFmt = renderer.GetWidgetTextFormat(fonts.displayFamily, DWRITE_FONT_WEIGHT_BOLD, 28.0f)) {
        countFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        countFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_FAR);
        DrawTextWithTypography(
            dc, dwrite, countStr, countFmt, fonts.tabularFigures.Get(),
            D2D1::RectF(x + 5.0f, y + 52.0f, x + 86.0f, y + 89.0f),
            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f)).Get()
        );
        countFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    if (IDWriteTextFormat* labelFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_BOLD, 15.5f)) {
        labelFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        labelFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        dc->DrawTextW(
            L"提醒事项", 4, labelFmt,
            D2D1::RectF(x + 5.0f, y + 92.0f, x + 88.0f, y + 115.0f),
            renderer.Brush(kIosRed).Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP
        );
    }

    const float listLeft = x + 94.0f;
    const float listRight = std::min(contentRect.right - 4.0f, x + 292.0f);
    const float listTop = y + 2.0f;
    const float listBot = y + 114.0f;
    const float listH = std::max(1.0f, listBot - listTop);
    const D2D1_RECT_F listClipRc = D2D1::RectF(listLeft, listTop, listRight, listBot);

    const size_t activeCount = state.activeReminders ? state.activeReminders->size() : 0;
    const float maxScrollY = ComputeRemindersMaxScrollY(activeCount, listH);
    const float scrollY = std::clamp(state.remindersScrollY, 0.0f, maxScrollY);

    const float topFade = (maxScrollY > 0.5f) ? std::clamp(scrollY / 10.0f, 0.0f, 1.0f) : 0.0f;
    const float botFade = (maxScrollY > 0.5f) ? std::clamp((maxScrollY - scrollY) / 10.0f, 0.0f, 1.0f) : 0.0f;
    auto mask = CreateVignetteBrush(dc, listTop, listBot, topFade, botFade);
    if (mask) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            listClipRc, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(), 1.0f, mask.Get(), D2D1_LAYER_OPTIONS1_NONE
        );
        dc->PushLayer(lp, nullptr);
    } else {
        dc->PushAxisAlignedClip(listClipRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }

    IDWriteTextFormat* rowFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 12.4f);
    IDWriteTextFormat* tagFmt = renderer.GetWidgetTextFormat(fonts.displayFamily, DWRITE_FONT_WEIGHT_MEDIUM, 9.8f);
    const float checkCx = listLeft + 10.0f;
    const float textLeft = listLeft + 27.0f;
    constexpr float kRingR = 7.3f;
    constexpr float kRingStroke = 2.15f;

    const ReminderItem* inspectedItem = nullptr;
    int inspectedIdx = -1;
    float inspectedAnchorY = y + kBlockH * 0.5f;

    for (size_t i = 0; i < activeCount; ++i) {
        const auto& item = (*state.activeReminders)[i];
        const float rowTop = listTop + kPadY + static_cast<float>(i) * (kRowH + kRowGap) - scrollY;
        const float rowBot = rowTop + kRowH;
        const float rowCy = 0.5f * (rowTop + rowBot);

        const bool isInspected = (state.infoReminderId != 0 && item.id == state.infoReminderId);
        if (isInspected) {
            inspectedItem = &item;
            inspectedIdx = static_cast<int>(i);
            inspectedAnchorY = std::clamp(rowCy, listTop + 12.0f, listBot - 12.0f);
        }

        if (rowBot < listTop - 2.0f || rowTop > listBot + 2.0f) {
            continue;
        }

        const bool checkHovered = (state.hoveredHit == HitId::ReminderCheck && state.hoveredReminderIndex == static_cast<int>(i));
        const bool infoHovered = (state.hoveredHit == HitId::ReminderInfo && state.hoveredReminderIndex == static_cast<int>(i));
        const bool rowHovered = checkHovered || infoHovered;

        if (item.completing) {
            const float elapsed = (state.frameTickMs >= item.completeStartMs)
                ? static_cast<float>(state.frameTickMs - item.completeStartMs)
                : 0.0f;
            const float p = std::clamp(elapsed / 220.0f, 0.0f, 1.0f);
            const float ease = p * p * (3.0f - 2.0f * p);
            dc->DrawEllipse(
                D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), kRingR, kRingR),
                renderer.Brush(kIosRed).Get(), kRingStroke
            );
            const float dotR = 4.45f * ease;
            if (dotR > 0.1f) {
                dc->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), dotR, dotR),
                    renderer.Brush(kIosRed).Get()
                );
            }
        } else {
            if (checkHovered) {
                dc->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), kRingR, kRingR),
                    renderer.Brush(D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.12f)).Get()
                );
            }
            const D2D1_COLOR_F ringCol = checkHovered
                ? D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.88f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f);
            dc->DrawEllipse(
                D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), kRingR, kRingR),
                renderer.Brush(ringCol).Get(), kRingStroke
            );
        }

        const float infoCx = listRight - 10.0f;
        float textRight = listRight - 22.0f;
        std::wstring shortDate;
        if (!item.completing && !item.dueDate.empty()) {
            shortDate = ReminderService::FormatShortDateLabel(item.dueDate);
            if (!shortDate.empty() && tagFmt) {
                const float tagW = MeasureSingleLineWidth(dwrite, tagFmt, shortDate);
                textRight = infoCx - 11.0f - tagW - 4.0f;
                tagFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                tagFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                DrawTextWithTypography(
                    dc, dwrite, shortDate, tagFmt, fonts.tabularFigures.Get(),
                    D2D1::RectF(infoCx - 11.0f - tagW - 2.0f, rowTop, infoCx - 10.0f, rowBot),
                    renderer.Brush(D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.82f)).Get()
                );
                tagFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                tagFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
        }

        if (rowFmt && textRight > textLeft + 8.0f) {
            rowFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            rowFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            rowFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

            DWRITE_TRIMMING trim{};
            trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
            dwrite->CreateEllipsisTrimmingSign(rowFmt, &ellipsis);
            rowFmt->SetTrimming(&trim, ellipsis.Get());

            const D2D1_RECT_F textRc = D2D1::RectF(textLeft, rowTop, textRight, rowBot);
            const float txtAlpha = item.completing ? 0.42f : 0.94f;
            dc->DrawTextW(
                item.title.c_str(), static_cast<UINT32>(item.title.size()),
                rowFmt, textRc,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, txtAlpha)).Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP
            );

            if (item.completing) {
                const float maxLineW = textRight - textLeft;
                const float drawnW = std::min(maxLineW, MeasureSingleLineWidth(dwrite, rowFmt, item.title));
                if (drawnW > 1.0f) {
                    dc->DrawLine(
                        D2D1::Point2F(textLeft, rowCy),
                        D2D1::Point2F(textLeft + drawnW, rowCy),
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.48f)).Get(),
                        1.15f, roundCap
                    );
                }
            }

            DWRITE_TRIMMING noTrim{};
            noTrim.granularity = DWRITE_TRIMMING_GRANULARITY_NONE;
            rowFmt->SetTrimming(&noTrim, nullptr);
            rowFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }

        if (!item.completing) {
            DrawIosInfoIcon(renderer, roundCap, infoCx, rowCy, isInspected && state.reminderInfoMix > 0.1f, infoHovered, rowHovered);
        }

        if (rowCy >= listTop + 2.0f && rowCy <= listBot - 2.0f) {
            constexpr float kCheckHitR = 11.0f;
            outHits.push_back(HitTarget{
                HitId::ReminderCheck,
                D2D1::RectF(checkCx - kCheckHitR, rowCy - kCheckHitR, checkCx + kCheckHitR, rowCy + kCheckHitR),
                true,
                static_cast<int>(i)
            });
            if (!item.completing) {
                constexpr float kInfoHitR = 10.5f;
                outHits.push_back(HitTarget{
                    HitId::ReminderInfo,
                    D2D1::RectF(infoCx - kInfoHitR, rowCy - kInfoHitR, infoCx + kInfoHitR, rowCy + kInfoHitR),
                    true,
                    static_cast<int>(i)
                });
            }
        }
    }

    // Bottom "Create New Reminder" row with thickened iOS hollow dashed circle + higher-contrast input bubble
    {
        const float rowTop = listTop + kPadY + static_cast<float>(activeCount) * (kRowH + kRowGap) - scrollY;
        const float rowBot = rowTop + kRowH;
        if (rowBot >= listTop - 2.0f && rowTop <= listBot + 2.0f) {
            const float rowCy = 0.5f * (rowTop + rowBot);
            const bool newHovered = (state.hoveredHit == HitId::ReminderNewRow);

            if (state.editingReminder) {
                const D2D1_ROUNDED_RECT bubble = D2D1::RoundedRect(
                    D2D1::RectF(listLeft + 0.5f, rowTop + 1.0f, listRight - 0.5f, rowBot - 1.0f),
                    6.5f, 6.5f
                );
                dc->FillRoundedRectangle(bubble, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.105f)).Get());
                dc->DrawRoundedRectangle(bubble, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f)).Get(), 0.85f);
            }

            const D2D1_COLOR_F dashCol = state.editingReminder
                ? D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.98f)
                : (newHovered
                    ? D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, 0.85f)
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f));
            auto dashedStroke = CreateDashedCircleStroke(factory);
            dc->DrawEllipse(
                D2D1::Ellipse(D2D1::Point2F(checkCx, rowCy), kRingR, kRingR),
                renderer.Brush(dashCol).Get(), 1.95f, dashedStroke.Get()
            );

            const float inputRight = listRight - 7.0f;
            const float inputW = std::max(10.0f, inputRight - textLeft);

            if (rowFmt) {
                rowFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                rowFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                rowFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

                if (!state.editingReminder) {
                    const float phAlpha = newHovered ? 0.58f : 0.36f;
                    dc->DrawTextW(
                        L"新建提醒事项", 6, rowFmt,
                        D2D1::RectF(textLeft, rowTop, inputRight, rowBot),
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, phAlpha)).Get(),
                        D2D1_DRAW_TEXT_OPTIONS_CLIP
                    );
                } else {
                    const float baseW = MeasureSingleLineWidth(dwrite, rowFmt, state.reminderEditText);
                    const float compW = MeasureSingleLineWidth(dwrite, rowFmt, state.reminderImeComp);
                    const float totalTextW = baseW + compW;
                    const float scrollX = std::max(0.0f, totalTextW - (inputW - 2.0f));
                    const float drawX = textLeft - scrollX;

                    dc->PushAxisAlignedClip(D2D1::RectF(textLeft, rowTop, inputRight + 2.0f, rowBot), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

                    if (!state.reminderEditText.empty()) {
                        dc->DrawTextW(
                            state.reminderEditText.c_str(), static_cast<UINT32>(state.reminderEditText.size()),
                            rowFmt, D2D1::RectF(drawX, rowTop, drawX + baseW + 8.0f, rowBot),
                            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f)).Get(),
                            D2D1_DRAW_TEXT_OPTIONS_NONE
                        );
                    }
                    if (!state.reminderImeComp.empty()) {
                        const float compX = drawX + baseW;
                        dc->DrawTextW(
                            state.reminderImeComp.c_str(), static_cast<UINT32>(state.reminderImeComp.size()),
                            rowFmt, D2D1::RectF(compX, rowTop, compX + compW + 8.0f, rowBot),
                            renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.85f)).Get(),
                            D2D1_DRAW_TEXT_OPTIONS_NONE
                        );
                        dc->DrawLine(
                            D2D1::Point2F(compX, rowCy + 8.2f),
                            D2D1::Point2F(compX + compW, rowCy + 8.2f),
                            renderer.Brush(kIosRed).Get(), 1.2f
                        );
                    }

                    const float caretX = std::clamp(drawX + totalTextW + 0.5f, textLeft, inputRight);
                    if (state.caretVisible) {
                        dc->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(caretX, rowCy - 7.0f, caretX + 1.5f, rowCy + 7.0f), 0.75f, 0.75f),
                            renderer.Brush(kIosRed).Get()
                        );
                    }
                    if (outCaretDip) {
                        *outCaretDip = D2D1::Point2F(caretX, rowCy - 8.0f);
                    }

                    dc->PopAxisAlignedClip();
                }

                rowFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }

            const float hitTop = std::max(rowTop, listTop);
            const float hitBot = std::min(rowBot, listBot);
            if (hitBot - hitTop >= 8.0f) {
                outHits.push_back(HitTarget{
                    HitId::ReminderNewRow,
                    D2D1::RectF(listLeft, hitTop, listRight, hitBot),
                    false,
                    -1
                });
            }
        }
    }

    if (mask) {
        dc->PopLayer();
    } else {
        dc->PopAxisAlignedClip();
    }

    // Spring-animated in-place Info Inspector card (blooms smoothly to the right of the checklist)
    const float infoMix = std::clamp(state.reminderInfoMix, 0.0f, 1.0f);
    if (inspectedItem && infoMix > 0.008f) {
        const float cardL = listRight + 10.0f;
        const float cardR = contentRect.right - 2.0f;
        const float cardT = y + 2.0f;
        const float cardB = y + 114.0f;
        if (cardR - cardL >= 100.0f) {
            const float t = SmoothstepF(0.0f, 1.0f, infoMix);
            const float cardScale = 0.82f + 0.18f * t;
            const float cardDx = -(1.0f - t) * 14.0f;

            D2D1_MATRIX_3X2_F savedCard{};
            dc->GetTransform(&savedCard);
            dc->SetTransform(
                D2D1::Matrix3x2F::Scale(cardScale, cardScale, D2D1::Point2F(cardL, inspectedAnchorY)) *
                D2D1::Matrix3x2F::Translation(cardDx, 0.0f) *
                savedCard
            );

            D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                D2D1::RectF(cardL - 4.0f, cardT - 4.0f, cardR + 4.0f, cardB + 4.0f),
                nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::IdentityMatrix(), t, nullptr, D2D1_LAYER_OPTIONS1_NONE
            );
            dc->PushLayer(lp, nullptr);

            const D2D1_ROUNDED_RECT cardRr = D2D1::RoundedRect(D2D1::RectF(cardL, cardT, cardR, cardB), 12.5f, 12.5f);
            dc->FillRoundedRectangle(cardRr, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.075f)).Get());
            dc->DrawRoundedRectangle(cardRr, renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f)).Get(), 0.85f);

            const float padX = 9.0f;
            const float inL = cardL + padX;
            const float inR = cardR - padX;
            const bool allowHits = (infoMix > 0.35f);

            // Header: "日程日期" + optional "清除"
            if (IDWriteTextFormat* hdrFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.2f)) {
                hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                dc->DrawTextW(
                    L"日程日期", 4, hdrFmt,
                    D2D1::RectF(inL, cardT + 6.0f, inR - 30.0f, cardT + 22.0f),
                    renderer.Brush(kIosGray).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
                if (!inspectedItem->dueDate.empty()) {
                    const D2D1_RECT_F clrRc = D2D1::RectF(inR - 30.0f, cardT + 6.0f, inR, cardT + 22.0f);
                    const bool clrHov = (state.hoveredHit == HitId::ReminderDateClear);
                    hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    dc->DrawTextW(
                        L"清除", 2, hdrFmt, clrRc,
                        renderer.Brush(D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, clrHov ? 1.0f : 0.82f)).Get(),
                        D2D1_DRAW_TEXT_OPTIONS_CLIP
                    );
                    hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    if (allowHits) {
                        outHits.push_back(HitTarget{ HitId::ReminderDateClear, clrRc, false, inspectedIdx });
                    }
                }
                hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }

            // 3 Quick Date Chips: 今天 / 明天 / 后天
            const std::wstring isoToday = ReminderService::FormatIsoDateOffset(0);
            const std::wstring isoTomorrow = ReminderService::FormatIsoDateOffset(1);
            const std::wstring isoDayAfter = ReminderService::FormatIsoDateOffset(2);
            struct ChipDef {
                const wchar_t* label;
                HitId id;
                bool selected;
            };
            const ChipDef chips[3] = {
                { L"今天", HitId::ReminderDateToday,    inspectedItem->dueDate == isoToday },
                { L"明天", HitId::ReminderDateTomorrow, inspectedItem->dueDate == isoTomorrow },
                { L"后天", HitId::ReminderDateDayAfter, inspectedItem->dueDate == isoDayAfter }
            };
            constexpr float kChipGap = 4.0f;
            const float chipW = ((inR - inL) - 2.0f * kChipGap) / 3.0f;
            IDWriteTextFormat* chipFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.6f);
            for (int c = 0; c < 3; ++c) {
                const float cL = inL + static_cast<float>(c) * (chipW + kChipGap);
                const D2D1_RECT_F cRc = D2D1::RectF(cL, cardT + 26.0f, cL + chipW, cardT + 48.0f);
                const bool hov = (state.hoveredHit == chips[c].id);
                const D2D1_COLOR_F bg = chips[c].selected
                    ? kIosRed
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, hov ? 0.15f : 0.09f);
                dc->FillRoundedRectangle(D2D1::RoundedRect(cRc, 6.5f, 6.5f), renderer.Brush(bg).Get());
                if (chipFmt) {
                    chipFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    chipFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    dc->DrawTextW(
                        chips[c].label, static_cast<UINT32>(wcslen(chips[c].label)), chipFmt, cRc,
                        renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, chips[c].selected ? 1.0f : 0.88f)).Get(),
                        D2D1_DRAW_TEXT_OPTIONS_CLIP
                    );
                    chipFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    chipFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                }
                if (allowHits) {
                    outHits.push_back(HitTarget{ chips[c].id, cRc, false, inspectedIdx });
                }
            }

            // Day Stepper: ‹ M月d日 周X ›
            const D2D1_RECT_F stepRc = D2D1::RectF(inL, cardT + 53.0f, inR, cardT + 77.0f);
            const float stepCy = 0.5f * (stepRc.top + stepRc.bottom);
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(stepRc, 7.0f, 7.0f),
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.07f)).Get()
            );
            const D2D1_RECT_F prevRc = D2D1::RectF(stepRc.left, stepRc.top, stepRc.left + 22.0f, stepRc.bottom);
            const D2D1_RECT_F nextRc = D2D1::RectF(stepRc.right - 22.0f, stepRc.top, stepRc.right, stepRc.bottom);
            const bool prevHov = (state.hoveredHit == HitId::ReminderDatePrev);
            const bool nextHov = (state.hoveredHit == HitId::ReminderDateNext);
            DrawChevron(dc, roundCap, 0.5f * (prevRc.left + prevRc.right), stepCy, -1,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, prevHov ? 0.98f : 0.62f)).Get());
            DrawChevron(dc, roundCap, 0.5f * (nextRc.left + nextRc.right), stepCy, 1,
                renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, nextHov ? 0.98f : 0.62f)).Get());

            const std::wstring stepLabel = inspectedItem->dueDate.empty()
                ? L"未设日期"
                : ReminderService::FormatFriendlyDateLabel(inspectedItem->dueDate);
            if (IDWriteTextFormat* stFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_MEDIUM, 10.6f)) {
                stFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                stFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                dc->DrawTextW(
                    stepLabel.c_str(), static_cast<UINT32>(stepLabel.size()), stFmt,
                    D2D1::RectF(prevRc.right, stepRc.top, nextRc.left, stepRc.bottom),
                    renderer.Brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, inspectedItem->dueDate.empty() ? 0.45f : 0.94f)).Get(),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
                stFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                stFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
            if (allowHits) {
                outHits.push_back(HitTarget{ HitId::ReminderDatePrev, prevRc, false, inspectedIdx });
                outHits.push_back(HitTarget{ HitId::ReminderDateNext, nextRc, false, inspectedIdx });
            }

            // Destructive Delete Pill
            const D2D1_RECT_F delRc = D2D1::RectF(inL, cardT + 83.0f, inR, cardT + 105.0f);
            const bool delHov = (state.hoveredHit == HitId::ReminderDelete);
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(delRc, 7.0f, 7.0f),
                renderer.Brush(D2D1::ColorF(kIosRed.r, kIosRed.g, kIosRed.b, delHov ? 0.28f : 0.16f)).Get()
            );
            if (IDWriteTextFormat* delFmt = renderer.GetWidgetTextFormat(fonts.textFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.2f)) {
                delFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                delFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                dc->DrawTextW(
                    L"删除提醒", 4, delFmt, delRc,
                    renderer.Brush(kIosRed).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP
                );
                delFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                delFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
            if (allowHits) {
                outHits.push_back(HitTarget{ HitId::ReminderDelete, delRc, false, inspectedIdx });
            }

            dc->PopLayer();
            dc->SetTransform(savedCard);
        }
    }
}

} // namespace yland
