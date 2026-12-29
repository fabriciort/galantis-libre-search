#include "apps.h"

#include "i18n.h"
#include "desktop.h"
#include "plist.h"
#include "text.h"

#include <algorithm>
#include <map>
#include <set>
#include <unordered_set>

namespace search_core {
namespace {

constexpr const char* kOther = trNoop("Other");

struct SectionTags {
    const char* title;
    std::set<std::string, std::less<>> tags;
};

const std::vector<SectionTags>& section_tags()
{
    static const std::vector<SectionTags> sections = {
        {trNoop("Productivity"), {"Office", "Calendar", "Database", "TextEditor", "ProjectManagement"}},
        {trNoop("Creativity"), {"Graphics", "Photography", "AudioVideoEditing", "Publishing"}},
        {trNoop("Information & Reading"), {"News", "Viewer", "Literature", "Dictionary"}},
        {trNoop("Communication"), {"Email", "InstantMessaging", "Chat", "Telephony", "VideoConference"}},
        {trNoop("Internet"), {"Network", "WebBrowser", "FileTransfer"}},
        {trNoop("Music & Video"), {"AudioVideo", "Audio", "Video", "Player"}},
        {trNoop("Development"), {"Development", "IDE", "Debugger"}},
        {trNoop("Education"), {"Education", "Science"}},
        {trNoop("Games"), {"Game"}},
        {trNoop("System"), {"System", "Settings", "Monitor"}},
        {trNoop("Utilities"), {"Utility", "Accessories"}},
    };
    return sections;
}

std::optional<std::string> ini_value(const IniFile& ini, std::string_view section, std::string_view key)
{
    if (const std::string* value = ini.get(section, key))
        return *value;
    return std::nullopt;
}

std::vector<std::pair<fs::path, std::string>> app_directories()
{
    std::vector<std::pair<fs::path, std::string>> dirs;
    const std::string data_dirs = env("XDG_DATA_DIRS").value_or("/usr/local/share:/usr/share");
    for (const std::string& directory : split(data_dirs, ":")) {
        if (!directory.empty())
            dirs.emplace_back(fs::path(directory) / "applications", "xdg");
    }
    const fs::path data_home = xdg_data_home();
    dirs.emplace_back(data_home / "applications", "xdg");
    dirs.emplace_back("/var/lib/flatpak/exports/share/applications", "flatpak");
    dirs.emplace_back(data_home / "flatpak/exports/share/applications", "flatpak");
    dirs.emplace_back("/var/lib/snapd/desktop/applications", "snap");
    return dirs;
}

std::vector<fs::path> reef_bundle_directories()
{
    return {fs::path(home_directory()) / "Applications", fs::path("/Applications"),
            fs::path("/opt/reef/Applications")};
}

// The FreeDesktop category of an Info.plist LSApplicationCategoryType, so that
// bundles are grouped with the other applications. Empty when there is none.
std::string bundle_category(std::string_view type)
{
    constexpr std::string_view prefix = "public.app-category.";
    if (!starts_with(type, prefix))
        return {};
    type.remove_prefix(prefix.size());
    if (type == "games" || ends_with(type, "-games"))
        return "Game";
    static const std::map<std::string_view, const char*> table = {
        {"business", "Office"},           {"developer-tools", "Development"},
        {"education", "Education"},       {"entertainment", "AudioVideo"},
        {"finance", "Office"},            {"graphics-design", "Graphics"},
        {"music", "Audio"},               {"news", "News"},
        {"photography", "Photography"},   {"productivity", "Office"},
        {"reference", "Dictionary"},      {"social-networking", "Chat"},
        {"utilities", "Utility"},         {"video", "Video"},
    };
    const auto found = table.find(type);
    return found == table.end() ? std::string() : found->second;
}

// "Example_Editor-1.2.0-x86_64" is "Example Editor", version "1.2.0".
size_t appimage_version_start(const std::string& file)
{
    const auto digit = [&](size_t at) { return at < file.size() && file[at] >= '0' && file[at] <= '9'; };
    for (size_t at = 1; at < file.size(); ++at) {
        const bool begins = file[at - 1] == '-' || file[at - 1] == '_' || file[at - 1] == ' ';
        const size_t first = file[at] == 'v' ? at + 1 : at;
        size_t end = first;
        while (digit(end))
            ++end;
        if (begins && end > first && end < file.size() && file[end] == '.' && digit(end + 1))
            return at;
    }
    return std::string::npos;
}

std::string appimage_file_version(const std::string& file)
{
    size_t start = appimage_version_start(file);
    if (start == std::string::npos)
        return {};
    if (file[start] == 'v')
        ++start;
    std::string version = file.substr(start, file.find_first_not_of("0123456789.", start) - start);
    while (version.ends_with('.'))
        version.pop_back();
    return version;
}

std::string appimage_file_name(const std::string& file)
{
    std::string name = file.substr(0, appimage_version_start(file));
    for (const std::string_view machine : {"x86_64", "x86-64", "amd64", "aarch64", "arm64"}) {
        if (const size_t at = lower(name).find(machine); at != std::string::npos && at > 0)
            name.resize(at);
    }
    std::ranges::replace(name, '_', ' ');
    while (name.ends_with('-') || name.ends_with(' ') || name.ends_with('.'))
        name.pop_back();
    return name.empty() ? file : name;
}

// Shortcuts written by hand or by an installer often have "example.png", which is
// no name for an icon theme, or the path of a version that is gone. The name of
// the file is then the best guess.
std::string desktop_icon(const std::string& icon)
{
    const bool path = starts_with(icon, "/");
    if (path && path_exists(icon))
        return icon;
    const std::string name = path ? fs::path(icon).filename().string() : icon;
    for (const std::string_view extension : {".png", ".svg", ".xpm"}) {
        if (name.size() > extension.size() && lower(name).ends_with(extension))
            return name.substr(0, name.size() - extension.size());
    }
    return name;
}

// The .icns that the bundle names for itself. The names come from the bundle,
// so they may not lead out of its Resources folder.
std::string bundle_icon(const fs::path& bundle, const std::vector<std::string>& names)
{
    for (std::string name : names) {
        if (name.empty() || name.find('/') != std::string::npos || name.find('\0') != std::string::npos)
            continue;
        if (!ends_with(lower(name), ".icns"))
            name += ".icns";
        const fs::path file = bundle / "Contents" / "Resources" / name;
        if (const auto info = file_status(file); info && info->regular && info->size > 0)
            return file.string();
    }
    return {};
}

bool contains(const std::set<std::string, std::less<>>& set, const std::vector<std::string>& values)
{
    for (const auto& value : values) {
        if (set.contains(value))
            return true;
    }
    return false;
}

} // namespace

Json AppEntry::to_json() const
{
    Json app = Json::object();
    app.insert("app_id", app_id);
    app.insert("name", name);
    app.insert("generic_name", generic_name);
    app.insert("comment", comment);
    app.insert("exec_cmd", exec_cmd);
    app.insert("icon", icon);
    app.insert("desktop_path", desktop_path);
    Json category_list = Json(Json::Array{});
    for (const auto& category : categories)
        category_list.append(category);
    app.insert("categories", category_list);
    Json keyword_list = Json(Json::Array{});
    for (const auto& keyword : keywords)
        keyword_list.append(keyword);
    app.insert("keywords", keyword_list);
    app.insert("terminal", terminal);
    app.insert("is_settings", is_settings);
    app.insert("source", source);
    Json mime_list = Json(Json::Array{});
    for (const auto& mime : mime_types)
        mime_list.append(mime);
    app.insert("mime_types", mime_list);
    return app;
}

AppEntry AppEntry::from_json(const Json& value)
{
    AppEntry app;
    app.app_id = json_string(value, "app_id");
    app.name = json_string(value, "name");
    app.generic_name = json_string(value, "generic_name");
    app.comment = json_string(value, "comment");
    app.exec_cmd = json_string(value, "exec_cmd");
    app.icon = json_string(value, "icon");
    app.desktop_path = json_string(value, "desktop_path");
    if (value.contains("categories"))
        app.categories = json_string_list(value["categories"]);
    if (value.contains("keywords"))
        app.keywords = json_string_list(value["keywords"]);
    app.terminal = value.contains("terminal") && value["terminal"].toBool();
    app.is_settings = value.contains("is_settings") && value["is_settings"].toBool();
    app.source = json_string(value, "source", "xdg");
    if (value.contains("mime_types"))
        app.mime_types = json_string_list(value["mime_types"]);
    return app;
}

Json BrowseSection::to_json() const
{
    Json section = Json::object();
    section.insert("title", title);
    Json list = Json(Json::Array{});
    for (const size_t index : items)
        list.append(static_cast<int64_t>(index));
    section.insert("items", list);
    if (suggested)
        section.insert("suggested", true);
    return section;
}

std::vector<BrowseSection> browse_sections(const std::vector<Json>& app_payloads)
{
    std::map<std::string, std::vector<size_t>, std::less<>> buckets;
    for (size_t index = 0; index < app_payloads.size(); ++index) {
        std::vector<std::string> categories;
        if (app_payloads[index].contains("categories"))
            categories = json_string_list(app_payloads[index]["categories"]);
        std::string section = kOther;
        for (const auto& candidate : section_tags()) {
            if (contains(candidate.tags, categories)) {
                section = candidate.title;
                break;
            }
        }
        buckets[section].push_back(index);
    }
    std::vector<BrowseSection> sections;
    if (app_payloads.size() > 5) {
        BrowseSection suggestions;
        suggestions.title = tr("Suggestions");
        suggestions.suggested = true;
        for (size_t index = 0; index < std::min<size_t>(15, app_payloads.size()); ++index)
            suggestions.items.push_back(index);
        sections.push_back(std::move(suggestions));
    }
    std::vector<std::string> order;
    for (const auto& section : section_tags())
        order.emplace_back(section.title);
    order.emplace_back(kOther);
    for (const auto& title : order) {
        const auto bucket = buckets.find(title);
        if (bucket != buckets.end())
            sections.push_back(BrowseSection{tr(title.c_str()), bucket->second});
    }
    return sections;
}

std::optional<AppEntry> parse_desktop_file(const fs::path& path, const std::string& source)
{
    const auto contents = read_file(path);
    if (!contents)
        return std::nullopt;
    // configparser reads with encoding="utf-8" and strict decoding.
    if (utf8_sanitize(*contents, false).size() != contents->size())
        return std::nullopt;
    const auto ini = IniFile::parse(*contents);
    if (!ini || !ini->has_section("Desktop Entry"))
        return std::nullopt;
    auto get = [&](std::string_view key, std::string_view fallback = {}) {
        return ini_value(*ini, "Desktop Entry", key).value_or(std::string(fallback));
    };
    const std::string type = strip(get("Type"));
    if (type != "Application")
        return std::nullopt;
    if (lower(strip(get("NoDisplay", "false"))) == "true")
        return std::nullopt;
    if (lower(strip(get("Hidden", "false"))) == "true")
        return std::nullopt;

    const std::string lang = content_language();
    const std::string short_lang = split(lang, "_")[0];
    auto localized = [&](std::string_view field) {
        const std::string with_lang = get(std::string(field) + "[" + lang + "]");
        if (!with_lang.empty())
            return with_lang;
        const std::string with_short = get(std::string(field) + "[" + short_lang + "]");
        if (!with_short.empty())
            return with_short;
        return get(field);
    };
    std::string name = strip(localized("Name"));
    if (name.empty())
        name = path_stem(path.string());
    const std::string generic_name = strip(localized("GenericName"));
    const std::string comment = strip(localized("Comment"));
    const std::string exec_cmd = strip(get("Exec"));
    if (exec_cmd.empty())
        return std::nullopt;
    const std::string icon = desktop_icon(strip(get("Icon")));

    std::vector<std::string> categories;
    for (const std::string& category : split(get("Categories"), ";")) {
        if (!strip(category).empty())
            categories.push_back(strip(category));
    }
    std::vector<std::string> keywords;
    const auto add_keyword = [&](const std::string& text) {
        const std::string keyword = strip(text);
        if (!keyword.empty() && keyword != name && std::ranges::find(keywords, keyword) == keywords.end())
            keywords.push_back(keyword);
    };
    for (const std::string& keyword : split(localized("Keywords"), ";"))
        add_keyword(keyword);
    // The words of the other languages keep working after a change: "Files" and
    // "Arquivos" are the same application.
    for (const std::string& language : ui_languages()) {
        const std::string suffix = language == "en_US" ? std::string() : "[" + language + "]";
        add_keyword(get("Name" + suffix));
        for (const std::string& keyword : split(get("Keywords" + suffix), ";"))
            add_keyword(keyword);
    }
    const bool terminal = lower(strip(get("Terminal", "false"))) == "true";
    const bool has_settings = std::ranges::find(categories, "Settings") != categories.end();
    const bool has_system = std::ranges::find(categories, "System") != categories.end();
    const bool is_settings = has_settings || (has_system && lower(name).find("settings") != std::string::npos);

    std::string detected_source = source;
    if (lower(exec_cmd).find("reef") != std::string::npos
        || starts_with(lower(path.filename().string()), "reef-"))
        detected_source = "reef";

    AppEntry app;
    app.app_id = path.filename().string();
    app.name = name;
    app.generic_name = generic_name;
    app.comment = comment;
    app.exec_cmd = exec_cmd;
    app.icon = icon;
    app.desktop_path = path.string();
    app.categories = std::move(categories);
    app.keywords = std::move(keywords);
    app.terminal = terminal;
    app.is_settings = is_settings;
    app.source = detected_source;
    for (const std::string& mime : split(get("MimeType"), ";")) {
        if (!mime.empty())
            app.mime_types.push_back(mime);
    }
    return app;
}

std::vector<AppEntry> discover_reef_bundles(const std::vector<fs::path>& folders)
{
    std::vector<AppEntry> entries;
    const auto reef_bin = which("reef").value_or(which("reef-run").value_or(""));
    for (const fs::path& base : folders.empty() ? reef_bundle_directories() : folders) {
        if (!path_is_dir(base))
            continue;
        std::error_code error;
        fs::directory_iterator iterator(base, error);
        if (error)
            continue;
        for (const fs::directory_entry& item : iterator) {
            const std::string bundle_name = item.path().filename().string();
            if (!ends_with(bundle_name, ".app") || !item.is_directory(error))
                continue;
            const fs::path bundle = item.path();
            const fs::path plist_path = bundle / "Contents" / "Info.plist";
            if (!path_exists(plist_path) || path_is_dir(plist_path))
                continue;
            const auto info = read_plist(plist_path);
            if (!info)
                continue;
            auto lookup = [&](const char* key) {
                const auto found = info->find(key);
                return found == info->end() ? std::string() : found->second;
            };
            std::string stem = path_stem(bundle.string());
            std::string name = lookup("CFBundleDisplayName");
            if (name.empty())
                name = lookup("CFBundleName");
            if (name.empty())
                name = stem;
            std::string bundle_id = lookup("CFBundleIdentifier");
            if (bundle_id.empty())
                bundle_id = bundle_name;
            const std::string version = lookup("CFBundleShortVersionString");
            const std::string quoted = shlex_quote(bundle.string());
            const std::string exec_cmd = !reef_bin.empty() ? reef_bin + " " + quoted : "xdg-open " + quoted;

            AppEntry app;
            app.app_id = "reef:" + bundle_id;
            app.name = name;
            app.generic_name = tr("macOS application");
            app.comment = version.empty()
                ? app.generic_name
                : format(tr("macOS application · Version {version}"), {{"version", version}});
            app.exec_cmd = exec_cmd;
            app.icon = "application-x-executable";
            app.icon_source = bundle_icon(bundle, {lookup("CFBundleIconFile"), lookup("CFBundleIconName"), "AppIcon"});
            app.desktop_path = bundle.string();
            app.categories = {"Reef", "macOS"};
            if (std::string category = bundle_category(lookup("LSApplicationCategoryType")); !category.empty())
                app.categories.push_back(std::move(category));
            app.keywords = {"mac", "macos", "reef", stem};
            for (const std::string& word : split(lookup("MDItemKeywords"), ",")) {
                if (std::string keyword = strip(word); !keyword.empty())
                    app.keywords.push_back(std::move(keyword));
            }
            app.source = "reef";
            entries.push_back(std::move(app));
        }
    }
    return entries;
}

std::vector<AppEntry> discover_applications(bool include_reef)
{
    std::vector<std::pair<std::string, AppEntry>> by_id;
    auto index_of = [&](const std::string& id) -> std::optional<size_t> {
        for (size_t i = 0; i < by_id.size(); ++i) {
            if (by_id[i].first == id)
                return i;
        }
        return std::nullopt;
    };
    for (const auto& [directory, source] : app_directories()) {
        if (!path_is_dir(directory))
            continue;
        std::error_code error;
        fs::recursive_directory_iterator iterator(directory, fs::directory_options::skip_permission_denied, error);
        const fs::recursive_directory_iterator end;
        while (!error && iterator != end) {
            const fs::directory_entry& entry = *iterator;
            std::error_code type_error;
            if (entry.is_regular_file(type_error) && entry.path().extension() == ".desktop") {
                if (auto app = parse_desktop_file(entry.path(), source)) {
                    // A user-local .desktop overrides the system one with the same name.
                    if (const auto at = index_of(app->app_id))
                        by_id[*at].second = std::move(*app);
                    else
                        by_id.emplace_back(app->app_id, std::move(*app));
                }
            }
            iterator.increment(error);
        }
    }

    if (include_reef) {
        for (AppEntry& reef_app : discover_reef_bundles()) {
            if (const auto at = index_of(reef_app.app_id))
                continue;
            by_id.emplace_back(reef_app.app_id, std::move(reef_app));
        }
    }

    std::vector<AppEntry> apps;
    apps.reserve(by_id.size());
    for (auto& [id, app] : by_id)
        apps.push_back(std::move(app));
    sort_by_name(apps);
    return apps;
}

std::string shlex_quote(std::string_view text)
{
    bool safe = !text.empty();
    for (const unsigned char c : text) {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
            || c == '_' || c == '@' || c == '%' || c == '+' || c == '=' || c == ':' || c == ',' || c == '.'
            || c == '/' || c == '-';
        if (!allowed) {
            safe = false;
            break;
        }
    }
    if (safe)
        return std::string(text);
    std::string out = "'";
    for (const char c : text) {
        if (c == '\'')
            out += "'\"'\"'";
        else
            out += c;
    }
    out += '\'';
    return out;
}

std::optional<std::vector<std::string>> shlex_split(std::string_view text)
{
    std::vector<std::string> words;
    std::string current;
    bool in_word = false;
    size_t at = 0;
    while (at < text.size()) {
        const char c = text[at];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') {
            if (in_word) {
                words.push_back(current);
                current.clear();
                in_word = false;
            }
            ++at;
            continue;
        }
        in_word = true;
        if (c == '\'') {
            ++at;
            const size_t end = text.find('\'', at);
            if (end == std::string_view::npos)
                return std::nullopt;
            current.append(text.substr(at, end - at));
            at = end + 1;
        } else if (c == '"') {
            ++at;
            bool closed = false;
            while (at < text.size()) {
                const char inside = text[at];
                if (inside == '"') {
                    ++at;
                    closed = true;
                    break;
                }
                if (inside == '\\' && at + 1 < text.size()
                    && (text[at + 1] == '"' || text[at + 1] == '\\' || text[at + 1] == '$'
                        || text[at + 1] == '`' || text[at + 1] == '\n')) {
                    if (text[at + 1] != '\n')
                        current += text[at + 1];
                    at += 2;
                    continue;
                }
                current += inside;
                ++at;
            }
            if (!closed)
                return std::nullopt;
        } else if (c == '\\') {
            ++at;
            if (at >= text.size())
                continue;
            if (text[at] != '\n')
                current += text[at];
            ++at;
        } else {
            current += c;
            ++at;
        }
    }
    if (in_word)
        words.push_back(current);
    return words;
}

