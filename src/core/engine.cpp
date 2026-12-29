#include "engine.h"

#include "dictionary.h"
#include "filters.h"
#include "i18n.h"
#include "platform.h"
#include "text.h"
#include "url.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace search_core {
namespace {

const std::map<std::string_view, const char*>& sources()
{
    static const std::map<std::string_view, const char*> table = {
        {"all", trNoop("All")},         {"apps", trNoop("Applications")}, {"files", trNoop("Files")},
        {"actions", trNoop("Actions")}, {"clipboard", trNoop("History")}, {"settings", trNoop("Settings")},
    };
    return table;
}

bool is_filter_mode(const std::string& mode)
{
    return find_filter(mode) != nullptr;
}

SearchResult make_result(std::string item_id, std::string category, std::string title,
                         std::string subtitle, std::string icon, double score, std::string kind)
{
    SearchResult result;
    result.item_id = std::move(item_id);
    result.category = std::move(category);
    result.title = std::move(title);
    result.subtitle = std::move(subtitle);
    result.icon = std::move(icon);
    result.score = score;
    result.kind = std::move(kind);
    return result;
}

std::pair<std::string, std::string> partition_space(std::string_view text)
{
    const size_t at = text.find(' ');
    if (at == std::string_view::npos)
        return {std::string(text), {}};
    return {std::string(text.substr(0, at)), std::string(text.substr(at + 1))};
}

std::pair<std::string, std::string> partition_colon(std::string_view text)
{
    const size_t at = text.find(':');
    if (at == std::string_view::npos)
        return {std::string(text), {}};
    return {std::string(text.substr(0, at)), std::string(text.substr(at + 1))};
}

// A command typed after "/": its fixed words and the one of the current catalog.
bool command_starts(std::initializer_list<std::string_view> words, std::string_view translated,
                    std::string_view typed)
{
    return translated.starts_with(typed)
        || std::any_of(words.begin(), words.end(),
                       [&](std::string_view word) { return word.starts_with(typed); });
}

bool contains(const std::vector<std::string>& values, const std::string& value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

bool regular_file(const fs::path& path)
{
    std::error_code error;
    return fs::is_regular_file(path, error);
}

std::string first_replace(std::string text, std::string_view from, std::string_view to)
{
    const size_t at = text.find(from);
    if (at == std::string::npos)
        return text;
    text.replace(at, from.size(), to);
    return text;
}

std::string could_not_open(const std::string& name)
{
    return format(tr("{name} could not be opened"), {{"name", name}});
}

double frecency_of(const std::map<std::string, double, std::less<>>& scores, const std::string& key)
{
    const auto found = scores.find(key);
    return found == scores.end() ? 0.0 : found->second;
}

} // namespace

Json SearchResult::to_json() const
{
    Json object = Json::object();
    object.insert("item_id", item_id);
    object.insert("category", category);
    object.insert("title", title);
    object.insert("subtitle", subtitle);
    object.insert("icon", icon);
    object.insert("score", score);
    object.insert("kind", kind);
    object.insert("payload", payload);
    return object;
}

SearchResult SearchResult::from_json(const Json& value)
{
    SearchResult result;
    result.item_id = json_string(value, "item_id");
    result.category = json_string(value, "category");
    result.title = json_string(value, "title");
    result.subtitle = json_string(value, "subtitle");
    result.icon = json_string(value, "icon");
    if (value.contains("score") && value["score"].isNumber())
        result.score = value["score"].toDouble();
    result.kind = json_string(value, "kind");
    if (value.contains("payload") && value["payload"].isObject())
        result.payload = value["payload"];
    return result;
}

std::u32string fuzzy_query(std::string_view query)
{
    return to_utf32(strip(lower(query)));
}

double fuzzy_score(std::string_view query, std::string_view target)
{
    return fuzzy_score(fuzzy_query(query), target);
}

double fuzzy_score(const std::u32string& q, std::string_view target)
{
    const std::u32string t = to_utf32(lower(target));
    if (q.empty() || t.empty())
        return 0.0;
    if (t == q)
        return 100.0;
    if (t.size() >= q.size() && std::equal(q.begin(), q.end(), t.begin()))
        return 90.0 - std::min(15.0, static_cast<double>(t.size() - q.size()) * 0.3);
    size_t index = std::string::npos;
    for (size_t at = 0; at + q.size() <= t.size(); ++at) {
        if (std::equal(q.begin(), q.end(), t.begin() + static_cast<ptrdiff_t>(at))) {
            index = at;
            break;
        }
    }
    if (index != std::string::npos) {
        const static std::u32string boundaries = U" -_./";
        if (index == 0 || boundaries.find(t[index - 1]) != std::u32string::npos)
            return 80.0 - std::min(15.0, static_cast<double>(index) * 0.4);
        return 65.0 - std::min(15.0, static_cast<double>(index) * 0.3);
    }

    size_t qi = 0;
    double consecutive = 0;
    double best_consecutive = 0;
    for (const char32_t ch : t) {
        if (qi < q.size() && ch == q[qi]) {
            ++qi;
            consecutive += 1;
            if (consecutive > best_consecutive)
                best_consecutive = consecutive;
        } else {
            consecutive = 0;
        }
    }
    if (qi == q.size()) {
        const double ratio = static_cast<double>(q.size()) / static_cast<double>(std::max<size_t>(1, t.size()));
        return 35.0 + (best_consecutive * 3.0) + (ratio * 15.0);
    }
    return 0.0;
}

Json contextual_filters(const std::vector<SearchResult>& results)
{
    std::vector<std::string> keys = {"all"};
    auto append = [&](const std::string& key) { keys.push_back(key); };
    for (const SearchResult& result : results) {
        if (result.kind == "app") {
            const Json& app = result.payload.contains("app") ? result.payload["app"] : result.payload;
            const Json& settings = app.contains("is_settings") ? app["is_settings"] : Json();
            if (json_truthy(settings))
                append("settings");
            append("apps");
        } else if (result.kind == "file" || result.kind == "folder") {
            const std::string mime = json_string(result.payload, "mime");
            for (const FilterInfo& filter : filters()) {
                if (filter.mime.empty())
                    continue;
                bool match = false;
                if (ends_with(filter.mime, "%"))
                    match = starts_with(mime, filter.mime.substr(0, filter.mime.size() - 1));
                else
                    match = mime == filter.mime;
                if (match) {
                    append(std::string(filter.key));
                    break;
                }
            }
            append("files");
        } else if (result.kind == "action" || result.kind == "clipboard") {
            append(result.kind == "action" ? "actions" : "clipboard");
        }
    }

    std::vector<std::string> unique;
    for (const std::string& key : keys) {
        if (std::find(unique.begin(), unique.end(), key) == unique.end())
            unique.push_back(key);
    }
    Json out = Json(Json::Array{});
    for (const std::string& key : unique) {
        if (out.toArray().size() >= 6)
            break;
        std::string title;
        if (const auto source = sources().find(key); source != sources().end())
            title = tr(source->second);
        else if (const FilterInfo* filter = find_filter(key))
            title = tr(filter->label);
        Json item = Json::object();
        item.insert("key", key);
        item.insert("title", title);
        out.append(item);
    }
    return out;
}

SearchEngine::SearchEngine(const SearchConfig& config, FileIndexStore* index_store,
                                 ClipboardStore* clipboard_store, UsageStateStore* usage_store)
    : m_config(config)
    , m_launcher([](const std::string& name) {
        notify_desktop(could_not_open(name),
                       tr("It closed as soon as it was opened. The file may be incomplete: download it again."));
    })
{
    if (index_store) {
        m_index_store = index_store;
    } else {
        m_owned_index = std::make_unique<FileIndexStore>(m_config);
        m_index_store = m_owned_index.get();
    }
    if (clipboard_store) {
        m_clipboard_store = clipboard_store;
    } else {
        m_owned_clipboard = std::make_unique<ClipboardStore>(m_config);
        m_clipboard_store = m_owned_clipboard.get();
    }
    if (usage_store) {
        m_usage_store = usage_store;
    } else {
        m_owned_usage = std::make_unique<UsageStateStore>();
        m_usage_store = m_owned_usage.get();
    }
    m_quick_keys = m_usage_store->quick_keys();
    refresh_catalogs();
}

SearchEngine::~SearchEngine() = default;

void SearchEngine::reload_config(const SearchConfig& config)
{
    m_config = config;
    m_index_store->set_config(m_config);
    m_clipboard_store->set_config(m_config);
    m_quick_keys = m_usage_store->quick_keys();
    refresh_catalogs();
}

void SearchEngine::refresh_catalogs()
{
    reload_allowed();
    m_apps = discover_applications(m_config.enable_reef_apps);
    std::vector<std::string> files = m_index_store->appimage_paths();
    for (std::string& path : loose_appimages(home_directory())) {
        if (!m_config.is_path_excluded(path))
            files.push_back(std::move(path));
    }
    for (AppEntry& app : appimage_entries(files, m_apps))
        m_apps.push_back(std::move(app));
    m_app_icons.apply(m_apps);
    sort_by_name(m_apps);
    rebuild_actions();
    m_mime_owners.rebuild(m_apps);
}

void SearchEngine::refresh_actions(std::chrono::seconds max_age)
{
    if (m_action_catalog.refresh(max_age))
        rebuild_actions();
}

void SearchEngine::rebuild_actions()
{
    m_actions = get_actions();
    const size_t own = m_actions.size();
    for (ActionItem& action : m_action_catalog.actions()) {
        // The service adds actions; it does not replace ours.
        const auto end = m_actions.begin() + static_cast<std::ptrdiff_t>(own);
        if (std::none_of(m_actions.begin(), end,
                         [&](const ActionItem& mine) { return mine.action_id == action.action_id; }))
            m_actions.push_back(std::move(action));
    }
}

void SearchEngine::remember_choice(std::string_view query, const SearchResult& result)
{
    if (result.kind == "file") {
        const std::string mime = json_string(result.payload, "mime");
        if (!mime.empty()) {
            std::vector<std::string> recent = {mime};
            for (const std::string& existing : m_recent_types) {
                if (existing != mime && recent.size() < 3)
                    recent.push_back(existing);
            }
            m_recent_types = std::move(recent);
        }
    }
    const std::string key = casefold(strip(query));
    if (!key.empty() && (result.kind == "app" || result.kind == "file" || result.kind == "folder")) {
        for (auto at = m_choices.begin(); at != m_choices.end(); ++at) {
            if (at->first == key) {
                m_choices.erase(at);
                break;
            }
        }
        m_choices.emplace_back(key, result.item_id);
        if (m_choices.size() > 100)
            m_choices.erase(m_choices.begin());
    }
}

SearchResult SearchEngine::app_to_result(const AppEntry& app, double score) const
{
    std::string badge;
    if (app.source == "reef")
        badge = " [Reef]";
    else if (app.source == "flatpak")
        badge = " [Flatpak]";
    else if (app.source == "snap")
        badge = " [Snap]";
    const std::string base = !app.comment.empty() ? app.comment
        : !app.generic_name.empty()                 ? app.generic_name
                                                    : app.desktop_path;
    SearchResult result = make_result(
        "app:" + app.app_id, app.is_settings ? tr("System Settings") : tr("Applications"), app.name,
        strip(base + badge), app.icon.empty() ? "application-x-executable" : app.icon, score, "app");
    result.payload = Json::object();
    result.payload.insert("app", app.to_json());
    if (app.source == "appimage")
        describe_opening(app, result.payload);
    return result;
}

// What the interface needs to know to open an AppImage or to ask about it. The
// identity goes along, so that the answer is about the file that was shown.
void SearchEngine::describe_opening(const AppEntry& app, Json& payload) const
{
    const std::string identity = appimage_identity(app.desktop_path).value_or("");
    const auto allowed = m_allowed.find(app.desktop_path);
    std::string question;
    if (allowed == m_allowed.end())
        question = "new";
    else if (allowed->second != identity)
        question = "changed";
    else if (!which(app.desktop_path))
        question = "new"; // someone took the permission away
    else if (m_config.appimage_action == "ask")
        question = "choose";
    payload.insert("identity", identity);
    payload.insert("question", question);
    payload.insert("site", question == "new" ? download_site(app.desktop_path) : "");
}

SearchResult SearchEngine::file_to_result(const FileEntry& file, double score) const
{
    const std::string& home = home_directory();
    const std::string pretty_parent = starts_with(file.parent_dir, home)
        ? first_replace(file.parent_dir, home, "~")
        : file.parent_dir;
    const std::string family = file.mime.substr(0, file.mime.find('/'));
    std::string icon = "text-x-generic";
    if (family == "audio" || family == "video" || family == "image")
        icon = family + "-x-generic";
    else if (file.mime == "application/pdf")
        icon = "application-pdf";
    const std::string location = pretty_parent == "~" ? tr("Home folder") : pretty_parent;
    const std::string subtitle = location + (file.snippet.empty() ? "" : "  •  " + file.snippet);
    SearchResult result = make_result("file:" + file.path, file.is_dir ? tr("Folders") : tr("Files"),
                                      file.name, subtitle, file.is_dir ? "folder" : icon, score,
                                      file.is_dir ? "folder" : "file");
    result.payload = Json::object();
    result.payload.insert("path", file.path);
    result.payload.insert("is_dir", file.is_dir);
    result.payload.insert("size", file.size);
    result.payload.insert("mtime", file.mtime);
    result.payload.insert("mime", file.mime);
    result.payload.insert("snippet", file.snippet);
    result.payload.insert("from_recent", file.from_recent);
    if (file.ext == ".appimage") {
        const auto app = std::ranges::find(m_apps, "appimage:" + file.path, &AppEntry::app_id);
        if (app != m_apps.end()) {
            result.payload.insert("app", app->to_json());
            describe_opening(*app, result.payload);
        }
    }
    return result;
}

std::vector<SuggestedFileApp> SearchEngine::suggested_file_apps(size_t limit) const
{
    std::vector<SuggestedFileApp> out;
    std::unordered_map<std::string, size_t> index_by_id;
    auto add_app = [&](const AppEntry& app, const std::string& extra_mime) {
        auto it = index_by_id.find(app.app_id);
        if (it != index_by_id.end()) {
            auto& mimes = out[it->second].mimes;
            if (!extra_mime.empty() && extra_mime != "inode/directory"
                && std::find(mimes.begin(), mimes.end(), extra_mime) == mimes.end()) {
                mimes.push_back(extra_mime);
            }
            return;
        }
        if (out.size() >= limit)
            return;
        SuggestedFileApp item;
        item.app_id = app.app_id;
        item.name = app.name;
        item.icon = app.icon;
        for (const std::string& m : app.mime_types) {
            const std::string lm = lower(strip(m));
            if (!lm.empty() && lm != "inode/directory"
                && std::find(item.mimes.begin(), item.mimes.end(), lm) == item.mimes.end()) {
                item.mimes.push_back(lm);
            }
        }
        if (!extra_mime.empty() && extra_mime != "inode/directory"
            && std::find(item.mimes.begin(), item.mimes.end(), extra_mime) == item.mimes.end()) {
            item.mimes.push_back(extra_mime);
        }
        if (item.mimes.empty())
            return;
        index_by_id[item.app_id] = out.size();
        out.push_back(std::move(item));
    };

    auto find_app = [&](const std::string& desktop_id) -> const AppEntry* {
        for (const AppEntry& app : m_apps) {
            if (app.app_id == desktop_id)
                return &app;
        }
        return nullptr;
    };

    for (const FileEntry& file : m_index_store->recent_files(30)) {
        if (file.is_dir || file.mime.empty() || file.mime == "inode/directory")
            continue;
        if (const auto owner = m_mime_owners.lookup(file.mime)) {
            if (const AppEntry* app = find_app(owner->desktop_id))
                add_app(*app, lower(file.mime));
        }
    }

    if (out.size() < limit) {
        const auto frecency = m_usage_store->get_frecency_scores(true);
        std::vector<std::pair<double, const AppEntry*>> ranked;
        for (const AppEntry& app : m_apps) {
            if (!app.mime_types.empty())
                ranked.emplace_back(frecency_of(frecency, "app:" + app.app_id), &app);
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first > b.first;
            return lower(a.second->name) < lower(b.second->name);
        });
        for (const auto& [score, app] : ranked) {
            (void)score;
            if (out.size() >= limit)
                break;
            add_app(*app, {});
        }
    }
    return out;
}

