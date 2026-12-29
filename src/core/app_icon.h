// The icons of Reef applications are kept in a few sizes, because the toolkit
// skips pixels when it draws a picture much smaller than its file. The search
// writes them (AppIconCache) and the interface chooses among them.
#pragma once

#include <array>
#include <string>
#include <string_view>

namespace search_core {

inline constexpr std::array<int, 3> kAppIconSizes = {32, 64, 128};

// "<key>-32.png"
inline std::string app_icon_name(std::string_view key, int size)
{
    return std::string(key) + "-" + std::to_string(size) + ".png";
}

// The file to draw at `pixels` device pixels: the smallest that covers them.
// `icon` is the largest file, as in the results; any other icon stays as it is.
inline std::string app_icon_for(const std::string& icon, double pixels)
{
    constexpr std::string_view folder = "/app-icons/";
    const std::string largest = app_icon_name("", kAppIconSizes.back());
    if (!icon.starts_with('/') || !icon.ends_with(largest) || icon.find(folder) == std::string::npos)
        return icon;
    for (const int size : kAppIconSizes) {
        if (pixels <= size)
            return app_icon_name(std::string_view(icon).substr(0, icon.size() - largest.size()), size);
    }
    return icon;
}

} // namespace search_core
