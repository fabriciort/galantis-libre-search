// The service of the session that tells where the windows are and moves them.
// Its answer has every window on the screen: only ours are read, and nothing
// of the others is kept.
#pragma once

#include "identity.h"

#include <base/dbus.h>
#include <base/json.h>
#include <ui/geometry.h>

#include <charconv>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace window_service {

namespace dbus = cutefish::base::dbus;

struct Place {
    uint64_t id = 0;
    cutefish::ui::RectF at;
};

// The window of this program with that title, in the list of the service.
inline std::optional<Place> read_place(const std::string& list, const std::string& title)
{
    if (list.size() > 4 * 1024 * 1024)
        return std::nullopt;
    const auto windows = cutefish::base::json::Value::parse(list);
    if (!windows || !windows->isArray())
        return std::nullopt;
    for (const auto& window : windows->toArray()) {
        if (window["appId"].toString() != search_core::kPackage || window["title"].toString() != title)
            continue;
        const auto& at = window["bounds"].toArray();
        const std::string number = window["id"].toString();
        Place place;
        const auto [end, problem] = std::from_chars(number.data(), number.data() + number.size(), place.id);
        if (at.size() != 4 || problem != std::errc() || end != number.data() + number.size())
            continue;
        place.at = {at[0].toDouble(), at[1].toDouble(), at[2].toDouble(), at[3].toDouble()};
        return place;
    }
    return std::nullopt;
}

inline dbus::Message order(const dbus::Connection& bus, const char* method)
{
    return bus.newMethodCall("org.cutefish.WindowDebug1", "/org/cutefish/WindowDebug1", "org.cutefish.WindowDebug1", method);
}

// The answer comes later, on the loop. Both drop it when the call goes.
inline dbus::PendingCall find(const std::string& title, std::function<void(std::optional<Place>)> done)
{
    const auto* bus = dbus::Connection::session();
    if (!bus) {
        done(std::nullopt);
        return {};
    }
    return bus->callAsync(
        order(*bus, "ListWindows"),
        [title, done = std::move(done)](const dbus::Reply& reply) {
            done(read_place(reply.value<std::string>().value_or(""), title));
        },
        std::chrono::milliseconds(200));
}

inline dbus::PendingCall move(uint64_t id, cutefish::ui::PointF to, std::function<void(bool)> done)
{
    const auto* bus = dbus::Connection::session();
    if (!bus) {
        done(false);
        return {};
    }
    auto message = order(*bus, "MoveWindow");
    message.append(id, static_cast<int32_t>(to.x), static_cast<int32_t>(to.y));
    return bus->callAsync(
        message, [done = std::move(done)](const dbus::Reply& reply) { done(reply.value<bool>().value_or(false)); },
        std::chrono::milliseconds(200));
}

} // namespace window_service
