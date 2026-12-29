// FreeDesktop (.desktop), Flatpak, Snap and Cutefish Reef (.app) application
// discovery and launching.
#pragma once

#include "json_util.h"
#include "platform.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

struct AppEntry {
    std::string app_id;
    std::string name;
    std::string generic_name;
    std::string comment;
    std::string exec_cmd;
    std::string icon;
    std::string desktop_path;
    std::vector<std::string> categories;
    std::vector<std::string> keywords;
    bool terminal = false;
    bool is_settings = false;
    std::string source = "xdg"; // "xdg" | "flatpak" | "snap" | "reef"
    std::vector<std::string> mime_types;
    // The picture inside a Reef bundle that AppIconCache turns into `icon`. It
    // stays in this process, out of the payload.
    std::string icon_source;

    // The dataclass field order, which is the order of the app payload's keys.
    Json to_json() const;
    static AppEntry from_json(const Json& value);
};

struct BrowseSection {
    std::string title;
    std::vector<size_t> items;
    bool suggested = false; // the most used, not a category
    Json to_json() const;
};

// Indices into the usage-ranked catalog, grouped by category.
std::vector<BrowseSection> browse_sections(const std::vector<Json>& app_payloads);

std::optional<AppEntry> parse_desktop_file(const fs::path& path, const std::string& source);
// Looks in the folders where Reef installs applications, unless others are given.
std::vector<AppEntry> discover_reef_bundles(const std::vector<fs::path>& folders = {});
std::vector<AppEntry> discover_applications(bool include_reef = true);

bool launch_application(const AppEntry& app);

// shlex.quote and shlex.split, which the launcher shares with the original.
std::string shlex_quote(std::string_view text);
std::optional<std::vector<std::string>> shlex_split(std::string_view text);

} // namespace search_core
