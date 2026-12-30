// The colours that the wallpaper gives to the light of a window. The picture
// is a file of the user: only the `thumbnailer` opens it.
#pragma once

#include <base/dbus.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace search_core {

// From the left to the right of the middle of the screen, sRGB from 0 to 1,
// as bright as light is. A wallpaper without colour gives white.
using WallpaperLight = std::array<std::array<float, 3>, 3>;

struct Wallpaper {
    std::string path;                    // empty for a plain colour
    std::array<uint8_t, 3> colour{0, 0, 0};
    bool operator==(const Wallpaper&) const = default;
};
// The one that is on the screen, from the service of the system that changes
// it, or from its settings when it does not answer. For a thread with a loop.
Wallpaper current_wallpaper();
// Calls back each time the wallpaper changes, until it goes.
cutefish::base::dbus::Match watch_wallpaper(std::function<void()> changed);

// From the text of the settings of the system (services.conf).
Wallpaper parse_wallpaper(std::string_view settings);
// From what the service says. `type`: 0 for a picture.
Wallpaper wallpaper_of(std::string path, int64_t type, std::string colour);

// `pixels`: ARGB, row by row.
WallpaperLight light_of(const uint32_t* pixels, int width, int height);

// What is already known, without opening the picture: a plain colour, or the
// colours kept from the last time. Nullopt when the wallpaper is another one.
std::optional<WallpaperLight> known_wallpaper_light(const Wallpaper& wallpaper);
// Reads the picture, for a thread of its own, and keeps the colours.
std::optional<WallpaperLight> read_wallpaper_light(const Wallpaper& wallpaper, const std::atomic<bool>* cancel = nullptr);

} // namespace search_core
