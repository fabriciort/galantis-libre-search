// Configuration, XDG paths, privacy exclusions, search history and the
// frecency store.
#pragma once

#include "json_util.h"
#include "platform.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

extern const std::vector<std::string> kDefaultExcludedDirs;
extern const std::vector<std::string> kDefaultExcludedExtensions;

// The XDG locations, computed the same way as the Python module constants.
fs::path config_dir();
fs::path data_dir();
fs::path cache_dir();
fs::path config_file();
fs::path index_db_file();
fs::path clipboard_db_file();
fs::path state_db_file();
std::vector<std::string> default_indexed_dirs();
// Creates our directories as 0700 and closes the files already in them (0600).
bool ensure_private_storage();

struct ConfigIssue {
    std::string field;
    std::string message;
};

// Returns true when `url` is an http(s) URL template containing "{query}".
bool is_valid_url_template(std::string_view url);
// Generates a short random hex identifier for stable custom action IDs.

struct SearchConfig {
    static constexpr int kMinBlurStrength = 0;
    static constexpr int kMaxBlurStrength = 100;
    static constexpr int kDefaultBlurStrength = 16;
    static constexpr int kMinGlassTint = 0;
    static constexpr int kMaxGlassTint = 100;
    static constexpr int kDefaultGlassTint = 35;
    static constexpr int kMinResultsPerCategory = 3;
    static constexpr int kMaxResultsPerCategory = 20;
    static constexpr int kMinContentFileKb = 16;
    static constexpr int kMaxContentFileKb = 4096;
    static constexpr int kMinIndexedFiles = 1000;
    static constexpr int kMaxIndexedFiles = 500000;
    static constexpr int kMinClipboardItems = 20;
    static constexpr int kMaxClipboardItems = 1000;
    static constexpr const char* kDefaultWebSearchUrl = "https://duckduckgo.com/?q={query}";

    std::string theme = "auto";
    // Visual style sent to the overlay: "golden-gate" (default) or "classic".
    std::string visual_style = "golden-gate";
    // Glass blur intensity (0–100). Reloaded live by overlays.
    int blur_strength = kDefaultBlurStrength;
    // Tint of the glass, from the most transparent (0) to solid (100). Not used
    // while it follows the dock.
    int glass_tint = kDefaultGlassTint;
    bool follow_dock_tint = false;
    // "system" or one of ui_languages(). Not "language", which very old files
    // used for something else.
    std::string ui_language = "system";
    // Where the search opens: "grid" takes it to the closest of its points and
    // "free" leaves it anywhere. From 0 to 1 of the way that the bar can go
    // (placement.h), in the output with that name or in the main one.
    static constexpr double kDefaultPositionX = 0.5;
    static constexpr double kDefaultPositionY = 0.275;
    std::string position_mode = "grid";
    double position_x = kDefaultPositionX;
    double position_y = kDefaultPositionY;
    std::string position_screen;
    // Moving the search changes where it opens.
    bool position_remember = true;
    // Hidden test-only toggle (not shown in Settings UI).
    bool simulate_answers = false;
    bool save_search_history = true;
    std::vector<std::string> indexed_dirs;
    std::vector<std::string> excluded_dirs;
    std::vector<std::string> excluded_paths;
    std::vector<std::string> excluded_extensions;
    bool index_hidden_files = false;
    bool index_file_contents = true;
    int max_content_file_kb = 256;
    int max_indexed_files = 120000;
    bool enable_plocate_fallback = true;
    bool enable_clipboard_history = true;
    int max_clipboard_items = 200;
    bool enable_web_search = true;
    std::string web_search_url = kDefaultWebSearchUrl;
    bool enable_dictionary_online = true;
    bool enable_reef_apps = true;
    // What Enter does with an AppImage: "open" it or "ask" every time.
    std::string appimage_action = "open";
    // The light of the window that asks about an AppImage: the colours of the
    // "wallpaper", "white" or "none", which leaves the movement and the blur.
    std::string opening_light = "wallpaper";
    // The sound of that window.
    bool opening_sound = true;
    // The sounds of the search when it expands, collapses or changes.
    bool morph_sounds = true;
    // New versions: "auto" installs them, "download" downloads and asks, and
    // "off" does not look for them.
    std::string updates = "download";
    // Remembered by Ctrl+L (not shown in Settings UI).
    std::string apps_view_mode = "grid";
    int max_results_per_category = 6;

    SearchConfig();

    std::vector<ConfigIssue> validate() const;
    static SearchConfig load(const fs::path& path = {});
    // Validates before writing; throws ValueError if invalid. Writes atomically
    // with 0600 permissions and saves a `.bak` copy when the previous file is valid JSON.
    void save(const fs::path& path = {}) const;

    static bool is_corrupt_json(const fs::path& path = {});
    static bool has_valid_backup(const fs::path& path = {});
    static bool restore_backup(const fs::path& path = {});

    bool is_path_excluded(const fs::path& path) const;
};

class UsageStateStore
{
public:
    explicit UsageStateStore(const fs::path& db_path = {});
    ~UsageStateStore();
    UsageStateStore(const UsageStateStore&) = delete;
    UsageStateStore& operator=(const UsageStateStore&) = delete;

    std::map<std::string, std::string, std::less<>> quick_keys() const;
    // Throws ValueError for aliases that are not 1-8 ASCII letters or that
    // are already assigned to another action.
    void assign_key(const std::string& action, const std::string& alias);

    // `now` defaults to time.time(); tests pass a fixed value to stand in for
    // patching time.localtime in the Python suite.
    void record_use(const std::string& item_id, const std::string& category,
                    std::optional<double> now = std::nullopt);
    std::map<std::string, double, std::less<>> get_frecency_scores(
        bool contextual = false, std::optional<double> now = std::nullopt) const;

    void record_query(const std::string& query);
    std::vector<std::string> get_recent_queries(int limit = 20) const;
    void clear_frecency();
    void clear_search_history();
    std::string get_meta(const std::string& key, const std::string& fallback = "") const;
    void set_meta(const std::string& key, const std::string& value);

    // AppImages that may be opened, by path, with the identity that each file
    // had when the user allowed it (appimage_launch.h).
    std::map<std::string, std::string, std::less<>> allowed_appimages() const;
    void allow_appimage(const std::string& path, const std::string& identity);
    void forget_appimage(const std::string& path);
    void forget_appimages();

private:
    fs::path m_path;
    void init_db();
};

} // namespace search_core
