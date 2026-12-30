#include "config.h"

#include "identity.h"
#include "errors.h"
#include "i18n.h"
#include "sqlite.h"
#include "text.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <unordered_set>

namespace search_core {
namespace {

constexpr auto quick_keys_schema = "CREATE TABLE IF NOT EXISTS quick_keys (action TEXT PRIMARY KEY, alias TEXT UNIQUE)";
constexpr auto app_periods_schema = R"(
                CREATE TABLE IF NOT EXISTS app_periods (
                    item_id TEXT NOT NULL, period INTEGER NOT NULL,
                    uses INTEGER NOT NULL, last_used REAL NOT NULL,
                    PRIMARY KEY (item_id, period)
                )
            )";
constexpr auto frecency_schema = R"(
                CREATE TABLE IF NOT EXISTS frecency (
                    item_id TEXT PRIMARY KEY,
                    category TEXT NOT NULL,
                    use_count INTEGER NOT NULL DEFAULT 0,
                    last_used REAL NOT NULL DEFAULT 0
                )
            )";
constexpr auto search_history_schema = R"(
                CREATE TABLE IF NOT EXISTS search_history (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    query TEXT UNIQUE NOT NULL,
                    last_used REAL NOT NULL
                )
            )";
constexpr auto meta_schema = R"(
                CREATE TABLE IF NOT EXISTS meta (
                    key TEXT PRIMARY KEY,
                    value TEXT NOT NULL
                )
            )";

constexpr auto appimages_schema =
    "CREATE TABLE IF NOT EXISTS allowed_appimages (path TEXT PRIMARY KEY, identity TEXT NOT NULL)";

Database open_database(const fs::path& path, double timeout)
{
    Database database = Database::open(path.string(), timeout);
    database.exec("PRAGMA journal_mode=WAL;");
    return database;
}

double current_time()
{
    struct timespec now {};
    clock_gettime(CLOCK_REALTIME, &now);
    return static_cast<double>(now.tv_sec) + static_cast<double>(now.tv_nsec) * 1e-9;
}

int local_hour(double at)
{
    const std::time_t seconds = static_cast<std::time_t>(at);
    struct tm parts {};
    localtime_r(&seconds, &parts);
    return parts.tm_hour;
}

// Path.parts: the root component first for absolute paths, "." dropped and
// ".." kept, as pathlib does.
std::vector<std::string> path_parts(std::string_view path)
{
    const std::string normalized = pure_path(path);
    std::vector<std::string> parts;
    if (normalized.empty() || normalized == ".")
        return parts;
    if (normalized.front() == '/')
        parts.emplace_back("/");
    for (const std::string& part : split(normalized, "/")) {
        if (part.empty() || part == ".")
            continue;
        parts.push_back(part);
    }
    return parts;
}

Json config_to_json(const SearchConfig& cfg)
{
    auto list_json = [](const std::vector<std::string>& values) {
        Json array = Json(Json::Array{});
        for (const auto& value : values)
            array.append(value);
        return array;
    };
    Json root = Json::object();
    root.insert("ui_language", cfg.ui_language);
    root.insert("theme", cfg.theme);
    root.insert("visual_style", cfg.visual_style);
    root.insert("blur_strength", cfg.blur_strength);
    root.insert("glass_tint", cfg.glass_tint);
    root.insert("follow_dock_tint", cfg.follow_dock_tint);
    root.insert("position_mode", cfg.position_mode);
    root.insert("position_x", cfg.position_x);
    root.insert("position_y", cfg.position_y);
    root.insert("position_screen", cfg.position_screen);
    root.insert("position_remember", cfg.position_remember);
    root.insert("simulate_answers", cfg.simulate_answers);
    root.insert("save_search_history", cfg.save_search_history);
    root.insert("indexed_dirs", list_json(cfg.indexed_dirs));
    root.insert("excluded_dirs", list_json(cfg.excluded_dirs));
    root.insert("excluded_paths", list_json(cfg.excluded_paths));
    root.insert("excluded_extensions", list_json(cfg.excluded_extensions));
    root.insert("index_hidden_files", cfg.index_hidden_files);
    root.insert("index_file_contents", cfg.index_file_contents);
    root.insert("max_content_file_kb", cfg.max_content_file_kb);
    root.insert("max_indexed_files", cfg.max_indexed_files);
    root.insert("enable_plocate_fallback", cfg.enable_plocate_fallback);
    root.insert("enable_clipboard_history", cfg.enable_clipboard_history);
    root.insert("max_clipboard_items", cfg.max_clipboard_items);
    root.insert("enable_web_search", cfg.enable_web_search);
    root.insert("web_search_url", cfg.web_search_url);
    root.insert("enable_dictionary_online", cfg.enable_dictionary_online);
    root.insert("enable_reef_apps", cfg.enable_reef_apps);
    root.insert("appimage_action", cfg.appimage_action);
    root.insert("opening_light", cfg.opening_light);
    root.insert("opening_sound", cfg.opening_sound);
    root.insert("morph_sounds", cfg.morph_sounds);
    root.insert("updates", cfg.updates);
    root.insert("apps_view_mode", cfg.apps_view_mode);
    root.insert("max_results_per_category", cfg.max_results_per_category);
    return root;
}

