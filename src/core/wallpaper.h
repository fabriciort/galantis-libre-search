// The colours that the wallpaper gives to the light of a window. The picture
// is a file of the user: only the `thumbnailer` opens it.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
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
};
// From the text of the settings of the system (services.conf).
Wallpaper parse_wallpaper(std::string_view settings);

// `pixels`: ARGB, row by row.
WallpaperLight light_of(const uint32_t* pixels, int width, int height);

// What is already known, without opening the picture: a plain colour, or the
// colours kept from the last time. Nullopt when the wallpaper is another one.
std::optional<WallpaperLight> known_wallpaper_light();
// Reads the picture, for a thread of its own, and keeps the colours.
std::optional<WallpaperLight> read_wallpaper_light(const std::atomic<bool>* cancel = nullptr);

} // namespace search_core