void sort_by_name(std::vector<AppEntry>& apps)
{
    std::ranges::stable_sort(apps, {}, [](const AppEntry& app) { return lower(app.name); });
}

std::vector<std::string> loose_appimages(const fs::path& home)
{
    std::vector<std::string> paths;
    for (const fs::path& folder : {home, home / "Applications", home / "AppImages"}) {
        std::error_code error;
        for (const fs::directory_entry& entry : fs::directory_iterator(folder, error)) {
            if (lower(entry.path().extension().string()) == ".appimage")
                paths.push_back(entry.path().string());
        }
    }
    return paths;
}

std::vector<AppEntry> appimage_entries(const std::vector<std::string>& paths, const std::vector<AppEntry>& apps)
{
    if (paths.empty())
        return {};
    std::unordered_set<std::string> known;
    for (const AppEntry& app : apps) {
        for (const std::string& word : shlex_split(app.exec_cmd).value_or(split_ws(app.exec_cmd))) {
            if (!starts_with(word, "/"))
                continue;
            known.insert(word);
            // The shortcut may run it through a link.
            std::error_code error;
            if (const fs::path real = fs::canonical(word, error); !error)
                known.insert(real.string());
        }
    }
    std::vector<AppEntry> entries;
    for (const std::string& path : paths) {
        if (!known.insert(path).second)
            continue;
        AppEntry app;
        app.app_id = "appimage:" + path;
        app.icon = "application-vnd.appimage";
        app.icon_source = path;
        app.desktop_path = path;
        app.source = "appimage";
        entries.push_back(std::move(app));
    }
    return entries;
}