void assign_field(SearchConfig& cfg, const std::string& key, const Json& value)
{
    auto set_string = [&](std::string& field) {
        if (value.isString())
            field = value.toString();
    };
    auto set_bool = [&](bool& field) {
        if (value.isBool())
            field = value.toBool();
    };
    auto set_clamped_int = [&](int& field, int lo, int hi) {
        if (value.isNumber())
            field = std::clamp(static_cast<int>(value.toInt()), lo, hi);
    };
    auto set_part = [&](double& field) {
        if (value.isNumber() && std::isfinite(value.toDouble()))
            field = std::clamp(value.toDouble(), 0.0, 1.0);
    };
    auto set_list = [&](std::vector<std::string>& field) {
        if (value.isArray())
            field = json_string_list(value);
    };

    if (key == "ui_language") {
        set_string(cfg.ui_language);
        if (std::ranges::find(ui_languages(), cfg.ui_language) == ui_languages().end())
            cfg.ui_language = kSystemLanguage;
    } else if (key == "theme") {
        set_string(cfg.theme);
        if (cfg.theme != "auto" && cfg.theme != "dark" && cfg.theme != "light")
            cfg.theme = "auto";
    } else if (key == "visual_style") {
        set_string(cfg.visual_style);
        if (cfg.visual_style != "golden-gate" && cfg.visual_style != "classic")
            cfg.visual_style = "golden-gate";
    } else if (key == "blur_strength") {
        set_clamped_int(cfg.blur_strength, SearchConfig::kMinBlurStrength, SearchConfig::kMaxBlurStrength);
    } else if (key == "glass_tint") {
        set_clamped_int(cfg.glass_tint, SearchConfig::kMinGlassTint, SearchConfig::kMaxGlassTint);
    } else if (key == "follow_dock_tint") {
        set_bool(cfg.follow_dock_tint);
    } else if (key == "position_mode") {
        set_string(cfg.position_mode);
        if (cfg.position_mode != "free")
            cfg.position_mode = "grid";
    } else if (key == "position_x") {
        set_part(cfg.position_x);
    } else if (key == "position_y") {
        set_part(cfg.position_y);
    } else if (key == "position_screen") {
        set_string(cfg.position_screen);
        if (cfg.position_screen.size() > 64)
            cfg.position_screen.clear();
    } else if (key == "position_remember") {
        set_bool(cfg.position_remember);
    } else if (key == "simulate_answers") {
        set_bool(cfg.simulate_answers);
    } else if (key == "save_search_history") {
        set_bool(cfg.save_search_history);
    } else if (key == "indexed_dirs") {
        set_list(cfg.indexed_dirs);
    } else if (key == "excluded_dirs") {
        set_list(cfg.excluded_dirs);
    } else if (key == "excluded_paths") {
        set_list(cfg.excluded_paths);
    } else if (key == "excluded_extensions") {
        set_list(cfg.excluded_extensions);
    } else if (key == "index_hidden_files") {
        set_bool(cfg.index_hidden_files);
    } else if (key == "index_file_contents") {
        set_bool(cfg.index_file_contents);
    } else if (key == "max_content_file_kb") {
        set_clamped_int(cfg.max_content_file_kb, SearchConfig::kMinContentFileKb, SearchConfig::kMaxContentFileKb);
    } else if (key == "max_indexed_files") {
        set_clamped_int(cfg.max_indexed_files, SearchConfig::kMinIndexedFiles, SearchConfig::kMaxIndexedFiles);
    } else if (key == "enable_plocate_fallback") {
        set_bool(cfg.enable_plocate_fallback);
    } else if (key == "enable_clipboard_history") {
        set_bool(cfg.enable_clipboard_history);
    } else if (key == "max_clipboard_items") {
        set_clamped_int(cfg.max_clipboard_items, SearchConfig::kMinClipboardItems, SearchConfig::kMaxClipboardItems);
    } else if (key == "enable_web_search") {
        set_bool(cfg.enable_web_search);
    } else if (key == "web_search_url") {
        if (value.isString() && is_valid_url_template(value.toString()))
            cfg.web_search_url = strip(value.toString());
    } else if (key == "enable_dictionary_online") {
        set_bool(cfg.enable_dictionary_online);
    } else if (key == "opening_sound") {
        set_bool(cfg.opening_sound);
    } else if (key == "morph_sounds") {
        set_bool(cfg.morph_sounds);
    } else if (key == "enable_reef_apps") {
        set_bool(cfg.enable_reef_apps);
    } else if (key == "appimage_action") {
        set_string(cfg.appimage_action);
        if (cfg.appimage_action != "open" && cfg.appimage_action != "ask")
            cfg.appimage_action = "open";
    } else if (key == "opening_light") {
        set_string(cfg.opening_light);
        if (cfg.opening_light != "white" && cfg.opening_light != "none")
            cfg.opening_light = "wallpaper";
    } else if (key == "updates") {
        set_string(cfg.updates);
        if (cfg.updates != "auto" && cfg.updates != "off")
            cfg.updates = "download";
    } else if (key == "apps_view_mode") {
        set_string(cfg.apps_view_mode);
        if (cfg.apps_view_mode != "grid" && cfg.apps_view_mode != "list")
            cfg.apps_view_mode = "grid";
    } else if (key == "max_results_per_category") {
        set_clamped_int(cfg.max_results_per_category, SearchConfig::kMinResultsPerCategory,
                        SearchConfig::kMaxResultsPerCategory);
    }
    // Legacy keys (surface_effect, language, show_preview_pane, window_width,
    // window_height) are intentionally ignored on load for compatibility.
}

