#pragma once

#include <d2d1_1.h>
#include <wrl/client.h>

namespace yland {

struct NotchGeometryParams {
    float centerX = 0.0f;
    float width = 200.0f;
    float height = 32.0f;
    float topExtraHalfW = 0.0f; // 0 = vertical walls (90 deg), >0 = shallow slanted G2 liquid droplet walls
    float bottomRadius = 13.0f;
    float earRadius = 8.0f;
    float crestMix = 0.0f;      // 0.0 = standard notch, 1.0 = docked liquid G2 droplet (controls ambient halo)
};

Microsoft::WRL::ComPtr<ID2D1PathGeometry> CreateNotchGeometry(
    ID2D1Factory1* factory,
    const NotchGeometryParams& params
);

D2D1_RECT_F GetNotchBounds(const NotchGeometryParams& params);

void DrawNotchBackground(
    ID2D1DeviceContext* dc,
    ID2D1PathGeometry* geometry,
    const NotchGeometryParams& params,
    D2D1_COLOR_F accentColor,
    float glowAlpha,
    float surfaceAlpha = 1.0f,
    ID2D1SolidColorBrush* reusableBlackBrush = nullptr
);

} // namespace yland
