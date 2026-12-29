// Unified search engine: fuzzy scoring, frecency ranking, filters and
// category grouping.
#pragma once

#include "action_service.h"
#include "actions.h"
#include "appimage_launch.h"
#include "apps.h"
#include "calculator.h"
#include "clipboard_store.h"
#include "config.h"
#include "indexer.h"
#include "json_util.h"
#include "thumbs.h"

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace search_core {

struct SuggestedFileApp {
    std::string app_id;
    std::string name;
    std::string icon;
    std::vector<std::string> mimes;
};

struct SearchResult {
    std::string item_id;
    std::string category;
    std::string title;
    std::string subtitle;
    std::string icon;
    double score = 0;
    std::string kind;
    Json payload = Json::object();

    Json to_json() const;
    static SearchResult from_json(const Json& value);
};

// The prefix, word-boundary and subsequence score.
double fuzzy_score(std::string_view query, std::string_view target);
// The same, for comparing one query with many targets.
std::u32string fuzzy_query(std::string_view query);
double fuzzy_score(const std::u32string& query, std::string_view target);

// Filters ordered by the best matching result, keeping the first occurrence.
Json contextual_filters(const std::vector<SearchResult>& results);

class SearchEngine
{
public:
    // Stores are borrowed when provided, otherwise the engine owns copies
    // that share `config` (the Python constructor injected them the same way).
    explicit SearchEngine(const SearchConfig& config, FileIndexStore* index_store = nullptr,
                             ClipboardStore* clipboard_store = nullptr,
                             UsageStateStore* usage_store = nullptr);
    ~SearchEngine();
    SearchEngine(const SearchEngine&) = delete;
    SearchEngine& operator=(const SearchEngine&) = delete;

    const SearchConfig& config() const { return m_config; }
    FileIndexStore& index_store() { return *m_index_store; }
    ClipboardStore& clipboard_store() { return *m_clipboard_store; }
    UsageStateStore& usage_store() { return *m_usage_store; }
    const UsageStateStore& usage_store() const { return *m_usage_store; }

    void reload_config(const SearchConfig& config);
    void refresh_catalogs();
    // Follows galantis-libre-actions (see ActionCatalog::refresh).
    void refresh_actions(std::chrono::seconds max_age);
    std::vector<AppEntry> get_all_apps() const { return m_apps; }
    std::optional<OwnerAppInfo> owner_for_mime(std::string_view mime) const { return m_mime_owners.lookup(mime); }
    std::vector<SuggestedFileApp> suggested_file_apps(size_t limit = 5) const;
    std::vector<SearchResult> search_files_by_mimes(std::string_view query,
                                                    const std::vector<std::string>& mimes,
                                                    size_t limit = 30) const;

    // The application list is public in the Python implementation and the
    // tests replace it directly.
    std::vector<AppEntry>& apps() { return m_apps; }
    std::map<std::string, std::string, std::less<>>& quick_keys() { return m_quick_keys; }

    void remember_choice(std::string_view query, const SearchResult& result);
    std::vector<SearchResult> search(std::string_view query, std::string mode = "all");
    // `choice` is what the user answered about an AppImage: "open" or "folder".
    std::pair<bool, std::string> activate(const SearchResult& result, bool secondary = false,
                                          std::string_view choice = {});
    // After the permissions given to AppImages change.
    void reload_allowed() { m_allowed = m_usage_store->allowed_appimages(); }

    std::pair<bool, std::string> open_path(const std::string& target);

private:
    SearchConfig m_config;
    std::unique_ptr<FileIndexStore> m_owned_index;
    std::unique_ptr<ClipboardStore> m_owned_clipboard;
    std::unique_ptr<UsageStateStore> m_owned_usage;
    FileIndexStore* m_index_store = nullptr;
    ClipboardStore* m_clipboard_store = nullptr;
    UsageStateStore* m_usage_store = nullptr;

    std::vector<AppEntry> m_apps;
    AppIconCache m_app_icons;
    std::vector<ActionItem> m_actions; // ours, then the ones of the service
    ActionCatalog m_action_catalog;

    void rebuild_actions();
    MimeOwnerCache m_mime_owners;
    std::map<std::string, std::string, std::less<>> m_quick_keys;
    std::vector<std::pair<std::string, std::string>> m_choices; // insertion order
    std::vector<std::string> m_recent_types;

    std::map<std::string, std::string, std::less<>> m_allowed; // AppImages, by path
    AppImageLauncher m_launcher;

    void describe_opening(const AppEntry& app, Json& payload) const;
    std::pair<bool, std::string> open_appimage(const SearchResult& result, std::string_view choice);

    SearchResult app_to_result(const AppEntry& app, double score) const;
    SearchResult file_to_result(const FileEntry& file, double score) const;
    SearchResult action_to_result(const ActionItem& action, double score) const;
    SearchResult clip_to_result(const ClipboardEntry& entry, double score) const;
};

} // namespace search_core
