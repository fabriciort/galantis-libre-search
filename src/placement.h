// Where the bar of the search goes on the screen: the points of the grid, how
// they attract it, and the room for what opens under it. Only the numbers;
// placer.h moves the window.
#pragma once

#include <ui/geometry.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace placement {

using cutefish::ui::PointF;
using cutefish::ui::RectF;
using cutefish::ui::SizeF;

// A place that is the same on every screen: 0 is the left or the top of the
// way that the bar can go, and 1 the right or the bottom.
struct Spot {
    double x = 0.5;
    double y = 0.275;
    bool operator==(const Spot&) const = default;
};

inline constexpr std::array<double, 5> kColumns{0, 0.25, 0.5, 0.75, 1};
// The second one is where the search opens at first.
inline constexpr std::array<double, 5> kRows{0, Spot{}.y, 0.5, 1 - Spot{}.y, 1};
inline constexpr double kMargin = 12;

// The bar of the Elegant style is a part of the screen, and the one of the
// Modern style is always the same.
inline double elegant_scale(SizeF screen) { return std::min(screen.width * 210 / 990 / 384, screen.height * .86 / 467); }
inline constexpr SizeF kModernBar{640, 56};
inline SizeF bar_size(bool modern, SizeF screen)
{
    const double scale = elegant_scale(screen);
    return modern ? kModernBar : SizeF{384 * scale, 64 * scale};
}

// Where the top left of a bar of that size can be, in the part of the screen
// without the panel and the dock.
inline RectF way(const RectF& area, SizeF bar)
{
    const double w = std::max(0.0, area.width - bar.width - 2 * kMargin);
    const double h = std::max(0.0, area.height - bar.height - 2 * kMargin);
    return {area.x + (area.width - bar.width - w) / 2, area.y + (area.height - bar.height - h) / 2, w, h};
}

inline PointF point_of(Spot spot, const RectF& way)
{
    return {std::round(way.x + std::clamp(spot.x, 0.0, 1.0) * way.width),
            std::round(way.y + std::clamp(spot.y, 0.0, 1.0) * way.height)};
}

inline Spot spot_of(PointF point, const RectF& way)
{
    const auto part = [](double at, double from, double length) {
        return length > 0 ? std::clamp((at - from) / length, 0.0, 1.0) : 0.5;
    };
    return {part(point.x, way.x, way.width), part(point.y, way.y, way.height)};
}

// The point of the grid that is closest on the screen.
inline Spot nearest(PointF point, const RectF& way)
{
    const auto closest = [](const std::array<double, 5>& lines, double at, double from, double length) {
        return *std::ranges::min_element(lines, {}, [&](double line) { return std::abs(from + line * length - at); });
    };
    return {closest(kColumns, point.x, way.x, way.width), closest(kRows, point.y, way.y, way.height)};
}

// The next point of the grid in a direction, for the arrow keys.
inline Spot step(Spot spot, int right, int down)
{
    const auto next = [](const std::array<double, 5>& lines, double at, int by) {
        const auto line = std::ranges::min_element(lines, {}, [&](double value) { return std::abs(value - at); }) - lines.begin();
        return lines[static_cast<size_t>(std::clamp(static_cast<int>(line) + by, 0, static_cast<int>(lines.size()) - 1))];
    };
    return {next(kColumns, spot.x, right), next(kRows, spot.y, down)};
}

// How much of the way to a point of the grid the magnet takes the bar: nothing
// from `reach` on, and all of it at the point, without a step in between.
inline double pull(double distance, double reach)
{
    const double t = std::clamp(1 - distance / std::max(1.0, reach), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

// How far to move so that `whole`, which is on the screen, fits in `area`. The
// top and the left are what stays when it is larger.
inline PointF room(const RectF& whole, const RectF& area)
{
    const auto shift = [](double from, double length, double start, double space) {
        if (from + length > start + space)
            return std::max(start - from, start + space - from - length);
        return std::max(0.0, start - from);
    };
    return {std::round(shift(whole.x, whole.width, area.x, area.width)),
            std::round(shift(whole.y, whole.height, area.y, area.height))};
}

} // namespace placement
