// The parts of the Preferences: pages of rows in groups, with the measures and
// the colours of the settings of the system.
#pragma once

#include "apps_glyph.h"

#include <ui/canvas_2d.h>
#include <ui/event.h>
#include <ui/keys.h>
#include <ui/label.h>
#include <ui/painter.h>
#include <ui/path.h>
#include <ui/slider.h>
#include <ui/theme.h>
#include <ui/view.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace preferences {

using namespace cutefish;
using namespace cutefish::ui;

inline constexpr double kRowMargin = 16.0;   // from the edge of a group to its content
inline constexpr double kPageMargin = 24.0;  // from the edge of the page to a group
inline constexpr double kPageWidth = 820.0;  // wider pages keep their groups in the middle
inline constexpr double kGroupRadius = 12.0;

inline bool isDarkUi() { return Theme::current().darkMode; }
inline Color uiInk() { return isDarkUi() ? Color::rgb(0xffffff) : Color::rgb(0x16181d); }
inline Color uiMuted() { return uiInk().withAlpha(isDarkUi() ? 0.58 : 0.66); }
inline Color uiDivider() { return uiInk().withAlpha(isDarkUi() ? 0.13 : 0.10); }
inline Color uiDangerInk() { return isDarkUi() ? Color::rgb(0xff9b9b) : Color::rgb(0xb42323); }
inline Color uiWarningInk() { return isDarkUi() ? Color::rgb(0xffc46b) : Color::rgb(0x8f5200); }

// For the texts that stay when the mode changes: a Color would keep the one of
// the mode in which it was set.
inline ColorRecipe followingMode(Color (*color)(), double alpha = 1.0)
{
    return ColorRecipe([color, alpha](const ColorProvider&) {
        const Color now = color();
        return now.withAlpha(now.a / 255.0 * alpha);
    });
}
inline ColorRecipe followingInk(double alpha) { return followingMode(uiInk, alpha); }

inline void strokeGlyph(Painter& p, const Path& path, Color color, double width)
{
    Canvas2D c(p);
    c.save();
    c.setStrokeColor({color.r / 255.0, color.g / 255.0, color.b / 255.0, color.a / 255.0});
    c.setLineWidth(width);
    c.setLineCap(LineCap::Round);
    c.setLineJoin(LineJoin::Round);
    c.strokePath(path);
    c.restore();
}

// The sections, in the order of the sidebar.
inline constexpr int kAppearance = 0;
inline constexpr int kSearch = 1;
inline constexpr int kFiles = 2;
inline constexpr int kClipboard = 3;
inline constexpr int kShortcuts = 4;
inline constexpr int kPrivacy = 5;
inline constexpr int kUpdates = 6;
// Not sections: only in the preview of the search.
inline constexpr int kActionsIcon = 7;
inline constexpr int kAppsIcon = 8;

