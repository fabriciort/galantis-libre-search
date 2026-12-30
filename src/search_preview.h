// The search at work, in the Appearance section: a small desktop where it opens,
// finds and starts an application, and the pictures that choose a style and a
// theme. Everything is shapes, without texts, and nothing of the user is read.
#pragma once

#include "apps_glyph.h"
#include "glass.h"
#include "settings_view.h"
#include "transition.h"

#include <ui/bitmap.h>
#include <ui/raster_image.h>
#include <ui/window.h>

#include <cstdint>
#include <cstring>
#include <memory>

namespace preferences {

// What the choices of the page change in the drawing.
struct SearchLook {
    bool modern = false;
    bool dark = true;
    double blur = 0; // of the glass, 0 to 1
    double tint = 0; // the same, or the one of the dock
    bool dockTint = false;

    bool operator==(const SearchLook&) const = default;

    // Of the glass, whose own value is `base` with the tint of the dock.
    double glassAlpha(double base) const
    {
        if (!dockTint)
            return std::clamp(std::lerp(base - 0.22, 1.0, tint), 0.0, 1.0);
        return std::clamp(base + elegant::dockGlassBlend(elegant::dockGlassAmount(tint), -0.06, 0.04, 0.14), 0.0, 1.0);
    }
    Color ink() const { return dark ? Color::rgb(0xffffff) : Color::rgb(0x15171a); }
    Color glass(double base) const
    {
        return (dark ? Color::rgb(0x14161c) : Color::rgb(0xffffff)).withAlpha(glassAlpha(base));
    }
};

// The applications that it finds, and the ones in its dock.
struct TileColors {
    uint32_t top, bottom;
};
inline constexpr std::array<TileColors, 6> kTiles = {{
    {0x37c8ff, 0x0a7bf0}, {0xffb45e, 0xf5762a}, {0x4fd8a8, 0x1a9c78},
    {0xb39cff, 0x7a5cf0}, {0xff8fa8, 0xe8456b}, {0xffd676, 0xf5ae1e},
}};
inline constexpr size_t kOpened = 2; // the one that the search opens

inline void paintTile(Painter& p, const RectF& at, size_t index, double opacity = 1.0)
{
    const Color top = Color::rgb(kTiles[index].top), bottom = Color::rgb(kTiles[index].bottom);
    p.fillRoundedRect(at, at.width * 0.27, LinearGradient::vertical(at, top.withAlpha(opacity), bottom.withAlpha(opacity)));
    // A sign of its own, so that they are not only colours.
    const Color white = Color::rgb(0xffffff).withAlpha(0.94 * opacity);
    const double s = at.width;
    const auto part = [&](double x, double y, double w, double h) { return RectF{at.x + x * s, at.y + y * s, w * s, h * s}; };
    switch (index % 3) {
    case 0:
        p.fillEllipse(part(0.28, 0.28, 0.44, 0.44), white);
        break;
    case 1:
        p.fillRoundedRect(part(0.26, 0.30, 0.48, 0.13), s * 0.06, white);
        p.fillRoundedRect(part(0.26, 0.56, 0.32, 0.13), s * 0.06, white);
        break;
    default: {
        Path play;
        play.moveTo(at.x + 0.37 * s, at.y + 0.28 * s);
        play.lineTo(at.x + 0.72 * s, at.y + 0.50 * s);
        play.lineTo(at.x + 0.37 * s, at.y + 0.72 * s);
        play.close();
        p.fillPath(play, white);
    }
    }
}

inline void paintWallpaper(Painter& p, const RectF& r, bool dark)
{
    const auto at = [&](double x, double y) { return PointF{r.x + x * r.width, r.y + y * r.height}; };
    const auto mix = [&](uint32_t inDark, uint32_t inLight, double alpha) {
        return Color::rgb(dark ? inDark : inLight).withAlpha(alpha);
    };
    p.fillRect(r, mix(0x0b1230, 0xbfe0fb, 1));
    const auto wave = [&](std::array<PointF, 4> line, Color top, Color bottom) {
        Path path;
        path.moveTo(line[0].x, line[0].y);
        path.cubicTo(line[1].x, line[1].y, line[2].x, line[2].y, line[3].x, line[3].y);
        path.lineTo(r.right(), r.bottom());
        path.lineTo(r.x, r.bottom());
        path.close();
        p.fillPath(path, LinearGradient::vertical(r, top, bottom));
        Path edge;
        edge.moveTo(line[0].x, line[0].y);
        edge.cubicTo(line[1].x, line[1].y, line[2].x, line[2].y, line[3].x, line[3].y);
        p.strokePath(edge, Color::rgb(0xffffff).withAlpha(dark ? 0.16 : 0.55), std::max(0.6, r.height * 0.005));
    };
    wave({at(0, 0.44), at(0.26, -0.22), at(0.58, 0.72), at(1, 0.02)}, mix(0x2f55d8, 0x7fbcf8, 1), mix(0x1a2f8f, 0x5a9bf0, 1));
    wave({at(0, 0.76), at(0.30, 0.12), at(0.62, 1.04), at(1, 0.34)}, mix(0x1a86c8, 0x4aa2f5, 1), mix(0x123a86, 0x2a72e0, 1));
    wave({at(0, 1.02), at(0.36, 0.48), at(0.70, 1.22), at(1, 0.66)}, mix(0x1ca79c, 0x59d0d8, 1), mix(0x0d4b70, 0x2c86dc, 1));
}

// A lens, as tall as `size`.
inline void paintLens(Painter& p, PointF center, double size, Color color, double width)
{
    Path lens;
    const double r = size * 0.34;
    lens.addEllipse({center.x - size * 0.44, center.y - size * 0.44, 2 * r, 2 * r});
    lens.moveTo(center.x + size * 0.15, center.y + size * 0.15);
    lens.lineTo(center.x + size * 0.42, center.y + size * 0.42);
    p.strokePath(lens, color, width);
}

// ------------------------------------------------------------------ images

// What does not move is drawn once, and only its image after that.
class Drawing : public View {
public:
    explicit Drawing(std::function<void(Painter&, const RectF&)> draw) : m_draw(std::move(draw)) {}

protected:
    void paint(Painter& p) override { m_draw(p, localRect()); }

private:
    std::function<void(Painter&, const RectF&)> m_draw;
};

// Averages each pixel with the ones up to `reach` away, in both directions,
// three times: close to a gaussian blur. The edges repeat.
inline void softenPixels(std::vector<uint32_t>& pixels, int width, int height, int reach)
{
    if (reach < 1 || width < 1 || height < 1)
        return;
    std::vector<uint32_t> line(static_cast<size_t>(std::max(width, height)));
    const auto pass = [&](size_t start, size_t step, int count) {
        for (int i = 0; i < count; ++i)
            line[static_cast<size_t>(i)] = pixels[start + static_cast<size_t>(i) * step];
        const auto at = [&](int i) { return line[static_cast<size_t>(std::clamp(i, 0, count - 1))]; };
        std::array<uint32_t, 4> sum{};
        const auto take = [&](uint32_t pixel, uint32_t sign) {
            for (size_t c = 0; c < 4; ++c)
                sum[c] += sign * ((pixel >> (8 * c)) & 0xff);
        };
        for (int i = -reach; i <= reach; ++i)
            take(at(i), 1);
        const uint32_t size = static_cast<uint32_t>(2 * reach + 1);
        for (int i = 0; i < count; ++i) {
            uint32_t pixel = 0;
            for (size_t c = 0; c < 4; ++c)
                pixel |= ((sum[c] + size / 2) / size) << (8 * c);
            pixels[start + static_cast<size_t>(i) * step] = pixel;
            take(at(i + reach + 1), 1);
            take(at(i - reach), ~0u); // minus one
        }
    };
    for (int round = 0; round < 3; ++round) {
        for (int y = 0; y < height; ++y)
            pass(static_cast<size_t>(y) * static_cast<size_t>(width), 1, width);
        for (int x = 0; x < width; ++x)
            pass(static_cast<size_t>(x), static_cast<size_t>(width), height);
    }
}

// `blur` is the deviation in logical pixels; a blurred image needs less detail.
inline RasterImage imageOf(SizeF size, double scale, std::function<void(Painter&, const RectF&)> draw, double blur = 0)
{
    Drawing drawing(std::move(draw));
    drawing.setGeometry({0, 0, size.width, size.height});
    const double detail = blur > 0 ? std::clamp(3.0 / blur, 0.25, scale) : scale;
    const Bitmap bitmap = drawing.grab(detail).converted(Bitmap::Format::Argb32Premultiplied);
    if (bitmap.isNull())
        return {};
    const int width = bitmap.width(), height = bitmap.height();
    std::vector<uint32_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height));
    for (int y = 0; y < height; ++y)
        std::memcpy(pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(width), bitmap.constScanLine(y),
                    static_cast<size_t>(width) * 4);
    // Three averages of 2r + 1 pixels have the deviation sqrt(r(r + 1)).
    const double deviation = blur * detail;
    softenPixels(pixels, width, height, static_cast<int>(std::lround(std::sqrt(deviation * deviation + 0.25) - 0.5)));
    return RasterImage(width, height, std::move(pixels), true);
}