bool ascii_alpha(std::string_view text)
{
    if (text.empty())
        return false;
    for (const unsigned char c : text) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
            return false;
    }
    return true;
}

} // namespace

bool is_valid_url_template(std::string_view url_raw)
{
    const std::string url = strip(url_raw);
    if (url.empty() || url.size() > 1024)
        return false;
    if (!starts_with(url, "https://") && !starts_with(url, "http://"))
        return false;
    const size_t scheme_end = url.find("://") + 3;
    if (scheme_end >= url.size())
        return false;
    const size_t path_start = url.find_first_of("/?#", scheme_end);
    const std::string_view host = std::string_view(url).substr(
        scheme_end, path_start == std::string_view::npos ? std::string_view::npos : path_start - scheme_end);
    if (host.empty())
        return false;
    for (const unsigned char c : url) {
        if (c <= 0x20 || c == 0x7f)
            return false;
    }
    return url.find("{query}") != std::string::npos;
}

const std::vector<std::string> kDefaultExcludedDirs = {
    ".git", ".hg", ".svn", "node_modules", "__pycache__", ".venv", "venv", ".cache",
    ".local", ".config", ".npm", ".cargo", ".gradle", ".mozilla", ".minecraft",
    "plugins", "logs", "crash-reports", "target/debug", "target/release", ".snapshots",
};

const std::vector<std::string> kDefaultExcludedExtensions = {
    ".o", ".pyc", ".pyo", ".so", ".a", ".class", ".tmp", ".swp", ".lock", ".db",
    ".db-wal", ".db-shm", ".sqlite", ".sqlite-wal", ".sqlite-shm", ".wal", ".shm",
    ".journal", ".jar", ".dat", ".mca", ".pak", ".log",
};

fs::path config_dir() { return xdg_config_home() / kPackage; }
fs::path data_dir() { return xdg_data_home() / kPackage; }
fs::path cache_dir() { return xdg_cache_home() / kPackage; }
fs::path config_file() { return config_dir() / "config.json"; }
fs::path index_db_file() { return data_dir() / "index.db"; }
fs::path clipboard_db_file() { return data_dir() / "clipboard.db"; }
fs::path state_db_file() { return data_dir() / "state.db"; }