// Original minimal stroke icons.
inline void drawNavIcon(Painter& p, int index, PointF center, Color color, double size = 16.0)
{
    const double s = size / 24.0;
    Path g;
    switch (index) {
    case kAppearance: // contrast circle
        g.addEllipse({4 * s, 4 * s, 16 * s, 16 * s});
        g.moveTo(12 * s, 4 * s);
        g.lineTo(12 * s, 20 * s);
        break;
    case kSearch: // lens
        g.addEllipse({4.5 * s, 4.5 * s, 12 * s, 12 * s});
        g.moveTo(15.2 * s, 15.2 * s);
        g.lineTo(20 * s, 20 * s);
        break;
    case kFiles: // folder
        g.moveTo(3 * s, 8.2 * s);
        g.quadTo(3 * s, 5.8 * s, 5.4 * s, 5.8 * s);
        g.lineTo(8.8 * s, 5.8 * s);
        g.quadTo(9.9 * s, 5.8 * s, 10.6 * s, 6.7 * s);
        g.lineTo(11.6 * s, 7.9 * s);
        g.quadTo(12.2 * s, 8.5 * s, 13.1 * s, 8.5 * s);
        g.lineTo(18.6 * s, 8.5 * s);
        g.quadTo(21 * s, 8.5 * s, 21 * s, 10.9 * s);
        g.lineTo(21 * s, 16.6 * s);
        g.quadTo(21 * s, 19 * s, 18.6 * s, 19 * s);
        g.lineTo(5.4 * s, 19 * s);
        g.quadTo(3 * s, 19 * s, 3 * s, 16.6 * s);
        g.close();
        break;
    case kClipboard: // two sheets
        g.addRoundedRect({10.2 * s, 7.8 * s, 8.8 * s, 11.4 * s}, 2.1 * s, 2.1 * s);
        g.moveTo(9.4 * s, 16 * s);
        g.lineTo(7.4 * s, 16.6 * s);
        g.quadTo(5.4 * s, 17.1 * s, 4.9 * s, 15.1 * s);
        g.lineTo(3.4 * s, 8.6 * s);
        g.quadTo(2.9 * s, 6.6 * s, 4.9 * s, 6 * s);
        g.lineTo(10.4 * s, 4.6 * s);
        g.quadTo(12.4 * s, 4.1 * s, 12.9 * s, 6.1 * s);
        g.lineTo(13.2 * s, 7 * s);
        break;
    case kShortcuts: // keyboard
        g.addRoundedRect({3 * s, 6 * s, 18 * s, 12 * s}, 3 * s, 3 * s);
        g.moveTo(7 * s, 10 * s); g.lineTo(9 * s, 10 * s);
        g.moveTo(11 * s, 10 * s); g.lineTo(13 * s, 10 * s);
        g.moveTo(15 * s, 10 * s); g.lineTo(17 * s, 10 * s);
        g.moveTo(7.5 * s, 14 * s); g.lineTo(16.5 * s, 14 * s);
        break;
    case kUpdates: // arrow into a tray
        g.moveTo(12 * s, 3.6 * s);
        g.lineTo(12 * s, 14.6 * s);
        g.moveTo(7.6 * s, 10.4 * s);
        g.lineTo(12 * s, 14.8 * s);
        g.lineTo(16.4 * s, 10.4 * s);
        g.moveTo(4 * s, 15.4 * s);
        g.lineTo(4 * s, 17.4 * s);
        g.quadTo(4 * s, 20 * s, 6.6 * s, 20 * s);
        g.lineTo(17.4 * s, 20 * s);
        g.quadTo(20 * s, 20 * s, 20 * s, 17.4 * s);
        g.lineTo(20 * s, 15.4 * s);
        break;
    case kActionsIcon: // stacked diamonds
        g.moveTo(10.8 * s, 3.9 * s);
        g.quadTo(12 * s, 3.1 * s, 13.2 * s, 3.9 * s);
        g.lineTo(19.6 * s, 7.9 * s);
        g.quadTo(20.7 * s, 8.6 * s, 19.6 * s, 9.3 * s);
        g.lineTo(13.2 * s, 13.3 * s);
        g.quadTo(12 * s, 14.1 * s, 10.8 * s, 13.3 * s);
        g.lineTo(4.4 * s, 9.3 * s);
        g.quadTo(3.3 * s, 8.6 * s, 4.4 * s, 7.9 * s);
        g.close();
        g.moveTo(3.9 * s, 13.6 * s);
        g.lineTo(10.8 * s, 18 * s);
        g.quadTo(12 * s, 18.8 * s, 13.2 * s, 18 * s);
        g.lineTo(20.1 * s, 13.6 * s);
        break;
    case kAppsIcon:
        g = appsGlyph(s);
        break;
    default: // kPrivacy: shield
        g.moveTo(12 * s, 3 * s);
        g.lineTo(19 * s, 6 * s);
        g.lineTo(19 * s, 11.5 * s);
        g.quadTo(19 * s, 17.5 * s, 12 * s, 21 * s);
        g.quadTo(5 * s, 17.5 * s, 5 * s, 11.5 * s);
        g.lineTo(5 * s, 6 * s);
        g.close();
        g.moveTo(9.2 * s, 12.2 * s);
        g.lineTo(11.1 * s, 14.1 * s);
        g.lineTo(14.9 * s, 10.1 * s);
        break;
    }
    g.translate(center.x - 12 * s, center.y - 12 * s);
    if (index == kAppearance) { // half of it is dark
        Path half;
        half.arcTo({4 * s, 4 * s, 16 * s, 16 * s}, 270, 180);
        half.close();
        half.translate(center.x - 12 * s, center.y - 12 * s);
        p.fillPath(half, color);
    }
    strokeGlyph(p, g, color, std::max(1.3, 1.8 * s));
}