// ---------------------------------------------------------------- pictures

// The search in a picture of some 90 pixels.
inline void paintSmallSearch(Painter& p, const RectF& r, const SearchLook& look)
{
    paintWallpaper(p, r, look.dark);
    const Color ink = look.ink();
    const Color fill = (look.dark ? Color::rgb(0x14161c) : Color::rgb(0xffffff)).withAlpha(0.86);
    const Color rim = Color::rgb(0xffffff).withAlpha(look.dark ? 0.22 : 0.9);
    const auto glass = [&](const RectF& at, double radius) {
        p.drawShadow(at, radius, 2.5, Color::rgb(0x000000).withAlpha(look.dark ? 0.36 : 0.18), {0, 1});
        p.fillRoundedRect(at, radius, fill);
        p.strokeRoundedRect(at, radius, rim, 1);
    };
    const double h = 13, left = r.x + 13, w = r.width - 26;
    if (look.modern) {
        const double y = std::round(r.y + (r.height - h) * 0.5), gap = 3;
        const double pill = w - 2 * (h + gap);
        glass({left, y, pill, h}, h * 0.5);
        paintLens(p, {left + 7.5, y + h * 0.5}, 6, ink.withAlpha(0.8), 1.1);
        p.fillRoundedRect({left + 14, y + 5, pill - 22, 3}, 1.5, ink.withAlpha(0.42));
        for (int i = 0; i < 2; ++i) {
            const RectF button{left + pill + gap + i * (h + gap), y, h, h};
            glass(button, h * 0.5);
            p.fillRoundedRect({button.x + 4, button.y + 4, 5, 5}, 1.6, ink.withAlpha(0.62));
        }
        return;
    }
    const double y = r.y + 7;
    glass({left, y, w, h}, h * 0.5);
    paintLens(p, {left + 7.5, y + h * 0.5}, 6, ink.withAlpha(0.8), 1.1);
    p.fillRoundedRect({left + 14, y + 5, w * 0.36, 3}, 1.5, ink.withAlpha(0.8));
    const RectF card{left, y + h + 3, w, r.bottom() - y - h - 10};
    glass(card, 6);
    for (int i = 0; i < 2; ++i) {
        const double row = card.y + 4 + i * 11;
        if (i == 0)
            p.fillRoundedRect({card.x + 3, row - 1, card.width - 6, 10}, 3, ink.withAlpha(look.dark ? 0.20 : 0.12));
        paintTile(p, {card.x + 5.5, row + 0.5, 7, 7}, static_cast<size_t>(i == 0 ? 5 : 2));
        p.fillRoundedRect({card.x + 16, row + 2.5, card.width * (i == 0 ? 0.42 : 0.54), 3}, 1.5, ink.withAlpha(i == 0 ? 0.92 : 0.5));
    }
}

