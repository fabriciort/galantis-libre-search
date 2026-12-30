// The glass and the outline that the panels, the preferences and the window of
// permission ask the compositor for.
#pragma once

#include <base/json.h>
#include <ui/path.h>
#include <ui/window.h>


#include "core/config.h"

namespace elegant {

// Build a rounded-rectangle path matching cutefish-compositor's exact corner
// geometry: cubic superellipse (cornerExtent = clamp(r*1.5, 0, half),
// (x/rx)^3 + (y/ry)^3 = 1) when continuous is true, circular arcs otherwise.
cutefish::ui::Path roundedRectPath(const cutefish::ui::RectF& rect, double radius, bool continuous);

// Read [Dock] GlassTint from Cutefish shell.conf (0 = clear, 0.5 = default, 1 = tinted).
double readDockGlassTint();

// What the person chose for the glass, from 0 to 100.
struct GlassSettings {
    int blur = search_core::SearchConfig::kDefaultBlurStrength;
    int tint = search_core::SearchConfig::kDefaultGlassTint;
    bool followDock = false;

    // Takes the values present in config.json or in a message of the resident.
    void update(const cutefish::base::json::Value& message);
    // The chosen tint, or the one of the dock, from 0 to 1.
    double tintAmount() const;
};

// Read them from config.json with stat cache.
GlassSettings readGlassSettings();

// Build the compositor glass material matching Cutefish Dock's glass
// and GlassTint ramp (cutefish-compositor src/shell/dock/dock_window.cpp).
// With dockScale, tint is the setting of the dock. Without it, tint goes from the
// most transparent glass of the dock (0) to a solid color (1).
// blurStrength maps 0 -> 0.76, 50 -> blend(16, 18, 24), 100 -> blend(28, 32, 40).
cutefish::ui::GlassMaterial buildGlassMaterial(bool darkMode, double tint, bool dockScale,
                                               int blurStrength, double rim = 1.0);

// Where a tint of the dock falls between clear (0), default (0.5) and tinted (1),
// and the value there. The same curve as the compositor.
double dockGlassAmount(double tint);
double dockGlassBlend(double amount, double clearValue, double defaultValue, double tintedValue);

} // namespace elegant