inline Label* addText(View& parent, const std::string& text, double size, int weight, ColorRecipe color)
{
    auto* label = parent.addChild<Label>(text);
    label->setFontSize(size);
    label->setWeight(weight);
    label->setColor(std::move(color));
    return label;
}

// Something to press: with the pointer, Space or Enter.
class Pressable : public View {
public:
    std::function<void()> onClicked;
    bool acceptsPointer() const override { return true; }
    bool acceptsFocus() const override { return true; }

protected:
    bool hovered() const { return m_hovered && isEnabled(); }
    bool pressed() const { return m_pressed && isEnabled(); }
    void enabledChanged() override { requestPaint(); }
    void pointerEnter() override { m_hovered = true; requestPaint(); }
    void pointerLeave() override { m_hovered = false; m_pressed = false; requestPaint(); }
    void pointerPress(const PointerEvent& e) override
    {
        if (e.button != MouseButton::Left || !isEnabled())
            return;
        m_pressed = true;
        requestPaint();
    }
    void pointerRelease(const PointerEvent& e) override
    {
        const bool fire = m_pressed && isEnabled() && e.button == MouseButton::Left
            && RectF{0, 0, geometry().width, geometry().height}.contains(e.position);
        m_pressed = false;
        requestPaint();
        if (fire)
            click(e.position);
    }
    bool keyPress(const KeyEvent& e) override
    {
        if ((e.key != key::Return && e.key != key::KeypadEnter && e.key != key::Space) || !isEnabled() || !onClicked)
            return false;
        const auto run = onClicked; // it may remove this view
        run();
        return true;
    }
    void focusIn(FocusReason reason) override { m_ring = reason == FocusReason::Keyboard; requestPaint(); }
    void focusOut() override { m_ring = false; requestPaint(); }
    virtual void click(PointF)
    {
        if (!onClicked)
            return;
        const auto run = onClicked; // it may remove this view
        run();
    }
    void paintRing(Painter& p, double radius) const
    {
        if (m_ring)
            p.strokeRoundedRect({1, 1, geometry().width - 2, geometry().height - 2}, std::max(0.0, radius - 1),
                                Theme::current().highlight.withAlpha(0.9), 2);
    }

private:
    bool m_hovered = false;
    bool m_pressed = false;
    bool m_ring = false;
};

class PillButton : public Pressable {
public:
    enum class Tone { Neutral, Primary, Danger };
    explicit PillButton(std::string text = {}, Tone tone = Tone::Neutral)
        : m_tone(tone)
    {
        m_label = addText(*this, text, 12, 500, followingInk(0.92));
        m_label->setTextAlignment(Label::TextAlignment::Center);
        m_label->setVerticallyCentered(true);
        updateColors();
    }
    void setText(std::string text) { m_label->setText(std::move(text)); }
    void setTone(Tone tone)
    {
        m_tone = tone;
        updateColors();
        requestPaint();
    }
    SizeF sizeHint() const override { return {std::max(64.0, std::ceil(m_label->sizeHint().width) + 28), 28.0}; }

protected:
    void layout() override { m_label->setGeometry({0, 0, geometry().width, geometry().height}); }
    void enabledChanged() override { updateColors(); requestPaint(); }
    void paint(Painter& p) override
    {
        const RectF r{0, 0, geometry().width, geometry().height};
        const bool dark = isDarkUi();
        Color fill = uiInk().withAlpha((pressed() ? 0.20 : hovered() ? 0.155 : 0.11) * (dark ? 1.0 : 0.70));
        if (m_tone == Tone::Primary) {
            const Color accent = Theme::current().highlight;
            fill = accent.withAlpha(!isEnabled() ? 0.42 : pressed() ? 0.80 : hovered() ? 0.90 : 1.0);
        } else if (!isEnabled()) {
            fill = uiInk().withAlpha(0.05);
        }
        p.fillRoundedRect(r, r.height * 0.5, fill);
        paintRing(p, r.height * 0.5);
    }

private:
    void updateColors()
    {
        const double fade = isEnabled() ? 1.0 : 0.45;
        if (m_tone == Tone::Primary)
            m_label->setColor(Color::rgb(0xffffff).withAlpha(isEnabled() ? 1.0 : 0.6));
        else
            m_label->setColor(followingMode(m_tone == Tone::Danger ? uiDangerInk : uiInk, 0.94 * fade));
    }
    Tone m_tone;
    Label* m_label = nullptr;
};