// Pictures with a name under each, one of them chosen: as a segmented control,
// with the arrow keys too.
class PictureChoice : public View {
public:
    // Draws the picture `index` in the rect; its corners are cut afterwards.
    using Draw = std::function<void(Painter& p, const RectF& at, int index)>;
    std::function<void(int index)> onCurrentChanged; // after the user picked one

    PictureChoice(std::vector<std::string> names, Draw draw) : m_draw(std::move(draw))
    {
        for (const std::string& name : names) {
            auto* label = addText(*this, name, 11.6, 450, followingMode(uiMuted));
            label->setTextAlignment(Label::TextAlignment::Center);
            m_labels.push_back(label);
        }
        setCurrentIndex(0);
    }
    int currentIndex() const { return m_current; }
    // What the pictures show changed.
    void redraw()
    {
        m_images.clear();
        requestPaint();
    }
    // Does not call onCurrentChanged. The second parameter is the one of a SegmentedControl.
    void setCurrentIndex(int index, bool = false)
    {
        m_current = index;
        for (size_t i = 0; i < m_labels.size(); ++i) {
            const bool chosen = static_cast<int>(i) == index;
            m_labels[i]->setWeight(chosen ? 600 : 450);
            m_labels[i]->setColor(chosen ? followingInk(0.95) : followingMode(uiMuted));
        }
        requestPaint();
    }
    SizeF sizeHint() const override
    {
        const double n = static_cast<double>(m_labels.size());
        return {n * (kWidth + 2 * kRing) + (n - 1) * kGap, kHeight + 2 * kRing + 21};
    }
    bool acceptsPointer() const override { return true; }
    bool acceptsFocus() const override { return true; }

protected:
    void layout() override
    {
        for (size_t i = 0; i < m_labels.size(); ++i) {
            const RectF at = picture(static_cast<int>(i));
            m_labels[i]->setGeometry({at.x - 8, at.bottom() + kRing + 4, at.width + 16, 17});
        }
    }
    void paint(Painter& p) override
    {
        if (m_images.empty() || m_scale != p.scale() || m_dark != isDarkUi()) {
            m_scale = p.scale();
            m_dark = isDarkUi();
            m_images.clear();
            for (int i = 0; i < static_cast<int>(m_labels.size()); ++i)
                m_images.push_back(imageOf({kWidth, kHeight}, m_scale,
                                           [&](Painter& to, const RectF& at) { m_draw(to, at, i); }));
        }
        for (int i = 0; i < static_cast<int>(m_labels.size()); ++i) {
            const RectF at = picture(i);
            p.save();
            p.clipRoundedRect(at, kRadius);
            p.drawImage(m_images[static_cast<size_t>(i)].skImage(), at);
            if (i == m_pressed)
                p.fillRect(at, Color::rgb(0x000000).withAlpha(0.16));
            p.restore();
            if (i == m_current) {
                const RectF ring{at.x - kRing, at.y - kRing, at.width + 2 * kRing, at.height + 2 * kRing};
                p.strokeRoundedRect(ring, kRadius + kRing, Theme::current().highlight,
                                    static_cast<int>(std::round(2.5 * p.scale())));
                if (m_keyboard)
                    p.strokeRoundedRect({ring.x - 3, ring.y - 3, ring.width + 6, ring.height + 6}, kRadius + kRing + 3,
                                        Theme::current().highlight.withAlpha(0.4),
                                        static_cast<int>(std::round(2 * p.scale())));
            } else {
                p.strokeRoundedRect(at, kRadius, uiInk().withAlpha(i == m_hovered ? 0.34 : 0.14), 1);
            }
        }
    }
    RectF visualRect() const override { return {-3, -3, geometry().width + 6, geometry().height + 6}; }
    void pointerPress(const PointerEvent& e) override
    {
        if (e.button != MouseButton::Left || !isEnabled())
            return;
        m_pressed = indexAt(e.position);
        requestPaint();
    }
    void pointerRelease(const PointerEvent& e) override
    {
        const int pressed = std::exchange(m_pressed, -1);
        requestPaint();
        if (pressed >= 0 && pressed == indexAt(e.position))
            pick(pressed);
    }
    void pointerMove(const PointerEvent& e) override { hover(indexAt(e.position)); }
    void pointerLeave() override { hover(-1); }
    bool keyPress(const KeyEvent& e) override
    {
        if (!isEnabled() || (e.modifiers & (ControlModifier | AltModifier | SuperModifier))
            || (e.key != key::Left && e.key != key::Right))
            return false;
        pick(std::clamp(m_current + (e.key == key::Left ? -1 : 1), 0, static_cast<int>(m_labels.size()) - 1));
        return true;
    }
    void focusIn(FocusReason reason) override { m_keyboard = reason == FocusReason::Keyboard; requestPaint(); }
    void focusOut() override { m_keyboard = false; requestPaint(); }

private:
    static constexpr double kWidth = 88, kHeight = 56, kGap = 8, kRing = 3.5, kRadius = 8;