bool ensure_private_storage()
{
    bool ok = true;
    for (const fs::path& directory : {config_dir(), data_dir(), cache_dir()}) {
        ok = make_private_dir(directory) && ok;
        std::error_code error;
        for (fs::directory_iterator entry(directory, error), end; !error && entry != end;
             entry.increment(error))
            make_file_private(entry->path());
    }
    return ok;
}

std::vector<std::string> default_indexed_dirs()
{
    static constexpr std::array<std::string_view, 6> kKeys = {
        "XDG_DESKTOP_DIR",
        "XDG_DOCUMENTS_DIR",
        "XDG_DOWNLOAD_DIR",
        "XDG_PICTURES_DIR",
        "XDG_MUSIC_DIR",
        "XDG_VIDEOS_DIR",
    };

    const std::string home = home_directory();
    const fs::path dirs_file = xdg_config_home() / "user-dirs.dirs";
    std::vector<std::string> result;
    auto push_unique = [&](std::string path) {
        while (path.size() > 1 && path.back() == '/')
            path.pop_back();
        if (path.empty() || path == home)
            return;
        const fs::path p(path);
        if (!p.is_absolute() || !path_is_dir(p))
            return;
        if (std::ranges::find(result, path) == result.end())
            result.push_back(std::move(path));
    };

    if (const auto contents = read_file(dirs_file)) {
        std::map<std::string, std::string, std::less<>> found;
        for (const std::string& raw_line : splitlines(*contents)) {
            const std::string line = strip(raw_line);
            if (line.empty() || line.front() == '#')
                continue;
            const size_t eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            const std::string key = strip(line.substr(0, eq));
            std::string val = strip(line.substr(eq + 1));
            if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') || (val.front() == '\'' && val.back() == '\'')))
                val = val.substr(1, val.size() - 2);
            if (starts_with(val, "$HOME/"))
                val = home + val.substr(5);
            else if (starts_with(val, "${HOME}/"))
                val = home + val.substr(7);
            else if (val == "$HOME" || val == "${HOME}")
                val = home;
            else
                val = expand_user(val);
            found[key] = std::move(val);
        }
        for (const std::string_view key : kKeys) {
            if (const auto it = found.find(key); it != found.end())
                push_unique(it->second);
        }
    }

    if (result.empty())
        result.push_back(home);
    return result;
}

SearchConfig::SearchConfig()
    : indexed_dirs(default_indexed_dirs())
    , excluded_dirs(kDefaultExcludedDirs)
    , excluded_extensions(kDefaultExcludedExtensions)
{
}

std::vector<ConfigIssue> SearchConfig::validate() const
{
    std::vector<ConfigIssue> issues;
    const auto between = [](int low, int high) {
        return format(tr("Use a value between {min} and {max}."),
                      {{"min", format_integer(low)}, {"max", format_integer(high)}});
    };
    if (ui_language != kSystemLanguage && std::ranges::find(ui_languages(), ui_language) == ui_languages().end())
        issues.push_back({"ui_language", tr("Choose one of the languages in the list.")});
    if (theme != "auto" && theme != "dark" && theme != "light")
        issues.push_back({"theme", tr("Choose System, Dark or Light.")});
    if (visual_style != "golden-gate" && visual_style != "classic")
        issues.push_back({"visual_style", tr("Invalid visual style.")});
    if (apps_view_mode != "grid" && apps_view_mode != "list")
        issues.push_back({"apps_view_mode", tr("Invalid view mode.")});
    if (blur_strength < kMinBlurStrength || blur_strength > kMaxBlurStrength)
        issues.push_back({"blur_strength", between(kMinBlurStrength, kMaxBlurStrength)});
    if (glass_tint < kMinGlassTint || glass_tint > kMaxGlassTint)
        issues.push_back({"glass_tint", between(kMinGlassTint, kMaxGlassTint)});
    if (max_results_per_category < kMinResultsPerCategory || max_results_per_category > kMaxResultsPerCategory)
        issues.push_back({"max_results_per_category", between(kMinResultsPerCategory, kMaxResultsPerCategory)});
    if (max_content_file_kb < kMinContentFileKb || max_content_file_kb > kMaxContentFileKb)
        issues.push_back({"max_content_file_kb", between(kMinContentFileKb, kMaxContentFileKb)});
    if (max_indexed_files < kMinIndexedFiles || max_indexed_files > kMaxIndexedFiles)
        issues.push_back({"max_indexed_files", between(kMinIndexedFiles, kMaxIndexedFiles)});
    if (max_clipboard_items < kMinClipboardItems || max_clipboard_items > kMaxClipboardItems)
        issues.push_back({"max_clipboard_items", between(kMinClipboardItems, kMaxClipboardItems)});
    if (!is_valid_url_template(web_search_url))
        issues.push_back({"web_search_url", format(tr("The address must start with https:// or http:// and contain {placeholder}."), {{"placeholder", "{query}"}})});

    std::unordered_set<std::string> seen_dirs;
    for (const std::string& raw : indexed_dirs) {
        const std::string expanded = pure_path(expand_user(strip(raw)));
        if (expanded.empty() || !is_absolute(expanded) || !path_is_dir(fs::path(expanded))) {
            issues.push_back({"indexed_dirs", format(tr("Invalid or missing folder: {folder}"), {{"folder", raw}})});
            break;
        }
        if (!seen_dirs.insert(expanded).second) {
            issues.push_back({"indexed_dirs", format(tr("Repeated folder: {folder}"), {{"folder", raw}})});
            break;
        }
    }
    for (const std::string& raw : excluded_extensions) {
        const std::string ext = lower(strip(raw));
        if (ext.size() < 2 || ext.front() != '.' || ext.find('/') != std::string::npos) {
            issues.push_back({"excluded_extensions", format(tr("Write extensions like .log: {extension}"), {{"extension", raw}})});
            break;
        }
    }
    return issues;
}