std::vector<SearchResult> SearchEngine::search_files_by_mimes(
    std::string_view query, const std::vector<std::string>& mimes, size_t limit) const
{
    std::vector<SearchResult> results;
    for (const FileEntry& file : m_index_store->files_by_mimes(mimes, query, limit))
        results.push_back(file_to_result(file, file.from_recent ? 75.0 : 60.0));
    return results;
}

SearchResult SearchEngine::action_to_result(const ActionItem& action, double score) const
{
    SearchResult result = make_result(action.action_id, tr("Actions"), action.name, action.description,
                                      action.icon, score, "action");
    result.payload = Json::object();
    result.payload.insert("action", action.to_json());
    result.payload.insert("alias", m_quick_keys.contains(action.action_id) ? m_quick_keys.at(action.action_id) : "");
    return result;
}

SearchResult SearchEngine::clip_to_result(const ClipboardEntry& entry, double score) const
{
    SearchResult result = make_result("clip:" + cp_slice(entry.content_hash, 0, 12), tr("Clipboard"),
                                      entry.preview,
                                      trn("{n} character • Enter to copy", "{n} characters • Enter to copy",
                                          static_cast<int64_t>(entry.char_count)),
                                      "edit-paste", score, "clipboard");
    result.payload = Json::object();
    result.payload.insert("content", entry.content);
    result.payload.insert("created_at", entry.created_at);
    result.payload.insert("char_count", static_cast<int64_t>(entry.char_count));
    return result;
}

