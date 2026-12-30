#include "wallpaper.h"

#include "config.h"
#include "desktop.h"
#include "isolated.h"
#include "json_util.h"
#include "platform.h"
#include "text.h"
#include "url.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>

namespace search_core {
namespace {

constexpr const char* kDefaultPicture = "/usr/share/backgrounds/cutefishos/default.jpg";
constexpr uintmax_t kSettingsLimit = 256 * 1024;
constexpr uintmax_t kCacheLimit = 4096;
constexpr uint32_t kPixelsMagic = 0x31505343; // "CSP1", see main_thumbnailer.cpp
constexpr uint32_t kSide = 96;

std::optional<std::string> small_file(const fs::path& path, uintmax_t limit)
{
    std::error_code error;
    if (!fs::is_regular_file(path, error) || fs::file_size(path, error) > limit || error)
        return std::nullopt;
    return read_file(path);
}

// The settings escape what is not ASCII: \xe9 is the code point 0xE9.
std::string unescaped(std::string_view value)
{
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        value = value.substr(1, value.size() - 2);
    std::string out;
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\' || i + 1 == value.size()) {
            out += value[i];
            continue;
        }
        if (value[++i] != 'x') {
            out += value[i];
            continue;
        }
        unsigned code = 0;
        const char* first = value.data() + i + 1;
        const auto [end, problem] = std::from_chars(first, std::min(first + 4, value.data() + value.size()), code, 16);
        if (problem != std::errc())
            continue;
        i += static_cast<size_t>(end - first);
        if (code < 0x80) {
            out += static_cast<char>(code);
        } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else {
            out += static_cast<char>(0xE0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        }
    }
    return out;
}

constexpr const char* kService = "org.cutefish.Services";
constexpr const char* kAppearance = "/org/cutefish/Services/Appearance";
constexpr const char* kInterface = "org.cutefish.Services.Appearance";
constexpr size_t kLongestPath = 4096;

// Changes when the picture is another one or was written again.
std::string stamp_of(const std::string& path)
{
    struct stat info {};
    if (::stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode))
        return {};
    return path + ":" + std::to_string(info.st_ino) + ":" + std::to_string(info.st_size) + ":"
        + std::to_string(info.st_mtim.tv_sec) + "." + std::to_string(info.st_mtim.tv_nsec);
}

fs::path cache_file()
{
    return cache_dir() / "wallpaper-light.json";
}

} // namespace

Wallpaper wallpaper_of(std::string path, int64_t type, std::string colour)
{
    Wallpaper out;
    if (type == 0) {
        if (path.starts_with("file://"))
            path = percent_decode(path.substr(7));
        out.path = is_absolute(path) && path.size() <= kLongestPath ? path : kDefaultPicture;
        return out;
    }
    if (colour.size() == 9) // #AARRGGBB
        colour.erase(1, 2);
    unsigned value = 0;
    if (colour.size() == 7 && colour[0] == '#'
        && std::from_chars(colour.data() + 1, colour.data() + 7, value, 16).ptr == colour.data() + 7)
        out.colour = {static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
    return out;
}

Wallpaper parse_wallpaper(std::string_view settings)
{
    const auto ini = IniFile::parse(settings);
    const auto value = [&](const char* key) {
        const auto* text = ini ? ini->get("Appearance", key) : nullptr;
        return text ? unescaped(*text) : std::string();
    };
    const std::string type = value("BackgroundType");
    return wallpaper_of(value("Wallpaper"), type.empty() || type == "0" ? 0 : 1, value("BackgroundColor"));
}

Wallpaper current_wallpaper()
{
    using namespace cutefish::base;
    if (const auto* bus = dbus::Connection::session()) {
        auto question = bus->newMethodCall(kService, kAppearance, "org.freedesktop.DBus.Properties", "GetAll");
        question.append(std::string(kInterface));
        const auto answer = bus->call(question, std::chrono::milliseconds(150));
        std::optional<std::string> path, colour;
        std::optional<int32_t> type;
        if (!answer.arguments().empty()) {
            for (const dbus::Variant& entry : answer.arguments()[0].items()) {
                if (entry.items().size() != 2 || entry.items()[1].items().size() != 1)
                    continue;
                const std::string name = entry.items()[0].value<std::string>();
                const dbus::Variant& value = entry.items()[1].items()[0];
                if (name == "wallpaper")
                    path = value.get<std::string>();
                else if (name == "backgroundType")
                    type = value.get<int32_t>();
                else if (name == "backgroundColor")
                    colour = value.get<std::string>();
            }
        }
        if (path && type)
            return wallpaper_of(*path, *type, colour.value_or(""));
    }
    const auto text = small_file(config_dir().parent_path() / "cutefish" / "services.conf", kSettingsLimit);
    return parse_wallpaper(text.value_or(""));
}

cutefish::base::dbus::Match watch_wallpaper(std::function<void()> changed)
{
    const auto* bus = cutefish::base::dbus::Connection::session();
    if (!bus)
        return {};
    cutefish::base::dbus::MatchRule rule;
    rule.sender = kService;
    rule.path = kAppearance;
    rule.interface = kInterface;
    return bus->subscribe(rule, [changed = std::move(changed)](const cutefish::base::dbus::Message& message) {
        const std::string what = message.member();
        if (what == "wallpaperChanged" || what == "backgroundTypeChanged" || what == "backgroundColorChanged")
            changed();
    });
}

WallpaperLight light_of(const uint32_t* pixels, int width, int height)
{
    WallpaperLight out;
    for (int part = 0; part < 3; ++part) {
        // The middle of the screen, where the window opens, a little wider
        // than it so that the sides are different.
        const int x0 = width * (15 + 25 * part) / 100, x1 = std::max(x0 + 1, width * (35 + 25 * part) / 100);
        const int y0 = height * 10 / 100, y1 = std::max(y0 + 1, height * 90 / 100);
        // The colour that a person sees is the vivid one, not the mean, which
        // is a grey. The vivid pixels weigh more.
        double sum[3] = {}, weight = 0, vivid = 0;
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const uint32_t pixel = pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
                const double rgb[3] = {((pixel >> 16) & 255) / 255.0, ((pixel >> 8) & 255) / 255.0, (pixel & 255) / 255.0};
                const double chroma = std::max({rgb[0], rgb[1], rgb[2]}) - std::min({rgb[0], rgb[1], rgb[2]});
                const double w = 0.002 + chroma * chroma;
                for (int c = 0; c < 3; ++c)
                    sum[c] += rgb[c] * rgb[c] * w;
                weight += w;
                vivid += chroma;
            }
        }
        vivid /= double(x1 - x0) * (y1 - y0);
        double rgb[3];
        for (int c = 0; c < 3; ++c)
            rgb[c] = std::sqrt(sum[c] / weight);
        // Light: at full brightness, and never a pure colour. With little
        // colour in the picture, it goes to white.
        const double high = std::max({rgb[0], rgb[1], rgb[2], 1e-3});
        const double low = std::min({rgb[0], rgb[1], rgb[2]});
        const double saturation = high > 0.02 ? (high - low) / high : 0;
        const double wanted = std::min(saturation * 1.4, 0.62) * std::clamp((vivid - 0.015) / 0.06, 0.0, 1.0);
        const double keep = saturation > 1e-3 ? wanted / saturation : 0;
        for (int c = 0; c < 3; ++c)
            out[static_cast<size_t>(part)][static_cast<size_t>(c)] = static_cast<float>(1.0 - (1.0 - rgb[c] / high) * keep);
    }
    return out;
}