void describe_appimage(AppEntry& app, const fs::path& shortcut)
{
    constexpr size_t kMaxName = 100;
    constexpr size_t kMaxVersion = 40;
    const std::string file = path_stem(app.desktop_path);
    std::string version;
    if (const auto entry = parse_desktop_file(shortcut, "appimage")) {
        app.name = cp_slice(entry->name, 0, kMaxName);
        app.generic_name = entry->generic_name.empty() ? entry->comment : entry->generic_name;
        app.comment = entry->comment;
        app.categories = entry->categories;
        app.keywords = entry->keywords;
        const auto ini = IniFile::parse(read_file(shortcut).value_or(""));
        version = ini ? strip(ini_value(*ini, "Desktop Entry", "X-AppImage-Version").value_or("")) : "";
        // Without a name, the parser gives the one of the file it read.
        if (app.name == path_stem(shortcut.string()))
            app.name.clear();
    }
    if (app.name.empty())
        app.name = appimage_file_name(file);
    if (version.empty())
        version = appimage_file_version(file);
    version = cp_slice(version, 0, kMaxVersion);
    app.keywords.push_back(file);
    app.keywords.emplace_back("appimage");
    if (!version.empty())
        app.comment = format(tr("AppImage · Version {version}"), {{"version", version}});
    else if (!app.comment.empty())
        app.comment = format(tr("AppImage · {description}"), {{"description", app.comment}});
    else
        app.comment = "AppImage";
}