std::vector<SearchResult> SearchEngine::search(std::string_view query, std::string mode)
{
    const std::string q = strip(query);
    // An empty query is the panel opening. While typing, only a service that has
    // just started or stopped matters.
    refresh_actions(std::chrono::seconds(q.empty() ? 10 : 86400));
    if (m_app_icons.changed())
        refresh_catalogs(); // AppImages not read before are not in m_apps
    mode = lower(mode.empty() ? std::string_view("all") : std::string_view(mode));
    std::map<std::string, double, std::less<>> frecency =
        m_usage_store->get_frecency_scores(mode == "all" || mode == "apps" || mode == "settings");
    if (!m_recent_types.empty() && (mode == "all" || mode == "apps")) {
        for (const AppEntry& app : m_apps) {
            for (size_t rank = 0; rank < m_recent_types.size(); ++rank) {
                if (contains(app.mime_types, m_recent_types[rank])) {
                    const std::string key = "app:" + app.app_id;
                    frecency[key] = frecency_of(frecency, key) + static_cast<double>(3 - rank) * 2;
                    break;
                }
            }
        }
    }

    std::vector<SearchResult> results;
    if (is_filter_mode(mode) && mode != "apps") {
        const FilterInfo* filter = find_filter(mode);
        for (const FileEntry& file : m_index_store->search(q, 35, false, filter->mime))
            results.push_back(file_to_result(file, 90));
        return results;
    }

    std::string preferred;
    for (const auto& [key, item_id] : m_choices) {
        if (key == casefold(q)) {
            preferred = item_id;
            break;
        }
    }

    if (mode == "all" || mode == "actions") {
        const auto [alias, argument] = partition_space(q);
        if (!alias.empty()) {
            for (const ActionItem& action : m_actions) {
                const auto assignment = m_quick_keys.find(action.action_id);
                if (assignment != m_quick_keys.end() && assignment->second == lower(alias)
                    && (argument.empty() || !action.params.empty())) {
                    SearchResult hit = action_to_result(action, 200);
                    hit.payload.insert("argument", argument);
                    return {hit};
                }
            }
        }
    }

    if (mode == "all" || mode == "files") {
        const auto [token, rest] = partition_space(q);
        const std::string folded = casefold(token);
        auto [prefix, value] = partition_colon(folded);
        const bool slash = starts_with(token, "/") && token.find('/', 1) == std::string::npos
            && !regular_file(fs::path(token));
        if (slash)
            value = casefold(token.substr(1));
        if (slash || (token.find(':') != std::string::npos && is_kind_scope(prefix))) {
            const FilterInfo* named = filter_for_word(value);
            for (const FilterInfo& filter : filters()) {
                if (slash && rest.empty() && filter_word_starts(filter, value)) {
                    SearchResult suggestion = make_result(
                        "filter:" + std::string(filter.key), tr("Filters"), tr(filter.label),
                        tr("Enter to filter"), "system-search", 100, "filter");
                    suggestion.payload = Json::object();
                    suggestion.payload.insert("prefix", "kind:" + std::string(filter.key) + " ");
                    suggestion.payload.insert("filter_key", std::string(filter.key));
                    suggestion.payload.insert("filter_label", tr(filter.label));
                    results.push_back(std::move(suggestion));
                } else if (named == &filter) {
                    if (filter.key == "apps")
                        return search(rest, "apps");
                    std::vector<SearchResult> hits;
                    for (const FileEntry& file : m_index_store->search(rest, 35, false, filter.mime))
                        hits.push_back(file_to_result(file, 90));
                    return hits;
                }
            }
            if (slash && rest.empty()) {
                if (value.empty() || command_starts({"name", "nome"}, trc("slash command", "name"), value)) {
                    SearchResult s = make_result("filter:name", tr("Filters"), tr("Exact name"),
                                                 tr("Enter to filter by the name only"), "system-search", 95, "filter");
                    s.payload = Json::object({{"prefix", "name:"}, {"filter_key", "name"}, {"filter_label", tr("Name")}});
                    results.push_back(std::move(s));
                }
                if (value.empty() || command_starts({"help", "ajuda"}, trc("slash command", "help"), value)) {
                    SearchResult s = make_result("filter:help", tr("Filters"), tr("Help"),
                                                 tr("Tips, shortcuts and privacy"), "help-about", 90, "filter");
                    s.payload = Json::object({{"prefix", "/help"}, {"filter_key", "help"},
                                              {"filter_label", tr("Help")}, {"open_help", true}});
                    results.push_back(std::move(s));
                }
            }
            if (!results.empty() && (token == "/" || !path_is_dir(fs::path(token))))
                return results;
        }
        if (is_name_scope(prefix)
            && q.find(':') != std::string::npos) {
            const std::string term = strip(q.substr(q.find(':') + 1));
            std::vector<SearchResult> hits;
            if (!term.empty()) {
                for (const FileEntry& file : m_index_store->search(term, 35, false, {}, true))
                    hits.push_back(file_to_result(file, 90));
            }
            return hits;
        }
    }

    if (q.empty()) {
        if (mode == "apps") {
            std::vector<std::pair<double, const AppEntry*>> ranked;
            for (const AppEntry& app : m_apps)
                ranked.emplace_back(frecency_of(frecency, "app:" + app.app_id), &app);
            std::stable_sort(ranked.begin(), ranked.end(), [](const auto& left, const auto& right) {
                if (left.first != right.first)
                    return left.first > right.first;
                return lower(left.second->name) < lower(right.second->name);
            });
            for (const auto& [score, app] : ranked)
                results.push_back(app_to_result(*app, 60.0 + score));
            return results;
        }
        if (mode == "files") {
            for (const FileEntry& file : m_index_store->recent_files(25))
                results.push_back(file_to_result(file, file.from_recent ? 70.0 : 50.0));
            return results;
        }
        if (mode == "actions") {
            for (const ActionItem& action : m_actions)
                results.push_back(action_to_result(action, 60.0 + frecency_of(frecency, action.action_id)));
            return results;
        }
        if (mode == "clipboard") {
            for (const ClipboardEntry& entry : m_clipboard_store->search("", 30))
                results.push_back(clip_to_result(entry, 60.0));
            return results;
        }
        std::vector<std::pair<double, const AppEntry*>> ranked;
        for (const AppEntry& app : m_apps)
            ranked.emplace_back(frecency_of(frecency, "app:" + app.app_id), &app);
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto& left, const auto& right) {
            if (left.first != right.first)
                return left.first > right.first;
            return lower(left.second->name) < lower(right.second->name);
        });
        for (size_t i = 0; i < ranked.size() && i < 5; ++i)
            results.push_back(app_to_result(*ranked[i].second, 70.0 + ranked[i].first));
        for (const FileEntry& file : m_index_store->recent_files(5))
            results.push_back(file_to_result(file, 55.0));
        for (size_t i = 0; i < m_actions.size() && i < 4; ++i)
            results.push_back(action_to_result(m_actions[i], 45.0));
        return results;
    }

    if (mode == "all") {
        if (const auto conversion = evaluate_conversion(q)) {
            SearchResult result = make_result("conv:" + q, tr("Conversion"), conversion->formatted_value,
                                              conversion->subtitle, "accessories-calculator", 130.0,
                                              "conversion");
            result.payload = Json::object();
            result.payload.insert("expression", conversion->expression);
            result.payload.insert("formatted", conversion->formatted_value);
            result.payload.insert("raw_value", conversion->raw_value);
            Json extra = Json(Json::Array{});
            for (const std::string& line : conversion->extra_lines)
                extra.append(line);
            result.payload.insert("extra_lines", extra);
            results.push_back(std::move(result));
        } else if (const auto calculation = evaluate_math(q)) {
            SearchResult result = make_result("calc:" + q, tr("Calculator"), calculation->formatted_value,
                                              calculation->subtitle, "accessories-calculator", 130.0,
                                              "calc");
            result.payload = Json::object();
            result.payload.insert("expression", calculation->expression);
            result.payload.insert("formatted", calculation->formatted_value);
            result.payload.insert("raw_value", calculation->raw_value);
            Json extra = Json(Json::Array{});
            for (const std::string& line : calculation->extra_lines)
                extra.append(line);
            result.payload.insert("extra_lines", extra);
            results.push_back(std::move(result));
        }

        if (const auto word = parse_define_query(q)) {
            if (const auto definition = lookup_word(*word, m_config.enable_dictionary_online)) {
                std::string title = definition->word + "  " + definition->phonetic;
                title = strip(title);
                const std::string subtitle = definition->part_of_speech.empty()
                    ? definition->definition
                    : "(" + definition->part_of_speech + ") " + definition->definition;
                SearchResult result = make_result("dict:" + definition->word, tr("Dictionary"), title,
                                                  subtitle, "accessories-dictionary", 125.0, "dictionary");
                result.payload = Json::object();
                result.payload.insert("word", definition->word);
                result.payload.insert("phonetic", definition->phonetic);
                result.payload.insert("part_of_speech", definition->part_of_speech);
                result.payload.insert("definition", definition->definition);
                result.payload.insert("example", definition->example);
                result.payload.insert("source", definition->source);
                results.push_back(std::move(result));
            }
        }

        if (starts_with(q, "/") || starts_with(q, "~/")) {
            const std::string expanded = pure_path(expand_user(q));
            if (path_exists(fs::path(expanded))) {
                const bool is_dir = path_is_dir(fs::path(expanded));
                std::string title = path_name(expanded);
                if (title.empty())
                    title = expanded;
                SearchResult result = make_result(
                    "path:" + expanded, is_dir ? tr("Folders") : tr("Files"), title, expanded,
                    is_dir ? "folder" : "text-x-generic", 120.0, is_dir ? "folder" : "file");
                result.payload = Json::object();
                result.payload.insert("path", expanded);
                result.payload.insert("is_dir", is_dir);
                results.push_back(std::move(result));
            }
        }

        if (const auto direct_url = is_direct_url(q)) {
            SearchResult result = make_result("url:" + *direct_url, tr("Web"),
                                              format(tr("Open {address}"), {{"address", *direct_url}}),
                                              tr("Open the address in the default browser"), "web-browser", 110.0,
                                              "url");
            result.payload = Json::object();
            result.payload.insert("url", *direct_url);
            results.push_back(std::move(result));
        }
    }

    // Compared with every name and keyword of both languages.
    const std::u32string wanted = fuzzy_query(q);

    if (mode == "all" || mode == "apps" || mode == "settings") {
        std::vector<SearchResult> hits;
        for (const AppEntry& app : m_apps) {
            if (mode == "settings" && !app.is_settings)
                continue;
            double best = std::max(fuzzy_score(wanted, app.name) * 1.15,
                                   fuzzy_score(wanted, app.generic_name) * 0.85);
            best = std::max(best, fuzzy_score(wanted, app.comment) * 0.6);
            for (const std::string& keyword : app.keywords)
                best = std::max(best, fuzzy_score(wanted, keyword) * 0.9);
            if (best >= 35.0) {
                const std::string key = "app:" + app.app_id;
                const double boost = frecency_of(frecency, key);
                hits.push_back(app_to_result(app, best + boost + (preferred == key ? 25 : 0)));
            }
        }
        std::stable_sort(hits.begin(), hits.end(), [](const SearchResult& left, const SearchResult& right) {
            return left.score > right.score;
        });
        const size_t limit = (mode == "apps" || mode == "settings")
            ? 40
            : static_cast<size_t>(m_config.max_results_per_category);
        for (size_t i = 0; i < hits.size() && i < limit; ++i)
            results.push_back(std::move(hits[i]));
    }

    if (mode == "all" || mode == "actions") {
        std::vector<SearchResult> hits;
        for (const ActionItem& action : m_actions) {
            double best = std::max(fuzzy_score(wanted, action.name) * 1.05,
                                   fuzzy_score(wanted, action.description) * 0.65);
            for (const std::string& keyword : action.keywords)
                best = std::max(best, fuzzy_score(wanted, keyword) * 0.95);
            if (best >= 40.0) {
                const double boost = frecency_of(frecency, action.action_id);
                hits.push_back(action_to_result(action, best + boost));
            }
        }
        std::stable_sort(hits.begin(), hits.end(), [](const SearchResult& left, const SearchResult& right) {
            return left.score > right.score;
        });
        const size_t limit = mode == "actions" ? 30 : 4;
        for (size_t i = 0; i < hits.size() && i < limit; ++i)
            results.push_back(std::move(hits[i]));
    }

    if (mode == "all" || mode == "files") {
        const size_t file_limit = mode == "files"
            ? 35
            : static_cast<size_t>(m_config.max_results_per_category + 2);
        for (const FileEntry& file : m_index_store->search(q, file_limit)) {
            // An AppImage that is already there as an application.
            if (mode == "all" && std::ranges::find(results, "app:appimage:" + file.path, &SearchResult::item_id)
                    != results.end())
                continue;
            const double base_score = std::max(fuzzy_score(wanted, file.name),
                                               file.snippet.empty() ? 42.0 : 48.0);
            const double boost = frecency_of(frecency, "file:" + file.path);
            const bool is_preferred = preferred == "file:" + file.path;
            results.push_back(file_to_result(file, base_score + boost + (is_preferred ? 25 : 0)));
        }
    }

    if (mode == "all" || mode == "clipboard") {
        const size_t clip_limit = mode == "clipboard" ? 30 : 3;
        const double score = mode == "clipboard" ? 62.0 : 44.0;
        for (const ClipboardEntry& entry : m_clipboard_store->search(q, clip_limit))
            results.push_back(clip_to_result(entry, score));
    }

    if (mode == "all" && m_config.enable_web_search && cp_length(q) >= 2) {
        const std::string url = replace_all(m_config.web_search_url, "{query}",
                                            percent_encode(q, "", true));
        SearchResult result = make_result("web:" + q, tr("Web"),
                                          format(tr("Search the web for “{text}”"), {{"text", q}}),
                                          tr("Open the search in the default browser"),
                                          "internet-web-browser", 10.0, "web");
        result.payload = Json::object();
        result.payload.insert("url", url);
        result.payload.insert("query", q);
        results.push_back(std::move(result));
    }

    if (mode == "all" && !results.empty()) {
        std::stable_sort(results.begin(), results.end(), [](const SearchResult& left, const SearchResult& right) {
            const bool left_special = left.kind == "calc" || left.kind == "conversion";
            const bool right_special = right.kind == "calc" || right.kind == "conversion";
            if (left_special != right_special)
                return left_special;
            return left.score > right.score;
        });
        if (results.front().kind != "web")
            results.front().category = tr("Best Match");
    }

    return results;
}

