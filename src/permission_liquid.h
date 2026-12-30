// How the window of permission comes into focus, and how its primary button
// answers the pointer. Both are drawn over the finished window, only from its
// own pixels, and neither changes where anything is.
#pragma once

#include "permission_shader.h"
#include "transition.h"

#include <ui/dialog_window.h>
#include <ui/theme.h>
#include <ui/view_underlay.h>
#include <ui/window.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace permission {

// The front of the wave is a critically damped spring let go above the
// window: fastest right after the start, and slower and slower.
struct Opening {
    static constexpr double kFrom = -0.05;  // fractions of the height
    static constexpr double kTravel = 1.50; // the light is out of the window at the end
    static constexpr double kOmega = 6.2;
    static constexpr double kSeconds = 0.88; // the last line is at rest

    static double front(double t) { return kFrom + kTravel * (1.0 - (1.0 + kOmega * t) * std::exp(-kOmega * t)); }
    // The light comes in with the window and goes out with the speed.
    static double light(double t)
    {
        const double in = std::clamp(t / 0.09, 0.0, 1.0);
        const double out = std::clamp((kSeconds - t) / 0.26, 0.0, 1.0);
        return in * (2.0 - in) * out * out * (3.0 - 2.0 * out);
    }
};

// The light of the wave, from the left to the right of the window.
struct Light {
    using Colour = std::array<float, 3>;
    std::array<Colour, 3> across{Colour{1, 1, 1}, Colour{1, 1, 1}, Colour{1, 1, 1}};
    double strength = 1; // 0 leaves only the movement and the blur
};

// The last child of the window. It takes no input and draws nothing itself:
// its layers read what the other views drew.
class LiquidView final : public cutefish::ui::View {
public:
    LiquidView(cutefish::ui::Window& window, cutefish::ui::DialogButton& button)
        : m_window(window)
        , m_button(button)
    {
    }

    // The next frame, at `now` on the clock of the frames. False when there is nothing left to move.
    bool advance(double dt, uint64_t now)
    {
        const bool opening = m_seconds < Opening::kSeconds;
        if (opening)
            m_seconds = elapsed(now);

        // Asked to the window: the pointer may be there since before the
        // button was enabled.
        const cutefish::ui::RectF b = m_button.geometry();
        const cutefish::ui::PointF at = m_window.pointerPosition();
        const bool over = m_button.isEnabled() && m_window.pointerInside() && b.contains(at);
        if (over) {
            const double across = std::clamp((at.x - b.x) / std::max(1.0, b.width), 0.0, 1.0);
            m_pointer.aim(across, {20.0, 1.0});
            if (m_glow.x == 0) // it lights up where the pointer came in
                m_pointer = motion::Spring(across);
        }
        m_glow.aim(over ? 1.0 : 0.0, {over ? 24.0 : 17.0, 1.0});
        bool moving = m_glow.step(dt, .002);
        moving |= m_pointer.step(dt, .001);
        moving |= m_change.step(dt, .002);
        update();
        return m_seconds < Opening::kSeconds || moving;
    }

    // The pointer moved: whether the light has to follow it.
    bool follows() const
    {
        return m_glow.x > 0
            || (m_button.isEnabled() && m_window.pointerInside() && m_button.geometry().contains(m_window.pointerPosition()));
    }

    // At once before the window is shown, and little by little after that.
    void setLight(const Light& light)
    {
        m_from = m_frames ? shownLight() : light;
        m_light = light;
        m_change = motion::Spring(m_frames ? 0.0 : 1.0);
        m_change.aim(1.0, {14.0, 1.0});
    }
    // The colour of the window with nothing on it.
    cutefish::ui::Color panel;
    double radius = 0; // the corner of the window

