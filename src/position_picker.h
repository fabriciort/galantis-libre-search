// A small screen where the person puts the search: with the pointer or the
// arrow keys, on the points of the grid or anywhere.
#pragma once

#include "placement.h"
#include "search_preview.h"

namespace preferences {

class PositionPicker : public View {
public:
    // The person left the bar there.
    std::function<void(placement::Spot)> onPlaced;

    // `screen` and the part of it without the panel and the dock.
    PositionPicker(RectF screen, RectF work) : m_screen(screen), m_work(work) {}

    double heightForWidth(double width) const override { return std::ceil(picture(width).height) + 2 * kMargin; }
    SizeF sizeHint() const override { return {0, heightForWidth(560)}; }
    bool acceptsPointer() const override { return true; }
    bool acceptsFocus() const override { return true; }

    // The first time at once, and gliding after that.
    void show(placement::Spot spot, bool grid, bool modern, bool dark)
    {
        if (dark != m_dark)
            m_desktop = {};
        m_modern = modern;
        m_dark = dark;
        m_grid = grid;
        m_spot = grid ? snapped(spot) : spot;
        if (!std::exchange(m_shown, true)) {
            m_x = motion::Spring(m_spot.x);
            m_y = motion::Spring(m_spot.y);
            m_marks = motion::Spring(grid ? 1 : 0);
        }
        glide({19, .86});
    }
    placement::Spot spot() const { return m_spot; }
    // Of the bar, in the view.
    RectF bar() const
    {
        const RectF at = picture(geometry().width);
        const double k = at.width / m_screen.width;
        const RectF way = placement::way(m_work, barSize());
        const PointF corner{way.x + m_x.x * way.width, way.y + m_y.x * way.height};
        const SizeF size = barSize();
        return {at.x + (corner.x - m_screen.x) * k, at.y + (corner.y - m_screen.y) * k, size.width * k, size.height * k};
    }

protected:
    void layout() override { m_desktop = {}; }
    void paint(Painter& p) override
    {
        const RectF at = picture(geometry().width);
        if (m_desktop.isNull() || m_scale != p.scale()) {
            m_scale = p.scale();
            m_desktop = imageOf(at.size(), m_scale, [this](Painter& to, const RectF& r) { paintScreen(to, r); });
        }
        const Color ink = m_dark ? Color::rgb(0xffffff) : Color::rgb(0x15171a);
        p.save();
        p.clipRoundedRect(at, kRadius);
        p.drawImage(m_desktop.skImage(), at);
        const double k = at.width / m_screen.width;
        const SizeF size = barSize();
        const RectF way = placement::way(m_work, size);
        const RectF here = bar();
        for (const double column : placement::kColumns) {
            for (const double row : placement::kRows) {
                const PointF corner = placement::point_of({column, row}, way);
                const PointF point{at.x + (corner.x + size.width / 2 - m_screen.x) * k,
                                   at.y + (corner.y + size.height / 2 - m_screen.y) * k};
                const double shown = std::clamp(m_marks.x, 0.0, 1.0) * (m_dragging ? 0.95 : 0.62);
                p.fillRoundedRect({point.x - 6, point.y - 1.25, 12, 2.5}, 1.25, Color::rgb(0x000000).withAlpha(0.18 * shown));
                p.fillRoundedRect({point.x - 5.5, point.y - 1, 11, 2}, 1, Color::rgb(0xffffff).withAlpha(shown));
            }
        }
        const double radius = here.height / 2;
        p.drawShadow(here, radius, m_dragging ? 7 : 4, Color::rgb(0x000000).withAlpha(m_dark ? 0.5 : 0.28), {0, m_dragging ? 4.0 : 2.0});
        p.fillRoundedRect(here, radius, (m_dark ? Color::rgb(0x14161c) : Color::rgb(0xffffff)).withAlpha(0.94));
        p.strokeRoundedRect(here, radius, Color::rgb(0xffffff).withAlpha(m_dark ? 0.34 : 0.95), 1);
        paintLens(p, {here.x + here.height * 0.62, here.y + here.height * 0.5}, here.height * 0.46, ink.withAlpha(0.8), 1.1);
        p.fillRoundedRect({here.x + here.height * 1.1, here.y + here.height * 0.5 - 1, here.width * 0.3, 2}, 1, ink.withAlpha(0.45));
        p.restore();
        p.strokeRoundedRect(at, kRadius, uiInk().withAlpha(0.14), 1);
        if (m_keyboard)
            p.strokeRoundedRect({at.x - 3, at.y - 3, at.width + 6, at.height + 6}, kRadius + 3,
                                Theme::current().highlight, 2);
    }
    void pointerPress(const PointerEvent& e) override
    {
        const RectF at = picture(geometry().width);
        if (e.button != MouseButton::Left || !isEnabled() || !at.contains(e.position))
            return;
        // Held where it was taken. Elsewhere on the screen, by its middle.
        const RectF here = bar();
        const RectF near{here.x - 4, here.y - 5, here.width + 8, here.height + 10};
        m_hold = near.contains(e.position) ? e.position - here.topLeft() : PointF{here.width / 2, here.height / 2};
        m_dragging = true;
        follow(e.position);
    }
    void pointerMove(const PointerEvent& e) override
    {
        if (m_dragging)
            follow(e.position);
    }
    void pointerRelease(const PointerEvent&) override
    {
        if (!std::exchange(m_dragging, false))
            return;
        place(m_grid ? snapped(m_spot) : m_spot, {21, .74});
    }
    bool keyPress(const KeyEvent& e) override
    {
        const int right = (e.key == key::Right) - (e.key == key::Left), down = (e.key == key::Down) - (e.key == key::Up);
        if (!isEnabled() || (e.modifiers & (ControlModifier | AltModifier | SuperModifier)) || (!right && !down))
            return false;
        const double by = e.modifiers & ShiftModifier ? 0.10 : 0.02;
        place(m_grid ? placement::step(m_spot, right, down)
                     : placement::Spot{std::clamp(m_spot.x + right * by, 0.0, 1.0), std::clamp(m_spot.y + down * by, 0.0, 1.0)},
              {24, .86});
        return true;
    }
    void focusIn(FocusReason reason) override { m_keyboard = reason == FocusReason::Keyboard; requestPaint(); }
    void focusOut() override { m_keyboard = false; requestPaint(); }

private:
    static constexpr double kMargin = 16, kRadius = 10, kWidest = 380;