// Beside a control that is not at its default value: takes it back.
class ResetDotButton : public Pressable {
public:
    ResetDotButton() { setVisible(false); }
    SizeF sizeHint() const override { return {24, 24}; }

protected:
    void paint(Painter& p) override
    {
        p.fillEllipse({1, 1, 22, 22}, uiInk().withAlpha(pressed() ? 0.20 : hovered() ? 0.15 : 0.07));
        constexpr double s = 13.0 / 24.0;
        Path g;
        g.arcTo({4.5 * s, 4.5 * s, 15 * s, 15 * s}, 220, 300);
        g.moveTo(4.5 * s, 4.5 * s);
        g.lineTo(4.5 * s, 9.5 * s);
        g.lineTo(9.5 * s, 9.5 * s);
        g.translate(12 - 12 * s, 12 - 12 * s);
        strokeGlyph(p, g, uiInk().withAlpha(hovered() ? 0.92 : 0.66), 1.4);
        paintRing(p, 12);
    }
};

// A number between two buttons.
class Stepper : public Pressable {
public:
    std::function<void(int direction)> onStep;
    Stepper()
    {
        m_value = addText(*this, "", 13, 500, followingInk(0.95));
        m_value->setTextAlignment(Label::TextAlignment::Center);
        m_value->setVerticallyCentered(true);
    }
    void show(const std::string& text, bool less, bool more)
    {
        m_value->setText(text);
        m_less = less;
        m_more = more;
        requestPaint();
    }
    SizeF sizeHint() const override { return {116, 28}; }

protected:
    void layout() override { m_value->setGeometry({kEnd, 0, geometry().width - 2 * kEnd, geometry().height}); }
    void click(PointF at) override
    {
        if (at.x < kEnd)
            step(-1);
        else if (at.x > geometry().width - kEnd)
            step(1);
    }
    bool keyPress(const KeyEvent& e) override
    {
        if (e.modifiers != 0 || (e.key != key::Left && e.key != key::Right && e.key != key::Up && e.key != key::Down))
            return false;
        step(e.key == key::Right || e.key == key::Up ? 1 : -1);
        return true;
    }
    void hoverMove(const PointerEvent& e) override { m_x = e.position.x; requestPaint(); }
    void paint(Painter& p) override
    {
        const double w = geometry().width, h = geometry().height;
        p.fillRoundedRect({0, 0, w, h}, h * 0.5, uiInk().withAlpha(isDarkUi() ? 0.08 : 0.06));
        for (const bool more : {false, true}) {
            const bool can = more ? m_more : m_less;
            const RectF end{more ? w - kEnd : 0.0, 0, kEnd, h};
            const bool over = can && hovered() && m_x >= end.x && m_x < end.x + end.width;
            p.fillRoundedRect({end.x + 2, 2, kEnd - 4, h - 4}, (h - 4) * 0.5,
                              uiInk().withAlpha(!can ? 0.0 : over ? (pressed() ? 0.22 : 0.17) : 0.09));
            Path sign;
            const double x = end.x + kEnd * 0.5, y = h * 0.5;
            sign.moveTo(x - 4, y);
            sign.lineTo(x + 4, y);
            if (more) {
                sign.moveTo(x, y - 4);
                sign.lineTo(x, y + 4);
            }
            strokeGlyph(p, sign, uiInk().withAlpha(can ? 0.90 : 0.28), 1.5);
        }
        paintRing(p, h * 0.5);
    }

private:
    static constexpr double kEnd = 34.0;
    void step(int direction)
    {
        if ((direction < 0 ? m_less : m_more) && onStep)
            onStep(direction);
    }
    Label* m_value = nullptr;
    double m_x = -1.0;
    bool m_less = true;
    bool m_more = true;
};