SearchConfig SearchConfig::load(const fs::path& path)
{
    const fs::path cfg_path = path.empty() ? config_file() : path;
    SearchConfig cfg;
    if (!path_exists(cfg_path))
        return cfg;
    const auto contents = read_file(cfg_path);
    if (!contents)
        return cfg;
    const auto parsed = Json::parse(*contents);
    if (!parsed || !parsed->isObject())
        return cfg;
    for (const auto& [key, value] : parsed->toObject())
        assign_field(cfg, key, value);
    if (cfg.indexed_dirs.empty())
        cfg.indexed_dirs = default_indexed_dirs();
    return cfg;
}

void SearchConfig::save(const fs::path& path) const
{
    const auto issues = validate();
    if (!issues.empty())
        throw ValueError(issues.front().message);

    const fs::path cfg_path = path.empty() ? config_file() : path;
    std::optional<std::string> previous_valid;
    if (path_exists(cfg_path)) {
        if (const auto contents = read_file(cfg_path)) {
            if (const auto parsed = Json::parse(*contents); parsed && parsed->isObject())
                previous_valid = *contents;
        }
    }
    const std::string payload = json_dump_python(config_to_json(*this), 2) + "\n";
    const auto mode = fs::perms::owner_read | fs::perms::owner_write;
    const std::optional<std::string_view> backup_view =
        previous_valid ? std::optional<std::string_view>(*previous_valid) : std::nullopt;
    if (!write_file_atomic(cfg_path, payload, mode, backup_view))
        throw std::runtime_error(format(tr("The preferences could not be saved to {path}"), {{"path", cfg_path.string()}}));
}

bool SearchConfig::is_corrupt_json(const fs::path& path)
{
    const fs::path cfg_path = path.empty() ? config_file() : path;
    if (!path_exists(cfg_path))
        return false;
    const auto contents = read_file(cfg_path);
    if (!contents)
        return true;
    const auto parsed = Json::parse(*contents);
    return !parsed || !parsed->isObject();
}

bool SearchConfig::has_valid_backup(const fs::path& path)
{
    fs::path backup = path.empty() ? config_file() : path;
    backup += ".bak";
    if (!path_exists(backup))
        return false;
    const auto contents = read_file(backup);
    if (!contents)
        return false;
    const auto parsed = Json::parse(*contents);
    return parsed && parsed->isObject();
}

bool SearchConfig::restore_backup(const fs::path& path)
{
    const fs::path cfg_path = path.empty() ? config_file() : path;
    fs::path backup = cfg_path;
    backup += ".bak";
    if (!has_valid_backup(cfg_path))
        return false;
    const auto contents = read_file(backup);
    if (!contents)
        return false;
    return write_file_atomic(cfg_path, *contents,
                             fs::perms::owner_read | fs::perms::owner_write, std::nullopt);
}

