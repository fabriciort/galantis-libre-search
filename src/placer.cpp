#include "placer.h"

#include "core/config.h"
#include "window_service.h"

#include <ui/application.h>
#include <ui/painter.h>
#include <ui/theme.h>
#include <ui/view.h>

#include <algorithm>
#include <cmath>
#include <utility>

using namespace cutefish;
using namespace cutefish::ui;
using namespace std::chrono_literals;

namespace {

constexpr double kThreshold = 4;               // of the pointer, before it is a movement and not a click
constexpr double kFling = 0.09;                // seconds that a quick movement goes on for
constexpr double kFastest = 2600;              // logical pixels per second
constexpr motion::Tuning kSettle{21, .74};     // to its point, a little past it and back
constexpr motion::Tuning kAside{19, .9};       // as the card that opens
constexpr motion::Tuning kMagnet{36, .82};
constexpr const char* kGuideTitle = "Search grid";

double seconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

void PlaceSettings::update(const base::json::Value& message)
{
    if (message["position_mode"].isString())
        grid = message["position_mode"].toString() != "free";
    if (message["position_remember"].isBool())
        remember = message["position_remember"].toBool();
    if (message["position_screen"].isString())
        screen = message["position_screen"].toString();
    for (const auto& [key, value] : {std::pair{"position_x", &spot.x}, std::pair{"position_y", &spot.y}})
        if (message[key].isNumber() && std::isfinite(message[key].toDouble()))
            *value = std::clamp(message[key].toDouble(), 0.0, 1.0);
}

// The points of the grid, and the shape of the bar at the one that it goes to.
// The pointer and the keyboard stay with the search.
class PlaceGuide {
public:
    PlaceGuide(Window& search, const RectF& area, SizeF bar, bool served)
        : m_area(area)
        , m_bar(bar)
        , m_loop(&m_window)
    {
        const SizeF size{std::floor(area.width), std::floor(area.height)};
        m_window.setTitle(kGuideTitle);
        m_window.setBackgroundColor(Color{0, 0, 0, 0});
        m_window.setInputTransparent(true);
        m_window.setCastsShadow(false);
        m_window.setSkipTaskbar(true);
        m_window.setUserResizable(false);
        m_window.setMinimumSize(size);
        m_window.setMaximumSize(size);
        m_window.resize(size);
        m_window.setLevel(WindowLevel::AboveDock);
        m_window.setBodyShape([&] {
            Path none; // no frame around it
            none.addRect({-4, -4, 1, 1});
            return none;
        }());
        // One of its family: the search stays active while this one is there.
        m_window.setTransientParent(&search, false);
        m_window.setPlacementAnchor(PlacementAnchor{{area.x + area.width / 2, area.y, 1, 1}, PopupAnchor::Bottom, PopupAnchor::Bottom});
        auto view = std::make_unique<Points>(*this);
        m_view = view.get();
        m_window.setContentView(std::move(view));
        m_loop.advance = [this](double dt) {
            bool moving = false;
            for (motion::Spring* spring : {&m_x, &m_y})
                moving |= spring->step(dt, .1);
            moving |= m_shown.step(dt, .004);
            m_view->requestPaint();
            return moving;
        };
        m_window.setOpacity(served ? 0 : 1);
        m_window.show();
        if (served)
            place(20);
    }

    // The top left of the bar, on the screen.
    void aim(PointF point)
    {
        const PointF to = point - m_area.topLeft();
        if (m_aimed && to.x == m_x.target && to.y == m_y.target)
            return;
        if (!std::exchange(m_aimed, true)) {
            m_x = motion::Spring(to.x);
            m_y = motion::Spring(to.y);
        }
        m_x.aim(to.x, {30, .86});
        m_y.aim(to.y, {30, .86});
        m_loop.start();
    }
    const RectF& area() const { return m_area; }
    void leave()
    {
        m_left = true;
        m_shown.aim(0, {42, 1});
        m_loop.start();
    }
    bool isGone() const { return m_left && m_shown.x < 0.02; }

private:
    struct Points : View {
        explicit Points(PlaceGuide& guide) : of(guide) {}
        void paint(Painter& p) override { of.paint(p); }
        PlaceGuide& of;
    };