    RectF picture(int index) const { return {kRing + index * (kWidth + 2 * kRing + kGap), kRing, kWidth, kHeight}; }
    int indexAt(PointF point) const
    {
        for (int i = 0; i < static_cast<int>(m_labels.size()); ++i) {
            const RectF at = picture(i);
            if (RectF{at.x - kRing, 0, at.width + 2 * kRing, geometry().height}.contains(point))
                return i;
        }
        return -1;
    }
    void hover(int index)
    {
        if (std::exchange(m_hovered, index) != index)
            requestPaint();
    }
    void pick(int index)
    {
        if (index == m_current)
            return;
        setCurrentIndex(index);
        if (onCurrentChanged) {
            const auto run = onCurrentChanged; // it may remove this view
            run(index);
        }
    }

    Draw m_draw;
    std::vector<Label*> m_labels;
    std::vector<RasterImage> m_images;
    double m_scale = 0; // of the images, and the mode they were made in
    bool m_dark = false;
    int m_current = 0;
    int m_hovered = -1;
    int m_pressed = -1;
    bool m_keyboard = false;
};

// ----------------------------------------------------------------- the scene

// One moment of the scene. Each value goes from 0 to 1, except where it says.
struct ScenePose {
    double pill = 1;   // the search is on the screen
    double typed = 1;  // of its text
    double found = 1;  // the symbol of the best result, in the pill
    double card = 1;   // open; passes 1 a little, as a spring
    double rows = 1;   // the results came in
    double select = 0; // the row, from 0 to kOpened
    double press = 0;  // Enter
    double app = 0;    // the window of the application
    double bounce = 0; // of its symbol in the dock
    double running = 0;

    bool operator==(const ScenePose&) const = default;

    static ScenePose between(const ScenePose& a, const ScenePose& b, double t)
    {
        const auto mix = [t](double x, double y) { return std::lerp(x, y, t); };
        return {mix(a.pill, b.pill), mix(a.typed, b.typed), mix(a.found, b.found), mix(a.card, b.card),
                mix(a.rows, b.rows), mix(a.select, b.select), mix(a.press, b.press), mix(a.app, b.app),
                mix(a.bounce, b.bounce), mix(a.running, b.running)};
    }
};

// The story: typing until the results are there, then choosing and opening one.
// Each part ends where the other begins, and Opening ends as the scene rests.
namespace scene {

inline constexpr double kOpening = 2.4; // seconds
inline constexpr double kUsing = 5.6;

inline double ease(double t, double start, double length)
{
    const double x = std::clamp((t - start) / length, 0.0, 1.0);
    return 1 - (1 - x) * (1 - x) * (1 - x);
}
inline double spring(double t, double start, motion::Tuning tuning)
{
    if (t <= start)
        return 0;
    motion::Spring one;
    one.aim(1, tuning);
    one.step(t - start, 0.0005);
    return one.x;
}

inline ScenePose opening(double t)
{
    ScenePose pose;
    pose.pill = ease(t, 0.0, 0.26);
    pose.typed = 0;
    constexpr int kLetters = 6;
    for (int i = 0; i < kLetters; ++i)
        pose.typed += ease(t, 0.55 + i * 0.13 + (i % 2) * 0.03, 0.09) / kLetters;
    pose.found = spring(t, 1.12, {22, .72});
    pose.card = spring(t, 0.84, {23.5, .74});
    pose.rows = std::clamp((t - 0.92) / 0.55, 0.0, 1.0);
    return pose;
}

inline ScenePose use(double t)
{
    ScenePose pose;
    pose.select = spring(t, 0.7, {24, .86}) + spring(t, 1.25, {24, .86});
    pose.press = ease(t, 1.95, 0.10) - ease(t, 2.07, 0.16);
    const double gone = ease(t, 2.16, 0.20);
    pose.pill = 1 - gone;
    pose.card = 1 - gone * 0.35;
    pose.app = spring(t, 2.22, {17, .80}) - ease(t, 4.95, 0.24);
    pose.running = ease(t, 2.3, 0.2) - ease(t, 4.95, 0.24);
    const double up = std::clamp((t - 2.22) / 0.62, 0.0, 1.0);
    pose.bounce = std::abs(std::sin(up * M_PI * 2)) * (1 - up);
    return pose;
}

} // namespace scene

