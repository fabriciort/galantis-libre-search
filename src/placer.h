// Opens the search where the person left it, and moves it: with the pointer,
// to the points of the grid, and aside when what opens would leave the screen.
//
// On Wayland a window does not know where it is nor moves by itself. The
// session has a service that does both (org.cutefish.WindowDebug1). Without
// it, the compositor moves the window as any other, and the place is not kept.
#pragma once

#include "placement.h"
#include "transition.h"

#include <base/dbus.h>
#include <base/json.h>
#include <base/timer.h>
#include <ui/window.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

struct PlaceSettings {
    placement::Spot spot;
    bool grid = true;     // or anywhere
    bool remember = true; // where it was left
    std::string screen;   // the name of the output. Empty: the main one
    // What the message brings. The rest stays as it was.
    void update(const cutefish::base::json::Value& message);
};

class PlaceGuide;

class Placer {
public:
    // `screen`: for the windows that are not on one.
    Placer(cutefish::ui::Window& window, const PlaceSettings& settings, cutefish::ui::RectF screen);
    ~Placer();
    Placer(const Placer&) = delete;
    Placer& operator=(const Placer&) = delete;

    // Between the grid and anywhere, while the search is open.
    void setGrid(bool grid) { m_settings.grid = grid; }
    // The screen where it opens.
    cutefish::ui::RectF screen() const { return m_area.whole; }
    // Before the window is shown. `bar` is in the window. Where the compositor
    // would not open it, it has to stay invisible until it is in its place.
    void open(cutefish::ui::RectF bar, cutefish::ui::SizeF window);
    // The window can be seen, after open().
    std::function<void()> onReady;
    bool isReady() const { return m_ready; }

    // The pointer, in the window, on what moves it. The window follows it after
    // a few pixels. False when it was not pressed here.
    void press(cutefish::ui::PointF pointer);
    bool move(cutefish::ui::PointF pointer);
    bool release();
    bool isMoving() const { return m_dragging || m_loop.isTicking(); }
    // The window left its place, for what is under the pointer to close.
    std::function<void()> onLifted;

    // What is, or will be, on the screen, in the window.
    void fit(cutefish::ui::RectF whole);

    // Where the top left of the window is, or would be.
    cutefish::ui::PointF position() const { return {m_x.x, m_y.x}; }
    // Where the window is known to be, which may be a step behind.
    cutefish::ui::PointF windowPosition() const { return m_there; }
    void setPosition(cutefish::ui::PointF position);
    // The person left it somewhere else.
    std::function<void(const PlaceSettings&)> onPlaced;

private:
    struct Area {
        std::string name;
        cutefish::ui::RectF whole;
        cutefish::ui::RectF work;
    };
    Area areaAt(cutefish::ui::PointF point) const;
    Area areaNamed(const std::string& name) const;
    cutefish::ui::RectF way() const { return placement::way(m_area.work, {m_bar.width, m_bar.height}); }
    // Where the window goes for the bar to be at its place, with room for the rest.
    cutefish::ui::PointF goal() const;
    void find(int tries);
    void travel(motion::Tuning tuning);
    void follow();
    bool advance(double dt);
    void send();
    void ready();

    cutefish::ui::Window& m_window;
    PlaceSettings m_settings;
    cutefish::ui::RectF m_screen;
    Area m_area;
    cutefish::ui::RectF m_bar, m_whole;
    cutefish::ui::PointF m_home;            // of the bar, on the screen
    motion::Spring m_x, m_y;                // of the window
    motion::Spring m_pullX, m_pullY;        // what the magnet adds to the pointer
    cutefish::ui::PointF m_hold, m_pointer; // in the window, and where that puts the window
    cutefish::ui::PointF m_speed;           // of the pointer
    double m_since = 0;
    bool m_pressed = false, m_dragging = false, m_ready = false, m_opening = false;

    // The service. One order at a time: the pointer is measured from where the
    // window is, and that is not known while an order is on its way.
    const bool m_served; // false off Wayland, where the window is wherever it is told to be
    enum class Service { Unknown, Asking, Known, Missing } m_service = Service::Unknown;
    uint64_t m_id = 0;
    cutefish::ui::PointF m_there, m_sent; // where the window is, and will be
    bool m_onTheWay = false;
    cutefish::base::dbus::PendingCall m_call;
    cutefish::base::Timer m_wait;
    motion::FrameLoop m_loop;
    std::unique_ptr<PlaceGuide> m_guide;
};