    SizeF barSize() const { return placement::bar_size(m_modern, m_screen.size()); }
    RectF picture(double width) const
    {
        const double w = std::floor(std::min(width - 2 * kMargin, kWidest));
        return {std::round((width - w) / 2), kMargin, w, std::round(w * m_screen.height / m_screen.width)};
    }
    placement::Spot snapped(placement::Spot spot) const
    {
        const RectF way = placement::way(m_work, barSize());
        return placement::nearest(placement::point_of(spot, way), way);
    }
    void follow(PointF pointer)
    {
        const RectF at = picture(geometry().width);
        const double k = m_screen.width / at.width;
        const PointF corner = (pointer - m_hold - at.topLeft()) * k + m_screen.topLeft();
        const RectF way = placement::way(m_work, barSize());
        m_spot = placement::spot_of(corner, way);
        // The magnet, as on the screen.
        placement::Spot to = m_spot;
        if (m_grid) {
            const placement::Spot point = snapped(m_spot);
            const PointF off = placement::point_of(point, way) - placement::point_of(m_spot, way);
            const double pull = placement::pull(std::hypot(off.x, off.y), barSize().height * 1.5);
            to = {m_spot.x + (point.x - m_spot.x) * pull, m_spot.y + (point.y - m_spot.y) * pull};
        }
        m_x.aim(to.x, {60, 1});
        m_y.aim(to.y, {60, 1});
        start();
    }
    void place(placement::Spot spot, motion::Tuning tuning)
    {
        m_spot = spot;
        glide(tuning);
        if (onPlaced)
            onPlaced(spot);
    }
    void glide(motion::Tuning tuning)
    {
        if (!m_dragging) {
            m_x.aim(m_spot.x, tuning);
            m_y.aim(m_spot.y, tuning);
        }
        m_marks.aim(m_grid ? 1 : 0, {16, 1});
        start();
    }
    void start()
    {
        if (!m_frames && window()) {
            m_frames = std::make_unique<motion::FrameLoop>(window());
            m_frames->advance = [this](double dt) {
                bool moving = m_x.step(dt, .0005);
                moving |= m_y.step(dt, .0005);
                moving |= m_marks.step(dt, .004);
                requestPaint();
                return moving;
            };
        }
        if (m_frames)
            m_frames->start();
        requestPaint();
    }
    // The wallpaper, the panel at the top and the dock.
    void paintScreen(Painter& p, const RectF& r)
    {
        paintWallpaper(p, r, m_dark);
        const double k = r.width / m_screen.width;
        const double top = (m_work.y - m_screen.y) * k, bottom = (m_screen.bottom() - m_work.bottom()) * k;
        const Color glass = (m_dark ? Color::rgb(0x14161c) : Color::rgb(0xffffff)).withAlpha(0.55);
        const Color ink = m_dark ? Color::rgb(0xffffff) : Color::rgb(0x15171a);
        if (top >= 1) {
            p.fillRect({r.x, r.y, r.width, top}, glass);
            p.fillRoundedRect({r.x + 6, r.y + top * 0.5 - 1, 16, 2}, 1, ink.withAlpha(0.7));
            p.fillRoundedRect({r.right() - 26, r.y + top * 0.5 - 1, 20, 2}, 1, ink.withAlpha(0.7));
        }
        if (bottom >= 8) {
            const double tile = std::min(bottom - 6, 13.0), gap = 3;
            const double width = 6 * tile + 5 * gap + 8;
            const RectF dock{r.x + (r.width - width) / 2, r.bottom() - tile - 9, width, tile + 6};
            p.fillRoundedRect(dock, 5, glass);
            for (size_t i = 0; i < kTiles.size(); ++i)
                paintTile(p, {dock.x + 4 + static_cast<double>(i) * (tile + gap), dock.y + 3, tile, tile}, i);
        }
    }

    const RectF m_screen, m_work;
    placement::Spot m_spot;
    motion::Spring m_x, m_y, m_marks;
    PointF m_hold;
    bool m_grid = true, m_modern = false, m_dark = true;
    bool m_shown = false, m_dragging = false, m_keyboard = false;
    RasterImage m_desktop;
    double m_scale = 0;
    std::unique_ptr<motion::FrameLoop> m_frames;
};

} // namespace preferences