// The desktop behind the search.
inline void paintDesktop(Painter& p, const RectF& r, bool dark)
{
    const double w = r.width;
    paintWallpaper(p, r, dark);
    const Color ink = dark ? Color::rgb(0xffffff) : Color::rgb(0x1a2230);
    const Color paper = dark ? Color::rgb(0x1d1f28) : Color::rgb(0xffffff);
    const Color line = ink.withAlpha(dark ? 0.16 : 0.10);

    // A window at each side: sharp edges show how much the glass blurs.
    const RectF gallery{w * 0.5 - 226, 30, 236, 126};
    p.drawShadow(gallery, 9, 7, Color::rgb(0x000000).withAlpha(dark ? 0.40 : 0.16), {0, 4});
    p.fillRoundedRect(gallery, 9, paper);
    p.fillRoundedRect({gallery.x + 1, gallery.y + 1, 58, gallery.height - 2}, 8, ink.withAlpha(0.06));
    for (int i = 0; i < 3; ++i)
        p.fillEllipse({gallery.x + 9 + i * 10.0, gallery.y + 9, 6, 6}, Color::rgb(std::array{0xff605cu, 0xffbd44u, 0x00ca4eu}[static_cast<size_t>(i)]));
    for (int i = 0; i < 4; ++i)
        p.fillRoundedRect({gallery.x + 10, gallery.y + 27 + i * 14, i % 2 ? 28.0 : 38.0, 4}, 2, ink.withAlpha(i == 1 ? 0.6 : 0.26));
    constexpr std::array<uint32_t, 6> kCovers = {0x3a8cff, 0xff9f5a, 0x8f6df5, 0x35c2a0, 0xf0608a, 0xffc653};
    for (size_t i = 0; i < kCovers.size(); ++i)
        p.fillRoundedRect({gallery.x + 70 + static_cast<double>(i % 3) * 54, gallery.y + 14 + static_cast<double>(i / 3) * 53, 46, 45},
                          6, Color::rgb(kCovers[i]).withAlpha(dark ? 0.80 : 0.72));
    p.strokeRoundedRect(gallery, 9, line, 1);

    const RectF photo{w * 0.5 + 66, 44, 168, 104};
    p.drawShadow(photo, 9, 7, Color::rgb(0x000000).withAlpha(dark ? 0.40 : 0.16), {0, 4});
    p.save();
    p.clipRoundedRect(photo, 9);
    p.fillRect(photo, dark ? Color::rgb(0x53307a) : Color::rgb(0xffd9a8));
    p.fillEllipse({photo.x + 100, photo.y + 18, 34, 34}, Color::rgb(0xffc653));
    const auto hill = [&](double x, double top, double width, Color color) {
        Path path;
        path.moveTo(photo.x + x, photo.bottom());
        path.lineTo(photo.x + x + width * 0.5, photo.y + top);
        path.lineTo(photo.x + x + width, photo.bottom());
        path.close();
        p.fillPath(path, color);
    };
    hill(-30, 30, 150, dark ? Color::rgb(0xd8527c) : Color::rgb(0xff8f6b));
    hill(60, 54, 140, dark ? Color::rgb(0x7f3f9e) : Color::rgb(0xe8606f));
    p.restore();
    p.strokeRoundedRect(photo, 9, line, 1);
}

class SearchScene : public View {
public:
    static constexpr double kHeight = 204;

    SearchScene()
    {
        setTracksHover(true);
    }

    double heightForWidth(double) const override { return kHeight; }
    SizeF sizeHint() const override { return {0, kHeight}; }

    // The first look is shown at once. After it, another style plays from the start.
    void setLook(const SearchLook& look)
    {
        const bool style = m_shown && look.modern != m_look.modern;
        if (m_shown && look == m_look)
            return;
        if (look.dark != m_look.dark)
            m_sharp = m_soft = {};
        if (look.blur != m_look.blur)
            m_soft = {};
        m_look = look;
        m_shown = true;
        if (style && m_active)
            play(1);
        requestPaint();
    }
    // Only a window in use moves; it starts by itself the first time.
    void setActive(bool active)
    {
        if (std::exchange(m_active, active) == active)
            return;
        if (!active)
            rest();
        else if (!std::exchange(m_introduced, true))
            play(2);
    }
    void skipIntroduction() { m_introduced = true; }
    // While a value is chosen, the search stays open and still.
    void rest()
    {
        if (m_part == Part::Still || m_part == Part::Settling)
            return;
        m_from = m_pose;
        enter(Part::Settling);
    }
    bool isPlaying() const { return m_part != Part::Still; }
    // A moment of the story, for the tests and the pictures: the first seconds
    // open the search, the others use it.
    void showMoment(double t)
    {
        m_part = Part::Still;
        m_pose = t < scene::kOpening ? scene::opening(t) : scene::use(t - scene::kOpening);
        requestPaint();
    }
    static constexpr double kStory = scene::kOpening + scene::kUsing;

protected:
    void layout() override { m_sharp = m_soft = {}; }
    void hoverChanged() override
    {
        if (isHovered() && m_active && m_part == Part::Still) {
            m_rounds = 1;
            enter(Part::Using);
        }
    }

private:
    enum class Part { Still, Opening, Using, Settling };
    struct Places {
        RectF pill, card;
        std::array<RectF, 4> buttons{};
        double radius = 0; // of the pill, which in the modern style is all of the panel
    };
    static constexpr double kPillTop = 22, kPillHeight = 34, kRow = 27, kButton = 34, kGap = 6;
    static constexpr double kCardHeight = 3 * kRow + 10;