bool launch_application(const AppEntry& app)
{
    if (ends_with(app.desktop_path, ".desktop") && which("gio")) {
        if (spawn_detached({"gio", "launch", app.desktop_path}))
            return true;
    }

    // Drop the FreeDesktop field codes before running the command line.
    std::string cleaned;
    for (size_t at = 0; at < app.exec_cmd.size(); ++at) {
        if (app.exec_cmd[at] == '%' && at + 1 < app.exec_cmd.size()
            && std::string_view("fFuUdDnNickvm").find(app.exec_cmd[at + 1]) != std::string_view::npos) {
            ++at;
            continue;
        }
        cleaned += app.exec_cmd[at];
    }
    cleaned = strip(cleaned);
    if (cleaned.empty())
        return false;

    Argv argv = shlex_split(cleaned).value_or(split_ws(cleaned));
    if (app.terminal) {
        static constexpr const char* terminals[] = {
            "cutefish-terminal", "x-terminal-emulator", "kgx", "gnome-terminal", "konsole",
            "kitty", "alacritty", "xterm",
        };
        for (const char* terminal : terminals) {
            if (const auto path = which(terminal)) {
                Argv wrapped{*path, "-e"};
                wrapped.insert(wrapped.end(), argv.begin(), argv.end());
                argv = std::move(wrapped);
                break;
            }
        }
    }
    return spawn_detached(argv);
}

} // namespace search_core
