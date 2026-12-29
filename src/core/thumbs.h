// Shared thumbnail generator (XDG cache + pdftoppm PDF subprocess) and
// owning-application MIME cache used by both visual styles.
#pragma once

#include "apps.h"
#include "config.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace search_core {

constexpr uint64_t kMaxImageThumbBytes = 50ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaxPdfThumbBytes = 80ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaxThumbCacheBytes = 100ULL * 1024ULL * 1024ULL;

// RFC 1321 lowercase hex MD5 (used for XDG thumbnail cache keys).
std::string md5_hex(std::string_view input);

struct OwnerAppInfo {
    std::string desktop_id;
    std::string name;
    std::string icon;
};

// Maps MIME types to the user's default (or matching) desktop application.
class MimeOwnerCache
{
public:
    void rebuild(const std::vector<AppEntry>& apps,
                 const std::vector<fs::path>& mimeapps_paths = {});
    std::optional<OwnerAppInfo> lookup(std::string_view mime) const;

private:
    std::unordered_map<std::string, OwnerAppInfo> m_by_mime;
};

fs::path thumbs_cache_dir();
fs::path app_icons_dir();
fs::path xdg_thumbs_normal_dir();

// Checks whether a fresh thumbnail already exists in XDG cache or our own cache.
std::optional<std::string> find_cached_thumbnail(const std::string& source_path,
                                                   const fs::path& cache_dir_override = {},
                                                   const fs::path& xdg_dir_override = {});

// Generates a 128px PNG thumbnail atomically. The file is read by the separate
// `thumbnailer` program (main_thumbnailer.cpp), with limits of time and memory
// and no access to other files or the network. Returns the cache PNG path.
std::optional<std::string> generate_thumbnail(const std::string& source_path,
                                              const SearchConfig& config,
                                              const fs::path& cache_dir_override = {},
                                              bool allow_outside_roots = false);

// Removes least-recently-used PNG thumbnails until total directory size <= max_bytes.
uint64_t prune_thumbnail_cache(const fs::path& cache_dir_override = {},
                               uint64_t max_bytes = kMaxThumbCacheBytes);

// Bounded background worker pool (2 low-priority threads) for the daemon.
class ThumbnailWorkerPool
{
public:
    explicit ThumbnailWorkerPool(SearchConfig config = SearchConfig::load(),
                                 size_t worker_count = 2);
    ~ThumbnailWorkerPool();
    ThumbnailWorkerPool(const ThumbnailWorkerPool&) = delete;
    ThumbnailWorkerPool& operator=(const ThumbnailWorkerPool&) = delete;

    void set_config(const SearchConfig& config);
    void stop();

    // Returns ready thumbnail paths immediately and enqueues missing eligible paths.
    // Sets `pending` to the number of requested paths still queued or running.
    std::map<std::string, std::string> lookup_or_enqueue(const std::vector<std::string>& paths,
                                                         size_t* pending = nullptr);

private:
    void worker_loop();

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    SearchConfig m_config;
    std::deque<std::string> m_queue;
    std::unordered_set<std::string> m_queued_or_active;
    std::unordered_set<std::string> m_failed;
    std::vector<std::thread> m_workers;
    std::atomic<bool> m_stop{false};
    std::atomic<int> m_generated_since_prune{0};
};

// An AppImage as the search shows it, from what AppIconCache already made: the
// file is not read. Without that, it has the name of the file.
AppEntry known_appimage(const std::string& path, const fs::path& directory = {});

// PNGs of the icons that Reef bundles and AppImages carry (AppEntry::icon_source),
// in the sizes of app_icon.h; `icon` gets the largest. An AppImage also has the
// shortcut inside it, which gives its name. The `thumbnailer` reads them, on a
// thread of this class, so that listing the applications does not wait. For use
// from one thread.
class AppIconCache
{
public:
    explicit AppIconCache(fs::path directory = {});
    ~AppIconCache();
    AppIconCache(const AppIconCache&) = delete;
    AppIconCache& operator=(const AppIconCache&) = delete;

    // Gives the applications the icons that are ready and starts on the missing
    // ones. AppImages not read yet, and files that are none, leave the list.
    // Icons of applications no longer in the list are deleted.
    void apply(std::vector<AppEntry>& apps);
    // True when icons were finished after the last apply().
    bool changed() const { return m_finished.load(); }

private:
    struct Job {
        std::string source;
        std::string key;
        bool appimage = false;
    };
    void make(const std::vector<Job>& jobs);
    bool make_file(const Argv& mode, const Job& job, const std::string& name);

    fs::path m_directory;
    std::thread m_worker;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_finished{false};
    // Keys of the icons that could not be made; the worker's until it is joined.
    std::unordered_set<std::string> m_failed;
};

} // namespace search_core
