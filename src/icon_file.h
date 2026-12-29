// Shows the icon of a result, or the generic one when it cannot be drawn.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include <ui/icon.h>

// Whether the toolkit draws the file. A damaged picture and a format it does not
// know are found by their name and then leave an empty space. Only the first
// bytes are read, and the content decides, because a JPEG may be called .png.
inline bool iconFileDrawable(const std::string& path)
{
    if (path.empty())
        return false;
    const int file = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (file < 0)
        return false;
    std::array<char, 64> bytes {};
    const ssize_t got = ::read(file, bytes.data(), bytes.size());
    ::close(file);
    std::string_view start(bytes.data(), got > 0 ? static_cast<size_t>(got) : 0);
    if (path.ends_with(".svg")) {
        if (start.starts_with("\xef\xbb\xbf"))
            start.remove_prefix(3);
        const size_t text = start.find_first_not_of(" \t\r\n");
        return text != std::string_view::npos && start[text] == '<';
    }
    using namespace std::string_view_literals;
    return std::ranges::any_of(std::array {"\x89PNG\r\n\x1a\n"sv, "\xff\xd8\xff"sv, "\0\0\1\0"sv, "BM"sv},
                               [&](std::string_view signature) { return start.starts_with(signature); });
}

// Changes when an icon of an application is installed or removed in `folders`,
// the ones that contain the icon themes.
inline uint64_t iconFoldersStamp(const std::vector<std::string>& folders)
{
    uint64_t stamp = 0;
    const auto add = [&](const std::string& path) {
        struct stat info {};
        if (::stat(path.c_str(), &info) == 0)
            stamp = stamp * 1099511628211u + static_cast<uint64_t>(info.st_mtim.tv_sec) * 1000000000u
                + static_cast<uint64_t>(info.st_mtim.tv_nsec) + 1;
        else
            stamp = stamp * 1099511628211u;
    };
    add("/usr/share/pixmaps");
    for (const std::string& folder : folders) {
        add(folder);
        add(folder + "/hicolor");
        for (const char* size : {"16x16", "22x22", "24x24", "32x32", "48x48", "64x64", "72x72", "96x96", "128x128",
                                 "192x192", "256x256", "512x512", "1024x1024", "scalable"})
            add(folder + "/hicolor/" + size + "/apps");
    }
    return stamp;
}

inline std::vector<std::string> iconFolders()
{
    const auto variable = [](const char* name) {
        const char* value = std::getenv(name);
        return std::string(value ? value : "");
    };
    const std::string home = variable("HOME");
    const std::string data = variable("XDG_DATA_HOME");
    std::string shared = variable("XDG_DATA_DIRS");
    if (shared.empty())
        shared = "/usr/local/share:/usr/share";
    std::vector<std::string> folders = {home + "/.icons", (data.empty() ? home + "/.local/share" : data) + "/icons"};
    for (size_t start = 0; start < shared.size();) {
        const size_t end = std::min(shared.find(':', start), shared.size());
        if (end > start)
            folders.push_back(shared.substr(start, end - start) + "/icons");
        start = end + 1;
    }
    return folders;
}

// The panel stays in memory and the toolkit remembers what it did not find, so
// an application installed meanwhile would have no icon until the next session.
// True when the icons were installed after the last look, and are read again.
inline bool findNewIcons()
{
    static uint64_t known = 0;
    static std::chrono::steady_clock::time_point looked;
    const auto now = std::chrono::steady_clock::now();
    if (known != 0 && now - looked < std::chrono::seconds(1))
        return false;
    looked = now;
    const uint64_t stamp = iconFoldersStamp(iconFolders());
    if (stamp == known)
        return false;
    const bool first = known == 0;
    known = stamp;
    if (!first)
        cutefish::ui::reloadThemeIcons();
    return !first;
}

inline void showIcon(cutefish::ui::ThemeIcon& icon, const std::string& name, const std::string& fallback)
{
    icon.setIconName(name);
    const std::string path = icon.path(1);
    if (iconFileDrawable(path))
        return;
    if (path.empty() && !name.empty() && !name.starts_with('/') && findNewIcons() && iconFileDrawable(icon.path(1)))
        return;
    icon.setIconName(fallback);
}