bool SearchConfig::is_path_excluded(const fs::path& path) const
{
    const std::string path_str = pure_path(path.string());
    for (const std::string& part : path_parts(path_str)) {
        if (!index_hidden_files && starts_with(part, ".") && part != "." && part != "..")
            return true;
        if (std::ranges::find(excluded_dirs, part) != excluded_dirs.end())
            return true;
    }
    for (const std::string& excluded : excluded_dirs) {
        if (excluded.find('/') == std::string::npos)
            continue;
        if (path_str.find("/" + excluded + "/") != std::string::npos)
            return true;
        if (ends_with(path_str, "/" + excluded))
            return true;
    }
    for (const std::string& excluded : excluded_paths) {
        const std::string expanded = expand_user(excluded);
        std::string prefix = expanded;
        while (!prefix.empty() && prefix.back() == '/')
            prefix.pop_back();
        if (path_str == expanded || starts_with(path_str, prefix + "/"))
            return true;
    }
    const std::string suffix = lower(path_suffix(path_str));
    return std::ranges::find(excluded_extensions, suffix) != excluded_extensions.end();
}

UsageStateStore::UsageStateStore(const fs::path& db_path)
    : m_path(db_path.empty() ? state_db_file() : db_path)
{
    make_private_dir(m_path.parent_path());
    init_db();
}

UsageStateStore::~UsageStateStore() = default;

void UsageStateStore::init_db()
{
    Database database = open_database(m_path, 5.0);
    database.exec(quick_keys_schema);
    database.exec(app_periods_schema);
    database.exec(frecency_schema);
    database.exec(search_history_schema);
    database.exec(meta_schema);
    database.exec(appimages_schema);
}

std::map<std::string, std::string, std::less<>> UsageStateStore::quick_keys() const
{
    std::map<std::string, std::string, std::less<>> keys;
    Database database = open_database(m_path, 5.0);
    Statement select = database.prepare("SELECT action, alias FROM quick_keys");
    while (select.step())
        keys[select.column_text(0)] = select.column_text(1);
    return keys;
}

void UsageStateStore::assign_key(const std::string& action, const std::string& alias_text)
{
    const std::string alias = lower(strip(alias_text));
    if (!alias.empty() && !(ascii_alpha(alias) && (cp_length(alias) <= 8)))
        throw ValueError(tr("Use 1 to 8 letters (a–z)"));
    Database database = open_database(m_path, 5.0);
    if (alias.empty()) {
        Statement remove = database.prepare("DELETE FROM quick_keys WHERE action=?");
        remove.bind(1, action);
        remove.step();
        return;
    }
    Statement insert = database.prepare(
        "INSERT INTO quick_keys VALUES (?,?) ON CONFLICT(action) DO UPDATE SET alias=excluded.alias");
    insert.bind(1, action);
    insert.bind(2, alias);
    try {
        insert.step();
    } catch (const SqliteError&) {
        throw ValueError(tr("Another action already uses this key"));
    }
}

void UsageStateStore::record_use(const std::string& item_id, const std::string& category, std::optional<double> now)
{
    const double at = now.value_or(current_time());
    Database database = open_database(m_path, 5.0);
    if (starts_with(item_id, "app:")) {
        Statement period = database.prepare(R"(
                    INSERT INTO app_periods VALUES (?, ?, 1, ?)
                    ON CONFLICT(item_id, period) DO UPDATE SET
                        uses = min(uses + 1, 20), last_used = excluded.last_used
                )");
        period.bind(1, item_id);
        period.bind(2, static_cast<int64_t>(local_hour(at) / 6));
        period.bind(3, at);
        period.step();
    }
    Statement insert = database.prepare(R"(
                INSERT INTO frecency(item_id, category, use_count, last_used)
                VALUES (?, ?, 1, ?)
                ON CONFLICT(item_id) DO UPDATE SET
                    use_count = use_count + 1,
                    last_used = excluded.last_used
                )");
    insert.bind(1, item_id);
    insert.bind(2, category);
    insert.bind(3, at);
    insert.step();
}