// A slider that says what its two ends mean.
class CaptionedSlider : public View {
public:
    CaptionedSlider(const std::string& start, const std::string& end)
    {
        m_slider = addChild<Slider>();
        m_start = addText(*this, start, 11, 400, followingMode(uiMuted));
        m_end = addText(*this, end, 11, 400, followingMode(uiMuted));
        m_end->setTextAlignment(Label::TextAlignment::Right);
    }
    Slider* slider() const { return m_slider; }
    SizeF sizeHint() const override { return {280, 42}; }

protected:
    void layout() override
    {
        const double w = geometry().width;
        m_slider->setGeometry({-kHandle, 0, w + 2 * kHandle, 24}); // its line goes from one caption to the other
        const double start = std::min(w, std::ceil(m_start->sizeHint().width));
        m_start->setGeometry({0, 27, start, 15});
        m_end->setGeometry({start + 8, 27, std::max(0.0, w - start - 8), 15});
    }

private:
    static constexpr double kHandle = 9.0; // the room a slider keeps for half a handle
    Slider* m_slider = nullptr;
    Label* m_start = nullptr;
    Label* m_end = nullptr;
};

// A title, a text under it when it helps, and the controls at the right. A wide
// control goes below, from one side to the other. As a link, the whole row opens
// another page.
class SettingRow : public Pressable {
public:
    explicit SettingRow(const std::string& title, const std::string& about = {})
    {
        m_title = addText(*this, title, 13, 450, followingInk(0.95));
        m_title->setWrap(true);
        m_about = addText(*this, about, 11.4, 400, followingMode(uiMuted));
        m_about->setWrap(true);
        m_text = about;
    }
    bool acceptsPointer() const override { return m_link || m_press; }
    bool acceptsFocus() const override { return m_link; }

    // At the right, after the ones added before, at least this wide.
    template<typename T, typename... Args>
    T* add(double width, Args&&... args)
    {
        T* view = addChild<T>(std::forward<Args>(args)...);
        m_controls.push_back({view, width, std::nullopt});
        return view;
    }
    template<typename T, typename... Args>
    T* addSized(SizeF size, Args&&... args)
    {
        T* view = addChild<T>(std::forward<Args>(args)...);
        m_controls.push_back({view, 0, size});
        return view;
    }
    template<typename T, typename... Args>
    T* addWide(double height, Args&&... args)
    {
        T* view = addChild<T>(std::forward<Args>(args)...);
        m_wide = view;
        m_wideHeight = height;
        return view;
    }
    template<typename T, typename... Args>
    T* lead(double size, Args&&... args)
    {
        T* view = addChild<T>(std::forward<Args>(args)...);
        m_lead = view;
        m_leadSize = size;
        return view;
    }
    ResetDotButton* resets(bool modified, std::function<void()> back)
    {
        m_reset = addChild<ResetDotButton>();
        m_reset->setVisible(modified);
        m_reset->onClicked = std::move(back);
        return m_reset;
    }
    // The drawing of a control ends this far inside its box.
    void setOverhang(double overhang) { m_overhang = overhang; }
    // The whole row does what its control does.
    void presses(std::function<void()> press)
    {
        m_press = true;
        onClicked = std::move(press);
    }
    void opens(const std::string& value, std::function<void()> open)
    {
        m_link = true;
        m_value = addText(*this, value, 12.5, 400, followingMode(uiMuted));
        m_value->setVerticallyCentered(true);
        onClicked = std::move(open);
    }
    Label* title() const { return m_title; }
    void setAbout(const std::string& text)
    {
        m_text = text;
        say(text, uiMuted);
    }
    void setAboutColor(Color (*color)()) { m_about->setColor(followingMode(color)); }
    // Takes the place of the text until it is solved; empty when it is.
    void setProblem(const std::string& problem)
    {
        if (problem.empty())
            say(m_text, uiMuted);
        else
            say(problem, uiDangerInk);
    }