    // The compositor puts it near the search. It is seen when it covers the screen.
    void place(int tries)
    {
        m_call = window_service::find(kGuideTitle, [this, tries](std::optional<window_service::Place> found) {
            if (found) {
                m_call = window_service::move(found->id, m_area.topLeft(), [this](bool moved) {
                    if (!moved)
                        return;
                    m_window.setOpacity(1);
                    if (m_left)
                        return;
                    m_shown.aim(1, {20, 1});
                    m_loop.start();
                });
            } else if (tries > 0) {
                m_wait.setSingleShot(true);
                m_wait.onTimeout = [this, tries] { place(tries - 1); };
                m_wait.start(8ms);
            }
        });
    }

    void paint(Painter& p)
    {
        const double seen = m_shown.x;
        const RectF way = placement::way({0, 0, m_area.width, m_area.height}, m_bar);
        const PointF at{m_x.x + m_bar.width / 2, m_y.x + m_bar.height / 2};
        for (const double column : placement::kColumns) {
            for (const double row : placement::kRows) {
                const PointF corner = placement::point_of({column, row}, way);
                const PointF point = corner + PointF{m_bar.width / 2, m_bar.height / 2};
                // Small bars. The closer to where the search goes, the clearer,
                // and none under it.
                const double distance = std::hypot(point.x - at.x, point.y - at.y);
                const double far = distance / std::max(1.0, m_area.width * 0.36);
                const double ink = seen * (0.42 + 0.46 * std::exp(-far * far * 2))
                    * (m_aimed ? std::clamp(distance / (m_bar.height * 1.2) - 0.2, 0.0, 1.0) : 1.0);
                const SizeF size{m_bar.width * 0.11, m_bar.height * 0.11};
                const RectF mark{point.x - size.width / 2, point.y - size.height / 2, size.width, size.height};
                p.drawShadow(mark, size.height / 2, 5, Color::rgb(0x000000).withAlpha(0.55 * ink), {0, 1});
                p.fillRoundedRect(mark, size.height / 2, Color::rgb(0xffffff).withAlpha(ink));
            }
        }
        if (!m_aimed)
            return;
        const RectF bar{m_x.x, m_y.x, m_bar.width, m_bar.height};
        const double radius = bar.height / 2;
        p.drawShadow(bar, radius, 16, Color::rgb(0x000000).withAlpha(0.30 * seen), {0, 3});
        p.fillRoundedRect(bar, radius, Color::rgb(0xffffff).withAlpha(0.18 * seen));
        p.strokeRoundedRect({bar.x + 1, bar.y + 1, bar.width - 2, bar.height - 2}, radius - 1,
                            Color::rgb(0xffffff).withAlpha(0.88 * seen), 2);
    }