    void play(int rounds)
    {
        m_rounds = rounds;
        m_pose = scene::opening(0);
        enter(Part::Opening);
        requestPaint();
    }
    void enter(Part part)
    {
        m_part = part;
        m_time = 0;
        if (part == Part::Still) {
            m_pose = {};
            return;
        }
        if (!m_frames && window()) {
            m_frames = std::make_unique<motion::FrameLoop>(window());
            m_frames->advance = [this](double dt) { return advance(dt); };
        }
        if (m_frames)
            m_frames->start();
    }
    bool advance(double dt)
    {
        // Scrolled out of the page there is nothing to see.
        const double top = mapToWindow({0, 0}).y;
        if (top + geometry().height < 40)
            m_part = Part::Still;
        const ScenePose before = m_pose;
        m_time += std::min(dt, 0.1);
        switch (m_part) {
        case Part::Opening:
            m_pose = scene::opening(m_time);
            if (m_time >= scene::kOpening) {
                if (m_rounds > 0)
                    enter(Part::Using);
                else
                    enter(Part::Still);
            }
            break;
        case Part::Using:
            m_pose = scene::use(m_time);
            if (m_time >= scene::kUsing) {
                --m_rounds;
                enter(Part::Opening);
                m_pose = scene::opening(0);
            }
            break;
        case Part::Settling:
            m_pose = ScenePose::between(m_from, {}, scene::ease(m_time, 0, 0.28));
            if (m_time >= 0.28)
                enter(Part::Still);
            break;
        case Part::Still:
            m_pose = {};
            break;
        }
        repaintSince(before);
        return m_part != Part::Still;
    }

    Places places() const
    {
        Places at;
        const double w = geometry().width;
        const double wide = std::clamp(w * 0.5, 240.0, 330.0);
        const double left = std::round((w - wide) * 0.5);
        const double rise = (1 - m_pose.pill) * -5;
        const double top = kPillTop + rise;
        const double open = std::max(0.0, m_pose.card);
        if (m_look.modern) {
            // The buttons go into the pill, which grows into the panel.
            const double joined = std::clamp(open, 0.0, 1.0);
            const double pill = wide - 4 * (kButton + kGap);
            at.pill = {left, top, std::lerp(pill, wide, std::clamp(open, 0.0, 1.03)), kPillHeight + (kCardHeight + 1) * open};
            at.radius = std::lerp(kPillHeight * 0.5, 15.0, joined);
            for (size_t i = 0; i < 4; ++i) {
                const double x = left + pill + kGap + static_cast<double>(i) * (kButton + kGap);
                at.buttons[i] = {std::lerp(x, left + wide - kButton, joined * 0.4), top, kButton, kButton};
            }
            at.card = {left, top + kPillHeight, wide, at.pill.height - kPillHeight};
        } else {
            at.pill = {left, top, wide, kPillHeight};
            at.radius = kPillHeight * 0.5;
            const double cardW = wide * std::lerp(0.67, 1.0, open);
            at.card = {left + (wide - cardW) * 0.5, top + kPillHeight + kGap, cardW, kCardHeight * open};
        }
        return at;
    }

    double buttonOpacity() const { return m_pose.pill * std::clamp(1 - m_pose.card * 2.2, 0.0, 1.0); }

    // Only what moved.
    void repaintSince(const ScenePose& before)
    {
        const auto changed = [&](std::initializer_list<double ScenePose::*> values) {
            return std::ranges::any_of(values, [&](double ScenePose::*value) { return before.*value != m_pose.*value; });
        };
        const double w = geometry().width, h = geometry().height;
        const double half = std::clamp(w * 0.5, 240.0, 330.0) * 0.5 + 24;
        const RectF middle{w * 0.5 - half, 0, 2 * half, h - 32};
        if (changed({&ScenePose::pill, &ScenePose::card, &ScenePose::app}))
            requestPaint({middle.x, 0, middle.width, h});
        else if (changed({&ScenePose::rows, &ScenePose::select, &ScenePose::press}))
            requestPaint(middle);
        else if (changed({&ScenePose::typed, &ScenePose::found}))
            requestPaint({middle.x, 0, middle.width, kPillTop + kPillHeight + 2});
        if (changed({&ScenePose::bounce, &ScenePose::running}))
            requestPaint({w * 0.5 - 90, h - 44, 180, 44});
    }

    void paintGlass(Painter& p, const RectF& at, double radius, double base) const
    {
        const double r = std::min(radius, at.height * 0.5);
        if (at.width < 3 || at.height < 3)
            return;
        for (int i = 4; i > 0; --i) { // the blurred desktop covers what is under the glass
            const double reach = i * 2.2;
            p.drawSmoothRectangle({at.x - reach, at.y - reach + 3, at.width + 2 * reach, at.height + 2 * reach}, r + reach,
                                  Color::rgb(0x000000).withAlpha(m_look.dark ? 0.075 : 0.032));
        }
        p.save();
        p.clipRoundedRect(at, r);
        p.drawImage(m_soft.skImage(), localRect());
        p.restore();
        p.fillRoundedRect(at, r, m_look.glass(base));
        p.strokeRoundedRect(at, r, Color::rgb(0x000000).withAlpha(m_look.dark ? 0.30 : 0.10), 1);
        const double line = 1 / std::max(1.0, p.scale());
        p.strokeRoundedRect({at.x + line, at.y + line, at.width - 2 * line, at.height - 2 * line}, r - line,
                            Color::rgb(0xffffff).withAlpha(m_look.dark ? 0.20 : 0.62), 1);
    }