    double heightForWidth(double width) const override { return measure(width).height; }
    SizeF sizeHint() const override { return {0, heightForWidth(560)}; }

protected:
    void layout() override
    {
        const Places at = measure(geometry().width);
        m_title->setGeometry(at.title);
        m_about->setGeometry(at.about);
        if (m_lead)
            m_lead->setGeometry(at.lead);
        if (m_wide)
            m_wide->setGeometry(at.wide);
        const double middle = at.line * 0.5;
        double right = geometry().width - kRowMargin + m_overhang;
        if (m_value) {
            right -= 16;
            const double w = std::ceil(m_value->sizeHint().width);
            m_value->setGeometry({right - w, middle - 10, w, 20});
        }
        for (auto control = m_controls.rbegin(); control != m_controls.rend(); ++control) {
            if (!control->view->isVisible())
                continue;
            const SizeF size = controlSize(*control, geometry().width);
            right -= size.width;
            control->view->setGeometry({right, std::round(middle - size.height * 0.5), size.width, size.height});
            right -= kGap;
        }
        if (m_reset)
            m_reset->setGeometry({right - 24, std::round(middle) - 12, 24, 24});
    }
    void paint(Painter& p) override
    {
        if (!m_link && !m_press)
            return;
        const double w = geometry().width, h = geometry().height;
        if (hovered())
            p.fillRect({0, 0, w, h}, uiInk().withAlpha(pressed() ? 0.09 : 0.05));
        if (!m_link)
            return;
        Path chevron;
        const double x = w - kRowMargin - 5;
        chevron.moveTo(x, h * 0.5 - 4.5);
        chevron.lineTo(x + 4.5, h * 0.5);
        chevron.lineTo(x, h * 0.5 + 4.5);
        strokeGlyph(p, chevron, uiInk().withAlpha(0.55), 1.5);
        paintRing(p, kGroupRadius);
    }

private:
    static constexpr double kGap = 8.0;
    struct Control {
        View* view;
        double least;
        std::optional<SizeF> size; // instead of its own
    };
    struct Places {
        RectF lead, title, about, wide;
        double line = 0;   // the part beside the controls
        double height = 0;
    };

    SizeF controlSize(const Control& control, double row) const
    {
        if (control.size)
            return *control.size;
        const SizeF own = control.view->sizeHint();
        const double least = std::min(control.least, (row - 2 * kRowMargin) * 0.45);
        // A long language or a narrow window: the text keeps a third of the row.
        return {std::ceil(std::min(std::max(least, own.width), std::max(60.0, (row - 2 * kRowMargin) * 0.66))),
                own.height};
    }