std::map<std::string, double, std::less<>> UsageStateStore::get_frecency_scores(bool contextual, std::optional<double> now) const
{
    const double at = now.value_or(current_time());
    std::map<std::string, double, std::less<>> scores;
    try {
        Database database = open_database(m_path, 5.0);
        {
            Statement select = database.prepare("SELECT item_id, use_count, last_used FROM frecency");
            while (select.step()) {
                const std::string item_id = select.column_text(0);
                const double use_count = static_cast<double>(select.column_int(1));
                const double last_used = select.column_double(2);
                const double age_hours = std::max(0.1, (at - last_used) / 3600.0);
                const double recency_weight = 1.0 / (1.0 + age_hours / 48.0);
                scores[item_id] = std::min(40.0, (use_count * 4.0) * (0.5 + recency_weight));
            }
        }
        if (contextual) {
            Statement select = database.prepare("SELECT item_id, uses, last_used FROM app_periods WHERE period=?");
            select.bind(1, static_cast<int64_t>(local_hour(at) / 6));
            while (select.step()) {
                const std::string item_id = select.column_text(0);
                const int64_t uses = select.column_int(1);
                const double last_used = select.column_double(2);
                const double age_days = std::max(0.0, at - last_used) / 86400;
                scores[item_id] += std::min<int64_t>(12, uses * 2) / (1 + age_days / 14);
            }
        }
    } catch (const SqliteError&) {
        return {};
    }
    return scores;
}

void UsageStateStore::record_query(const std::string& query)
{
    const std::string q = strip(query);
    if (cp_length(q) < 2)
        return;
    const double at = current_time();
    Database database = open_database(m_path, 5.0);
    Statement insert = database.prepare(R"(
                INSERT INTO search_history(query, last_used)
                VALUES (?, ?)
                ON CONFLICT(query) DO UPDATE SET last_used = excluded.last_used
                )");
    insert.bind(1, q);
    insert.bind(2, at);
    insert.step();
    database.exec(R"(
                DELETE FROM search_history
                WHERE id NOT IN (
                    SELECT id FROM search_history ORDER BY last_used DESC LIMIT 50
                )
                )");
}

std::vector<std::string> UsageStateStore::get_recent_queries(int limit) const
{
    std::vector<std::string> queries;
    try {
        Database database = open_database(m_path, 5.0);
        Statement select = database.prepare("SELECT query FROM search_history ORDER BY last_used DESC LIMIT ?");
        select.bind(1, static_cast<int64_t>(limit));
        while (select.step())
            queries.push_back(select.column_text(0));
    } catch (const SqliteError&) {
        return {};
    }
    return queries;
}

std::string UsageStateStore::get_meta(const std::string& key, const std::string& fallback) const
{
    try {
        Database database = open_database(m_path, 5.0);
        Statement select = database.prepare("SELECT value FROM meta WHERE key = ?");
        select.bind(1, key);
        if (select.step())
            return select.column_text(0);
    } catch (const SqliteError&) {
    }
    return fallback;
}

void UsageStateStore::set_meta(const std::string& key, const std::string& value)
{
    Database database = open_database(m_path, 5.0);
    Statement upsert = database.prepare(
        "INSERT INTO meta(key, value) VALUES (?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value = excluded.value");
    upsert.bind(1, key);
    upsert.bind(2, value);
    upsert.step();
}

std::map<std::string, std::string, std::less<>> UsageStateStore::allowed_appimages() const
{
    std::map<std::string, std::string, std::less<>> allowed;
    try {
        Database database = open_database(m_path, 5.0);
        Statement select = database.prepare("SELECT path, identity FROM allowed_appimages");
        while (select.step())
            allowed.emplace(select.column_text(0), select.column_text(1));
    } catch (const SqliteError&) {
        allowed.clear(); // asks again
    }
    return allowed;
}

void UsageStateStore::allow_appimage(const std::string& path, const std::string& identity)
{
    Database database = open_database(m_path, 5.0);
    Statement upsert = database.prepare(
        "INSERT INTO allowed_appimages(path, identity) VALUES (?, ?) "
        "ON CONFLICT(path) DO UPDATE SET identity = excluded.identity");
    upsert.bind(1, path);
    upsert.bind(2, identity);
    upsert.step();
}

void UsageStateStore::forget_appimage(const std::string& path)
{
    Database database = open_database(m_path, 5.0);
    Statement remove = database.prepare("DELETE FROM allowed_appimages WHERE path = ?");
    remove.bind(1, path);
    remove.step();
}

void UsageStateStore::forget_appimages()
{
    Database database = open_database(m_path, 5.0);
    database.exec("DELETE FROM allowed_appimages;");
}

void UsageStateStore::clear_frecency()
{
    Database database = open_database(m_path, 5.0);
    database.exec("DELETE FROM frecency;");
    database.exec("DELETE FROM app_periods;");
}

void UsageStateStore::clear_search_history()
{
    Database database = open_database(m_path, 5.0);
    database.exec("DELETE FROM search_history;");
}

} // namespace search_core
