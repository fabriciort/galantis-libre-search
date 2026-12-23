// The symbol of Applications: four rounded squares, drawn as an outline like
// the other modes. Shared by both styles and by the preview in the preferences.
#pragma once

#include <ui/painter.h>

// In a box of 24 units whose corner is at the origin.
inline cutefish::ui::Path appsGlyph(double scale)
{
    constexpr double kSide = 6.5;
    constexpr double kRadius = 1.9;
    cutefish::ui::Path glyph;
    for (const double y : {4.1, 13.4}) {
        for (const double x : {4.1, 13.4})
            glyph.addRoundedRect({x * scale, y * scale, kSide * scale, kSide * scale}, kRadius * scale,
                                 kRadius * scale);
    }
    return glyph;
}