    Places measure(double width) const
    {
        Places at;
        const double left = kRowMargin + (m_lead ? m_leadSize + 12 : 0.0);
        double right = width - kRowMargin;
        double tallest = 0;
        for (const Control& control : m_controls) {
            if (!control.view->isVisible())
                continue;
            const SizeF size = controlSize(control, width);
            right -= size.width + kGap;
            tallest = std::max(tallest, size.height);
        }
        if (m_reset)
            right -= 24 + kGap; // always, so that a change does not move the text
        if (m_value)
            right -= std::ceil(m_value->sizeHint().width) + 24;
        const double room = std::max(80.0, right - left - (m_controls.empty() ? 0.0 : 8.0));
        const bool about = !m_about->text().empty();
        const double titleH = std::ceil(m_title->heightForWidth(room));
        const double aboutH = about ? std::ceil(m_about->heightForWidth(room)) : 0.0;
        const double text = titleH + (about ? 2 + aboutH : 0.0);
        at.line = std::max({44.0, text + 22, tallest + 20, m_lead ? m_leadSize + 18 : 0.0});
        const double top = std::round((at.line - text) * 0.5);
        at.lead = {kRowMargin, std::round((at.line - m_leadSize) * 0.5), m_leadSize, m_leadSize};
        at.title = {left, top, room, titleH};
        at.about = {left, top + titleH + 2, room, aboutH};
        at.height = at.line;
        if (m_wide && m_wide->isVisible()) {
            at.wide = {kRowMargin, at.line - 2, width - 2 * kRowMargin, m_wideHeight};
            at.height += m_wideHeight + 12;
        }
        return at;
    }

    void say(const std::string& text, Color (*color)())
    {
        m_about->setText(text);
        m_about->setColor(followingMode(color));
        requestLayout();
        if (onResized)
            onResized();
    }

public:
    std::function<void()> onResized; // set by the page

private:
    Label* m_title = nullptr;
    Label* m_about = nullptr;
    Label* m_value = nullptr;
    View* m_lead = nullptr;
    View* m_wide = nullptr;
    ResetDotButton* m_reset = nullptr;
    std::string m_text;
    std::vector<Control> m_controls;
    double m_leadSize = 0;
    double m_wideHeight = 0;
    double m_overhang = 0;
    bool m_link = false;
    bool m_press = false;
};

// Rows on one plate, with a thin line between them.
class Group : public View {
public:
    Group()
    {
        setClipsChildren(true);
        setChildClipRadius(kGroupRadius);
    }
    std::function<void()> onResized;

    SettingRow* row(const std::string& title, const std::string& about = {})
    {
        auto* made = addChild<SettingRow>(title, about);
        made->onResized = [this] {
            if (onResized)
                onResized();
        };
        m_rows.push_back(made);
        return made;
    }
    // Anything that knows its height for a width.
    template<typename T, typename... Args>
    T* add(Args&&... args)
    {
        T* view = addChild<T>(std::forward<Args>(args)...);
        m_rows.push_back(view);
        return view;
    }
    double heightForWidth(double width) const override
    {
        double height = 0;
        for (const View* row : m_rows)
            height += row->isVisible() ? row->heightForWidth(width) : 0.0;
        return height;
    }

protected:
    void layout() override
    {
        double y = 0;
        m_lines.clear();
        for (View* row : m_rows) {
            if (!row->isVisible())
                continue;
            if (y > 0)
                m_lines.push_back(y);
            const double height = row->heightForWidth(geometry().width);
            row->setGeometry({0, y, geometry().width, height});
            y += height;
        }
    }
    void paint(Painter& p) override
    {
        const Theme& theme = Theme::current();
        p.fillRoundedRect({0, 0, geometry().width, geometry().height}, kGroupRadius, theme.secondBackground,
                          theme.continuousCorners ? Corners::Continuous : Corners::Circular);
        for (const double y : m_lines)
            p.drawHorizontalLine(kRowMargin, y, geometry().width - 2 * kRowMargin, uiDivider());
    }

private:
    std::vector<View*> m_rows;
    std::vector<double> m_lines;
};

// The groups of a section, one under the other, below the header.
class Page : public View {
public:
    explicit Page(double top) : m_top(top) {}