std::pair<bool, std::string> SearchEngine::open_path(const std::string& target)
{
    const std::string opener = which("xdg-open").value_or(which("gio").value_or(which("open").value_or("")));
    if (opener.empty())
        return {false, tr("xdg-open was not found")};
    Argv argv;
    if (path_name(opener) == "gio") {
        argv = {opener, "open", target};
    } else {
        argv = {opener, target};
    }
    if (!spawn_detached(argv))
        return {false, could_not_open(target)};
    return {true, format(tr("Opening {name}…"), {{"name", target}})};
}

std::pair<bool, std::string> SearchEngine::open_appimage(const SearchResult& result, std::string_view choice)
{
    const AppEntry app = AppEntry::from_json(result.payload["app"]);
    const std::string shown = json_string(result.payload, "identity");
    if (choice == "folder")
        return open_path(path_parent(app.desktop_path));

    // What the user allowed is read again: it may have changed since the search.
    reload_allowed();
    const auto allowed = m_allowed.find(app.desktop_path);
    const bool trusted = allowed != m_allowed.end() && allowed->second == shown;
    if (choice != "open" && (!trusted || !which(app.desktop_path)))
        return {false, tr("Search for it again and choose whether to open it.")};
    switch (let_owner_run(app.desktop_path, shown)) {
    case RunPermission::Granted:
        break;
    case RunPermission::Changed:
        return {false, tr("The file changed or is no longer there. Search for it again.")};
    case RunPermission::Denied:
        return {false, tr("The file belongs to another user. Copy it to your folder and open the copy.")};
    case RunPermission::Blocked:
        return {false, tr("The disk where it is does not let programs run. Move it to your folder and open it there.")};
    }
    if (!m_launcher.launch(app.desktop_path, app.name))
        return {false, tr("The file is damaged or was made for another type of computer.")};
    if (!trusted) {
        m_usage_store->allow_appimage(app.desktop_path, shown);
        reload_allowed();
    }
    m_usage_store->record_use("app:" + app.app_id, "app");
    return {true, format(tr("Opening {name}…"), {{"name", app.name}})};
}