std::optional<WallpaperLight> known_wallpaper_light(const Wallpaper& wallpaper)
{
    if (wallpaper.path.empty()) {
        const auto& c = wallpaper.colour;
        const uint32_t pixel = 0xff000000u | uint32_t(c[0]) << 16 | uint32_t(c[1]) << 8 | c[2];
        return light_of(&pixel, 1, 1);
    }
    const auto text = small_file(cache_file(), kCacheLimit);
    const auto kept = text ? Json::parse(*text) : std::nullopt;
    if (!kept || !kept->isObject() || json_string(*kept, "picture") != stamp_of(wallpaper.path))
        return std::nullopt;
    const Json& list = (*kept)["light"];
    if (!list.isArray() || list.toArray().size() != 9)
        return std::nullopt;
    WallpaperLight light;
    for (size_t i = 0; i < 9; ++i)
        light[i / 3][i % 3] = static_cast<float>(std::clamp(list.toArray()[i].toDouble(1.0), 0.0, 1.0));
    return light;
}

std::optional<WallpaperLight> read_wallpaper_light(const Wallpaper& wallpaper, const std::atomic<bool>* cancel)
{
    std::error_code error;
    const fs::path picture = fs::canonical(wallpaper.path, error);
    const std::string stamp = stamp_of(wallpaper.path);
    if (wallpaper.path.empty() || error || stamp.empty())
        return std::nullopt;
    const fs::path output = xdg_runtime_dir() / (std::string(kPreviewPrefix) + "light-" + std::to_string(::getpid()));
    const std::string side = std::to_string(kSide);
    if (!run_thumbnailer({"pixels", side, side}, picture, output, std::chrono::milliseconds(3000), cancel))
        return std::nullopt;
    const auto data = small_file(output, sizeof(uint32_t) * (3 + kSide * kSide));
    fs::remove(output, error);
    std::array<uint32_t, 3> head{};
    if (!data || data->size() < sizeof head)
        return std::nullopt;
    std::memcpy(head.data(), data->data(), sizeof head);
    if (head[0] != kPixelsMagic || head[1] < 1 || head[2] < 1 || head[1] > kSide || head[2] > kSide
        || data->size() != sizeof head + size_t(head[1]) * head[2] * sizeof(uint32_t))
        return std::nullopt;
    std::vector<uint32_t> pixels(size_t(head[1]) * head[2]);
    std::memcpy(pixels.data(), data->data() + sizeof head, pixels.size() * sizeof(uint32_t));
    const WallpaperLight light = light_of(pixels.data(), static_cast<int>(head[1]), static_cast<int>(head[2]));

    Json::Array list;
    for (const auto& colour : light)
        for (const float value : colour)
            list.push_back(Json(double(value)));
    if (ensure_private_storage())
        write_file_atomic(cache_file(), json_dump_line(Json::object({{"picture", Json(stamp)}, {"light", Json(list)}})));
    return light;
}

} // namespace search_core