    // `gap` is the space before it.
    template<typename T, typename... Args>
    T* add(double gap, Args&&... args)
    {
        T* view = addChild<T>(std::forward<Args>(args)...);
        m_parts.push_back({view, m_parts.empty() ? 0.0 : gap, 0.0});
        return view;
    }
    Group* group(const std::string& heading = {})
    {
        if (!heading.empty()) {
            auto* label = add<Label>(24, heading);
            label->setFontSize(13);
            label->setWeight(600);
            label->setWrap(true);
            label->setColor(followingInk(0.92));
            m_parts.back().inset = kRowMargin;
        }
        auto* made = add<Group>(heading.empty() ? 16 : 8);
        made->onResized = [this] { requestLayout(); };
        return made;
    }
    Label* note(const std::string& text)
    {
        auto* label = add<Label>(10, text);
        label->setFontSize(11.4);
        label->setWrap(true);
        label->setColor(followingMode(uiMuted));
        m_parts.back().inset = kRowMargin;
        return label;
    }
    double heightForWidth(double width) const override
    {
        double y = m_top;
        for (const Part& part : m_parts) {
            if (part.view->isVisible())
                y += part.gap + std::ceil(part.view->heightForWidth(inner(width) - 2 * part.inset));
        }
        return y + kPageMargin;
    }

protected:
    void layout() override
    {
        const double width = inner(geometry().width);
        const double left = std::round((geometry().width - width) * 0.5);
        double y = m_top;
        for (const Part& part : m_parts) {
            if (!part.view->isVisible())
                continue;
            const double height = std::ceil(part.view->heightForWidth(width - 2 * part.inset));
            y += part.gap;
            part.view->setGeometry({left + part.inset, y, width - 2 * part.inset, height});
            y += height;
        }
    }

private:
    struct Part {
        View* view;
        double gap;
        double inset;
    };
    static double inner(double width) { return std::min(kPageWidth, std::max(260.0, width - 2 * kPageMargin)); }
    std::vector<Part> m_parts;
    double m_top;
};

// Buttons at the end of a page, from the right.
class ButtonLine : public View {
public:
    PillButton* add(const std::string& text)
    {
        m_buttons.push_back(addChild<PillButton>(text));
        return m_buttons.back();
    }
    double heightForWidth(double) const override { return 28; }

protected:
    void layout() override
    {
        double right = geometry().width;
        for (auto button = m_buttons.rbegin(); button != m_buttons.rend(); ++button) {
            const double w = (*button)->sizeHint().width;
            right -= w;
            (*button)->setGeometry({right, 0, w, 28});
            right -= 8;
        }
    }

private:
    std::vector<PillButton*> m_buttons;
};

// A section in the sidebar: a white glyph on a coloured tile, and its name.
class NavItemView : public Pressable {
public:
    using Glyph = void (*)(Painter& p, int index, PointF center, Color color, double size);
    NavItemView(int icon, Glyph glyph, Color top, Color bottom, const std::string& title)
        : m_icon(icon), m_glyph(glyph), m_top(top), m_bottom(bottom)
    {
        m_label = addText(*this, title, 13, 450, followingInk(0.95));
        m_label->setVerticallyCentered(true);
    }
    void setText(std::string title) { m_label->setText(std::move(title)); }
    void setSelected(bool selected)
    {
        m_selected = selected;
        requestPaint();
    }

protected:
    void layout() override { m_label->setGeometry({37, 0, std::max(0.0, geometry().width - 43), geometry().height}); }
    void paint(Painter& p) override
    {
        const RectF r{0, 0, geometry().width, geometry().height};
        const Corners corners = Theme::current().continuousCorners ? Corners::Continuous : Corners::Circular;
        const double fill = m_selected ? (isDarkUi() ? 0.17 : 0.11) : hovered() ? 0.06 : 0.0;
        if (fill > 0)
            p.fillRoundedRect(r, 10.0, uiInk().withAlpha(fill), corners);
        const RectF tile{5, std::round((r.height - 24) * 0.5), 24, 24};
        p.fillRoundedRect(tile, 6.5, LinearGradient::vertical(tile, m_top, m_bottom), corners);
        m_glyph(p, m_icon, {tile.x + 12, tile.y + 12}, Color::rgb(0xffffff), 16.0);
        paintRing(p, 10.0);
    }

private:
    int m_icon;
    Glyph m_glyph;
    Color m_top;
    Color m_bottom;
    Label* m_label = nullptr;
    bool m_selected = false;
};

} // namespace preferences