    void paint(Painter& p) override
    {
        const RectF all = localRect();
        if (all.width < 2 || all.height < 2)
            return;
        const auto draw = [this](Painter& to, const RectF& at) { paintDesktop(to, at, m_look.dark); };
        if (m_sharp.isNull() || m_scale != p.scale()) {
            m_scale = p.scale();
            m_sharp = imageOf({all.width, all.height}, m_scale, draw);
            m_soft = {};
        }
        if (m_soft.isNull())
            m_soft = m_look.blur > 0 ? imageOf({all.width, all.height}, m_scale, draw, m_look.blur * 10) : m_sharp;
        p.save();
        p.clipRoundedRect(all, kGroupRadius);
        p.drawImage(m_sharp.skImage(), all);
        const Places at = places();
        paintDock(p);
        if (m_pose.pill > 0.01) {
            p.save();
            p.multiplyOpacity(m_pose.pill);
            paintSearch(p, at);
            p.restore();
        }
        if (m_pose.app > 0.01)
            paintApp(p);
        p.restore();
        p.strokeRoundedRect({0, 0, geometry().width, geometry().height}, kGroupRadius, uiInk().withAlpha(0.11), 1);
    }

    void paintSearch(Painter& p, const Places& at) const
    {
        const Color ink = m_look.ink();
        const Color accent = Color::rgb(m_look.dark ? 0x4a96ff : 0x2f80ed);
        if (m_look.modern && buttonOpacity() > 0.01) {
            constexpr std::array<int, 4> kSigns{{kAppsIcon, kFiles, kActionsIcon, kClipboard}};
            p.save();
            p.multiplyOpacity(buttonOpacity() / std::max(0.01, m_pose.pill));
            for (size_t i = 0; i < 4; ++i) {
                const RectF& one = at.buttons[i];
                paintGlass(p, one, kButton * 0.5, 0.42);
                drawNavIcon(p, kSigns[i], {one.x + kButton * 0.5, one.y + kButton * 0.5}, ink.withAlpha(0.84), 14);
            }
            p.restore();
        }
        paintGlass(p, at.pill, at.radius, m_look.modern ? 0.46 : 0.52);
        const double middle = at.pill.y + kPillHeight * 0.5;
        paintLens(p, {at.pill.x + 18, middle}, 12, ink.withAlpha(0.82), 1.6);

        // What is typed, the rest of the best result, and the caret between them.
        const double start = at.pill.x + 34;
        const double text = 78 * m_pose.typed;
        const double thick = 7;
        if (text > 1)
            p.fillRoundedRect({start, middle - thick * 0.5, text, thick}, std::min(text, thick) * 0.5, ink.withAlpha(0.92));
        const double found = std::clamp(m_pose.found, 0.0, 1.0);
        if (m_pose.typed < 0.01)
            p.fillRoundedRect({start + 6, middle - thick * 0.5, 62, thick}, thick * 0.5, ink.withAlpha(0.26));
        else if (!m_look.modern && found > 0.01)
            p.fillRoundedRect({start + text + 9, middle - thick * 0.5, 46 * found, thick}, thick * 0.5, ink.withAlpha(0.30 * found));
        const double caret = start + (text > 0.5 ? text + 3 : 0);
        if (!m_look.modern)
            for (const auto& [reach, alpha] : std::array<std::pair<double, double>, 3>{{{4.5, 0.07}, {3, 0.10}, {1.5, 0.18}}})
                p.drawSmoothRectangle({caret - reach, middle - 8 - reach, 1.6 + 2 * reach, 16 + 2 * reach}, 0.8 + reach,
                                      Color::rgb(0xffe2b0).withAlpha(m_look.dark ? alpha : alpha * 0.8));
        p.drawSmoothRectangle({caret, middle - 8, 1.6, 16}, 0.8, m_look.modern ? accent : ink);
        if (!m_look.modern && m_pose.found > 0.01) {
            const double size = 20 * m_pose.found;
            const auto best = static_cast<size_t>(std::clamp(std::lround(m_pose.select), 0L, static_cast<long>(kOpened)));
            paintTile(p, {at.pill.right() - 20 - size * 0.5, middle - size * 0.5, size, size}, best, found);
        }

        // The results.
        if (m_pose.card <= 0.02)
            return;
        if (!m_look.modern)
            paintGlass(p, at.card, 14, 0.40);
        p.save();
        p.clipRoundedRect(at.card, m_look.modern ? 0 : std::min(14.0, at.card.height * 0.5));
        if (m_look.modern)
            p.drawHorizontalLine(at.card.x + 12, at.card.y, at.pill.width - 24, ink.withAlpha(0.14 * std::min(1.0, m_pose.card)));
        const RectF chosen{at.card.x + 5, at.card.y + 5 + m_pose.select * kRow, at.card.width - 10, kRow};
        const double shown = rowIn(0);
        // The modern style shows the blue only after the arrow keys.
        const double blue = m_look.modern ? std::clamp(m_pose.select, 0.0, 1.0) : 0.0;
        p.fillRoundedRect(chosen, 8, ink.withAlpha(shown * (1 - blue) * ((m_look.dark ? 0.15 : 0.10) + 0.14 * m_pose.press)));
        if (blue > 0.01) {
            p.fillRoundedRect(chosen, 8, Color::rgb(0x087df6).withAlpha(shown * blue));
            p.fillRoundedRect(chosen, 8, Color::rgb(0x000000).withAlpha(0.18 * m_pose.press));
        }
        for (size_t i = 0; i < 3; ++i) {
            const double in = rowIn(i);
            if (in <= 0.01)
                continue;
            const double y = at.card.y + 5 + static_cast<double>(i) * kRow + (1 - in) * 6 + kRow * 0.5;
            const double over = blue * std::clamp(1 - std::abs(m_pose.select - static_cast<double>(i)), 0.0, 1.0);
            const Color bar = over > 0.5 ? Color::rgb(0xffffff) : ink;
            const double tile = 17 * (1 - 0.10 * m_pose.press * (i == kOpened));
            paintTile(p, {at.card.x + 21 - tile * 0.5, y - tile * 0.5, tile, tile}, i, in);
            const double width = std::array{104.0, 76.0, 92.0}[i];
            p.fillRoundedRect({at.card.x + 37, y - 3, width, 6}, 3, bar.withAlpha(0.88 * in));
            p.fillRoundedRect({at.card.right() - 42, y - 2.5, 26, 5}, 2.5, bar.withAlpha(0.30 * in));
        }
        p.restore();
    }
    // The results come in one after the other.
    double rowIn(size_t index) const { return scene::ease(m_pose.rows, 0.18 * static_cast<double>(index), 0.6); }