std::pair<bool, std::string> SearchEngine::activate(const SearchResult& result, bool secondary, std::string_view choice)
{
    if (result.payload.contains("identity"))
        return open_appimage(result, secondary ? "folder" : choice);
    if (result.kind == "app") {
        const AppEntry app = AppEntry::from_json(result.payload.contains("app") ? result.payload["app"] : result.payload);
        if (secondary)
            return open_path(path_parent(app.desktop_path));
        const bool ok = launch_application(app);
        if (ok)
            m_usage_store->record_use(result.item_id, result.kind);
        return ok ? std::pair{true, format(tr("Opening {name}…"), {{"name", app.name}})}
                  : std::pair{false, could_not_open(app.name)};
    }

    m_usage_store->record_use(result.item_id, result.kind);
    if (result.kind == "file" || result.kind == "folder") {
        const std::string path = json_string(result.payload, "path");
        if (secondary)
            return open_path(path_parent(path));
        return open_path(path);
    }

    if (result.kind == "calc" || result.kind == "conversion") {
        const std::string value = json_string(result.payload, "raw_value");
        write_system_clipboard(value);
        return {true, format(tr("Copied: {text}"), {{"text", value}})};
    }

    if (result.kind == "clipboard") {
        const std::string content = json_string(result.payload, "content");
        write_system_clipboard(content);
        return {true, tr("Copied to the clipboard")};
    }

    if (result.kind == "dictionary") {
        const std::string text =
            json_string(result.payload, "word") + ": " + json_string(result.payload, "definition");
        write_system_clipboard(text);
        return {true, tr("Definition copied")};
    }

    if (result.kind == "url" || result.kind == "web")
        return open_path(json_string(result.payload, "url"));

    if (result.kind == "action") {
        const ActionItem action = ActionItem::from_json(
            result.payload.contains("action") ? result.payload["action"] : result.payload);
        if (!action.internal.empty())
            return {true, "INTERNAL:" + action.internal};
        if (action.external)
            return {true, "SERVICE"}; // the controller asks galantis-libre-actions
        return execute_action(action);
    }

    return {false, tr("This action is not supported")};
}

} // namespace search_core