    const RectF m_area;
    const SizeF m_bar;
    Window m_window;
    Points* m_view = nullptr;
    motion::FrameLoop m_loop;
    motion::Spring m_x, m_y, m_shown;
    bool m_aimed = false, m_left = false;
    base::dbus::PendingCall m_call;
    base::Timer m_wait;
};

Placer::Placer(Window& window, const PlaceSettings& settings, RectF screen)
    : m_window(window)
    , m_settings(settings)
    , m_screen(screen)
    , m_served(Application::instance() && Application::instance()->hasConnection())
    , m_loop(&window)
{
    static_assert(placement::Spot{}.x == search_core::SearchConfig::kDefaultPositionX
                  && placement::Spot{}.y == search_core::SearchConfig::kDefaultPositionY);
    m_window.setTitle(search_core::kProductName);
    m_area = areaNamed(m_settings.screen);
    m_wait.setSingleShot(true);
    m_loop.advance = [this](double dt) { return advance(dt); };
}

Placer::~Placer() = default;

Placer::Area Placer::areaNamed(const std::string& name) const
{
    const auto screens = Application::instance() ? Application::instance()->screens() : std::vector<Application::Screen>{};
    const auto named = std::ranges::find_if(screens, [&](const auto& s) { return !name.empty() && s.name == name; });
    const auto main = std::ranges::find_if(screens, [](const auto& s) { return s.primary; });
    if (named != screens.end())
        return {named->primary ? "" : named->name, named->geometry, named->workArea};
    if (main != screens.end())
        return {"", main->geometry, main->workArea}; // the main one, whichever it is
    if (!screens.empty())
        return {"", screens.front().geometry, screens.front().workArea};
    return {"", m_screen, m_screen};
}

Placer::Area Placer::areaAt(PointF point) const
{
    if (Application::instance())
        for (const auto& screen : Application::instance()->screens())
            if (screen.geometry.contains(point))
                return {screen.primary ? "" : screen.name, screen.geometry, screen.workArea};
    return m_area;
}

PointF Placer::goal() const
{
    const PointF corner = m_home - m_bar.topLeft();
    return corner + placement::room({corner.x + m_whole.x, corner.y + m_whole.y, m_whole.width, m_whole.height}, m_area.work);
}

void Placer::setPosition(PointF position)
{
    m_x = motion::Spring(position.x);
    m_y = motion::Spring(position.y);
    m_there = m_sent = position;
}

void Placer::open(RectF bar, SizeF window)
{
    if (m_ready || m_opening)
        return; // it stays where it is
    m_bar = bar;
    if (m_whole.width <= 0)
        m_whole = bar;
    m_home = placement::point_of(m_settings.spot, way());
    if (m_settings.grid)
        m_home = placement::point_of(placement::nearest(m_home, way()), way());
    const PointF corner = goal();
    setPosition(corner);
    const RectF& area = m_area.work;
    const RectF placed{std::clamp(corner.x, area.x, std::max(area.x, area.right() - window.width)),
                       std::clamp(corner.y, area.y, std::max(area.y, area.bottom() - window.height)), window.width, window.height};
    // The window opens right below a rectangle one pixel tall.
    m_window.setPlacementAnchor(PlacementAnchor{{placed.x + window.width / 2, placed.y - 1, 1, 1}, PopupAnchor::Bottom, PopupAnchor::Bottom});
    m_opening = m_served && placed.topLeft() != corner;
    if (!m_opening) {
        ready();
        return;
    }
    // The compositor keeps the whole window on the screen, also the part where
    // there is nothing. The bar alone fits: it moves there before it is seen.
    m_there = placed.topLeft();
    find(30);
}

void Placer::ready()
{
    m_opening = false;
    if (std::exchange(m_ready, true))
        return;
    if (onReady)
        onReady();
    if (goal() != position()) // something else opened in the meantime
        travel(kAside);
}

void Placer::find(int tries)
{
    m_service = Service::Asking;
    m_call = window_service::find(search_core::kProductName, [this, tries](std::optional<window_service::Place> found) {
        if (!found && tries > 0) {
            m_wait.onTimeout = [this, tries] { find(tries - 1); };
            m_wait.start(8ms);
            return;
        }
        m_service = found ? Service::Known : Service::Missing;
        if (!found) {
            ready();
            return;
        }
        m_id = found->id;
        m_there = found->at.topLeft();
        if (m_opening) {
            send();
            return;
        }
        // It may be somewhere else: the keyboard of the system also moves windows.
        if (!m_loop.isTicking() && std::hypot(m_there.x - m_x.x, m_there.y - m_y.x) > 2) {
            setPosition(m_there);
            m_area = areaAt(m_there + PointF{m_bar.x + m_bar.width / 2, m_bar.y + m_bar.height / 2});
            m_home = m_there + m_bar.topLeft();
        }
        if (m_dragging)
            m_loop.start();
        else if (goal() != position())
            travel(kAside);
    });
}

void Placer::send()
{
    const PointF to{std::round(m_x.x), std::round(m_y.x)};
    if (m_onTheWay || to == m_there)
        return;
    if (!m_served) {
        m_there = to;
        return;
    }
    if (m_service != Service::Known)
        return;
    m_onTheWay = true;
    m_sent = to;
    m_call = window_service::move(m_id, to, [this](bool moved) {
        m_onTheWay = false;
        if (moved)
            m_there = m_sent;
        if (m_opening)
            ready();
        else if (!m_loop.isTicking())
            send(); // the last step was waiting for this one
    });
}

void Placer::travel(motion::Tuning tuning)
{
    const PointF to = goal();
    m_x.aim(to.x, tuning);
    m_y.aim(to.y, tuning);
    if (m_served && m_service == Service::Unknown)
        find(0);
    m_loop.start();
}

void Placer::fit(RectF whole)
{
    if (whole == m_whole)
        return;
    m_whole = whole;
    if (!m_ready || m_dragging)
        return;
    if (const PointF to = goal(); to.x != m_x.target || to.y != m_y.target)
        travel(kAside);
}

void Placer::press(PointF pointer)
{
    m_pressed = true;
    m_hold = pointer;
    // Where the window is now, for the pointer to be measured from there.
    if (m_served && !m_loop.isTicking() && m_service != Service::Asking)
        find(0);
}

bool Placer::move(PointF pointer)
{
    if (!m_pressed)
        return false;
    if (m_onTheWay || m_service == Service::Asking)
        return true;
    const PointF by = pointer - m_hold;
    if (!m_dragging) {
        if (std::hypot(by.x, by.y) < kThreshold)
            return true;
        if (m_served && m_service != Service::Known) {
            m_pressed = false;
            m_window.startMove();
            return true;
        }
        m_dragging = true;
        m_hold = pointer;
        m_pointer = m_there;
        m_speed = {};
        m_since = seconds();
        m_pullX = m_pullY = motion::Spring();
        m_home = m_pointer + m_bar.topLeft();
        if (onLifted)
            onLifted();
        m_loop.start();
        return true;
    }
    const PointF next = m_there + by;
    const double now = seconds(), dt = std::max(now - m_since, 1e-3);
    const double keep = std::exp(-dt / 0.045);
    m_speed = m_speed * keep + (next - m_pointer) / dt * (1 - keep);
    m_speed = {std::clamp(m_speed.x, -kFastest, kFastest), std::clamp(m_speed.y, -kFastest, kFastest)};
    m_since = now;
    m_pointer = next;
    follow();
    return true;
}

// The bar is where the pointer puts it, inside the screen, and the magnet
// brings it to the closest point.
void Placer::follow()
{
    const PointF half{m_bar.width / 2, m_bar.height / 2};
    PointF bar = m_pointer + m_bar.topLeft();
    m_area = areaAt(bar + half);
    const RectF& work = m_area.work;
    bar = {std::clamp(bar.x, work.x, std::max(work.x, work.right() - m_bar.width)),
           std::clamp(bar.y, work.y, std::max(work.y, work.bottom() - m_bar.height))};
    m_home = bar;
    PointF add;
    if (m_settings.grid) {
        if (!m_guide || m_guide->area() != work || m_guide->isGone())
            m_guide = std::make_unique<PlaceGuide>(m_window, work, SizeF{m_bar.width, m_bar.height}, m_served);
        const PointF point = placement::point_of(placement::nearest(bar, way()), way());
        m_guide->aim(point);
        const PointF off = point - bar;
        add = off * placement::pull(std::hypot(off.x, off.y), m_bar.height * 1.5);
    }
    m_pullX.aim(add.x, kMagnet);
    m_pullY.aim(add.y, kMagnet);
}

bool Placer::advance(double dt)
{
    bool moving;
    if (m_dragging) {
        m_pullX.step(dt);
        m_pullY.step(dt);
        const PointF corner = m_home - m_bar.topLeft();
        const double x = m_x.x, y = m_y.x;
        m_x = motion::Spring(corner.x + m_pullX.x);
        m_y = motion::Spring(corner.y + m_pullY.x);
        if (dt > 0) // for the spring that takes over when the pointer lets go
            m_x.v = (m_x.x - x) / dt, m_y.v = (m_y.x - y) / dt;
        moving = true;
    } else {
        moving = m_x.step(dt, .2);
        moving |= m_y.step(dt, .2);
    }
    if (m_guide && !m_dragging && m_guide->isGone())
        m_guide.reset();
    send();
    return moving || m_guide;
}

bool Placer::release()
{
    const bool pressed = std::exchange(m_pressed, false);
    if (!std::exchange(m_dragging, false))
        return pressed;
    const PointF left = m_home;
    if (m_settings.grid) {
        const double held = seconds() - m_since; // the pointer stopped before
        const PointF thrown = m_home + m_speed * (held < 0.06 ? kFling : 0);
        m_home = placement::point_of(placement::nearest(thrown, way()), way());
    }
    if (m_guide)
        m_guide->leave();
    // From where the pointer let go, which may be after the last frame.
    const PointF corner = left - m_bar.topLeft();
    const double fastX = m_x.v, fastY = m_y.v;
    m_x = motion::Spring(corner.x + m_pullX.x);
    m_y = motion::Spring(corner.y + m_pullY.x);
    m_x.v = std::clamp(fastX, -kFastest, kFastest);
    m_y.v = std::clamp(fastY, -kFastest, kFastest);
    travel(kSettle);
    m_settings.spot = m_settings.grid ? placement::nearest(m_home, way()) : placement::spot_of(m_home, way());
    m_settings.screen = m_area.name;
    if (onPlaced)
        onPlaced(m_settings);
    return true;
}