    void paintDock(Painter& p) const
    {
        const double w = geometry().width, h = geometry().height;
        constexpr double kTile = 15, kSpace = 6;
        const double width = 6 * kTile + 5 * kSpace + 12;
        const RectF dock{std::round((w - width) * 0.5), h - 30, width, 24};
        p.fillRoundedRect(dock, 8, (m_look.dark ? Color::rgb(0x1a1c24) : Color::rgb(0xffffff)).withAlpha(m_look.dark ? 0.62 : 0.58));
        p.strokeRoundedRect(dock, 8, Color::rgb(0xffffff).withAlpha(m_look.dark ? 0.16 : 0.60), 1);
        for (size_t i = 0; i < kTiles.size(); ++i) {
            const double x = dock.x + 6 + static_cast<double>(i) * (kTile + kSpace);
            const double up = i == kOpened ? 9 * m_pose.bounce : 0;
            paintTile(p, {x, dock.y + 3.5 - up, kTile, kTile}, i);
            if (i == kOpened && m_pose.running > 0.01)
                p.fillEllipse({x + kTile * 0.5 - 1.25, dock.bottom() - 4, 2.5, 2.5}, m_look.ink().withAlpha(0.8 * m_pose.running));
        }
    }

    // It grows out of the place where the search was.
    void paintApp(Painter& p) const
    {
        const double shown = std::clamp(m_pose.app, 0.0, 1.0);
        const double scale = std::lerp(0.72, 1.0, m_pose.app);
        const double fullW = 268, fullH = 138;
        const double w = fullW * scale, h = fullH * scale;
        const RectF at{(geometry().width - w) * 0.5, 20 + (fullH - h) * 0.42, w, h};
        const auto in = [&](double x, double y, double width, double height) {
            return RectF{at.x + x * scale, at.y + y * scale, width * scale, height * scale};
        };
        const Color ink = m_look.ink();
        const Color paper = m_look.dark ? Color::rgb(0x1f212a) : Color::rgb(0xffffff);
        const Color top = Color::rgb(kTiles[kOpened].top), bottom = Color::rgb(kTiles[kOpened].bottom);
        p.save();
        p.multiplyOpacity(shown);
        p.drawShadow(at, 11, 12, Color::rgb(0x000000).withAlpha(m_look.dark ? 0.5 : 0.26), {0, 8});
        p.fillRoundedRect(at, 11 * scale, paper);
        for (int i = 0; i < 3; ++i)
            p.fillEllipse(in(10 + i * 11, 10, 6.5, 6.5), Color::rgb(std::array{0xff605cu, 0xffbd44u, 0x00ca4eu}[static_cast<size_t>(i)]));
        const RectF cover = in(12, 28, 88, 88);
        p.fillRoundedRect(cover, 9 * scale, LinearGradient::vertical(cover, top, bottom));
        const RectF sign = in(38, 53, 38, 38);
        Path play;
        play.moveTo(sign.x + sign.width * 0.22, sign.y);
        play.lineTo(sign.right(), sign.y + sign.height * 0.5);
        play.lineTo(sign.x + sign.width * 0.22, sign.bottom());
        play.close();
        p.fillPath(play, Color::rgb(0xffffff).withAlpha(0.94));
        p.fillRoundedRect(in(114, 34, 96, 8), 4 * scale, ink.withAlpha(0.86));
        p.fillRoundedRect(in(114, 50, 64, 6), 3 * scale, ink.withAlpha(0.34));
        for (int i = 0; i < 2; ++i)
            p.fillRoundedRect(in(114, 70 + i * 12, i ? 112 : 136, 5), 2.5 * scale, ink.withAlpha(0.18));
        p.fillRoundedRect(in(114, 104, 140, 4), 2 * scale, ink.withAlpha(0.16));
        p.fillRoundedRect(in(114, 104, 140 * std::clamp(0.24 + 0.3 * m_pose.app, 0.0, 1.0), 4), 2 * scale, bottom);
        p.strokeRoundedRect(at, 11 * scale, ink.withAlpha(m_look.dark ? 0.16 : 0.10), 1);
        p.restore();
    }

    SearchLook m_look;
    bool m_shown = false;
    bool m_active = false;
    bool m_introduced = false;
    Part m_part = Part::Still;
    int m_rounds = 0;
    double m_time = 0;
    ScenePose m_pose;
    ScenePose m_from;
    RasterImage m_sharp; // the desktop, and as the glass shows it
    RasterImage m_soft;
    double m_scale = 0;
    std::unique_ptr<motion::FrameLoop> m_frames;
};

} // namespace preferences