    void update()
    {
        using namespace cutefish::ui;
        if (m_cancelled || localRect().width <= 0 || localRect().height <= 0)
            return;
        std::vector<ViewUnderlay> layers;
        if (m_seconds < Opening::kSeconds) {
            layers.push_back(layer(1, localRect(), kRevealShader));
            layers.back().inputs = {{"fine", 2.0}, {"soft", 4.6}, {"deep", 11.0}};
        }
        // In the first frames it changes nothing. The program is ready before
        // the pointer arrives.
        const RectF b = m_button.geometry();
        const double around = b.height / 2 + 1;
        if (m_glow.x > 0 || m_frames < 2)
            layers.push_back(layer(2, {b.x - around, b.y - around, b.width + 2 * around, b.height + 2 * around}, kHoverShader));
        setUnderlays(std::move(layers));
    }

    // Everything is in focus from the next frame on.
    void cancel()
    {
        m_cancelled = true;
        m_seconds = Opening::kSeconds;
        setUnderlays({});
    }

private:
    Light shownLight() const
    {
        Light out = m_light;
        const double k = m_change.x;
        for (size_t i = 0; i < 3; ++i)
            for (size_t c = 0; c < 3; ++c)
                out.across[i][c] = float(m_from.across[i][c] * (1 - k) + m_light.across[i][c] * k);
        out.strength = m_from.strength * (1 - k) + m_light.strength * k;
        return out;
    }

    // Since the first frame was on the screen, on the clock of the frames.
    // Drawing it takes longer than any other one, and that is not part of the
    // movement. The compositor does not tell how far its own animation is.
    double elapsed(uint64_t now)
    {
        if (++m_frames == 1)
            return 0;
        if (m_began == 0) {
            const uint64_t refresh = std::clamp<uint64_t>(m_window.refreshNs(), 4'000'000, 17'000'000);
            const uint64_t shown = m_window.frameStatistics().firstPresentedNs;
            m_began = now - refresh;
            if (shown > 0 && shown <= now)
                m_began = std::max(shown, now - 2 * refresh);
        }
        return now > m_began ? double(now - m_began) * 1e-9 : 0;
    }

    cutefish::ui::ViewUnderlay layer(uint64_t key, const cutefish::ui::RectF& area, const std::string& shader) const
    {
        using namespace cutefish::ui;
        using Kind = UnderlayUniform::Kind;
        const Theme& theme = Theme::current();
        const RectF b = m_button.geometry();
        const RectF all = localRect();
        const Color accent = theme.highlight;
        const Light light = shownLight();
        ViewUnderlay layer;
        layer.key = key;
        layer.rect = area;
        layer.shader = shader;
        layer.uniforms = {
            {"u_resolution", {float(all.width), float(all.height)}, Kind::Lengths},
            {"u_unit", {1.0f}, Kind::Lengths},
            {"u_time", {float(m_seconds)}},
            {"u_front", {float(Opening::front(m_seconds))}},
            {"u_spring", {float(Opening::kFrom), float(Opening::kTravel), float(Opening::kOmega)}},
            {"u_light", {float(light.strength * Opening::light(m_seconds))}},
            {"u_left", {light.across[0].begin(), light.across[0].end()}},
            {"u_middle", {light.across[1].begin(), light.across[1].end()}},
            {"u_right", {light.across[2].begin(), light.across[2].end()}},
            {"u_radius", {float(radius)}, Kind::Lengths},
            {"u_button", {float(b.x), float(b.y), float(b.right()), float(b.bottom())}, Kind::Lengths},
            {"u_accent", {accent.r / 255.0f, accent.g / 255.0f, accent.b / 255.0f}},
            {"u_panel", {panel.r * panel.a / 65025.0f, panel.g * panel.a / 65025.0f, panel.b * panel.a / 65025.0f, panel.a / 255.0f}},
            {"u_hover", {float(m_glow.x * light.strength)}},
            {"u_pointer", {float(m_pointer.x)}},
            {"u_dark", {theme.darkMode ? 1.0f : 0.0f}},
        };
        return layer;
    }

    cutefish::ui::Window& m_window;
    cutefish::ui::DialogButton& m_button;
    Light m_light;
    Light m_from;
    motion::Spring m_change{1.0};
    motion::Spring m_glow;
    motion::Spring m_pointer{0.5};
    double m_seconds = 0;
    uint64_t m_began = 0;
    int m_frames = 0;
    bool m_cancelled = false;
};

} // namespace permission
