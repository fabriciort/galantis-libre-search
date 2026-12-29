#include "thumbs.h"

#include "app_icon.h"
#include "isolated.h"
#include "mime.h"
#include "platform.h"
#include "text.h"
#include "url.h"

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

namespace search_core {
namespace {

// RFC 1321 MD5 implementation (matching XDG Thumbnail Managing Standard keys).
struct Md5State {
    uint32_t h[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    uint64_t total = 0;
    uint8_t buf[64] = {};
    size_t filled = 0;
};

uint32_t md5_rotl(uint32_t x, uint32_t s) { return (x << s) | (x >> (32u - s)); }

uint32_t md5_le32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
        | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

void md5_block(Md5State& st, const uint8_t block[64])
{
    static constexpr uint32_t kShift[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
    };
    static constexpr uint32_t kTable[64] = {
        0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
        0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
        0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
        0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
        0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
        0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
        0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
        0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
    };

    uint32_t m[16];
    for (int i = 0; i < 16; ++i)
        m[i] = md5_le32(block + i * 4);

    uint32_t a = st.h[0], b = st.h[1], c = st.h[2], d = st.h[3];
    for (uint32_t i = 0; i < 64; ++i) {
        uint32_t f = 0, g = 0;
        if (i < 16) {
            f = (b & c) | (~b & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | (~d & c);
            g = (5u * i + 1u) % 16u;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3u * i + 5u) % 16u;
        } else {
            f = c ^ (b | ~d);
            g = (7u * i) % 16u;
        }
        const uint32_t temp = d;
        d = c;
        c = b;
        b = b + md5_rotl(a + f + kTable[i] + m[g], kShift[i]);
        a = temp;
    }
    st.h[0] += a;
    st.h[1] += b;
    st.h[2] += c;
    st.h[3] += d;
}

void md5_update(Md5State& st, const uint8_t* data, size_t len)
{
    st.total += len;
    while (len > 0) {
        const size_t take = std::min(len, 64 - st.filled);
        std::memcpy(st.buf + st.filled, data, take);
        st.filled += take;
        data += take;
        len -= take;
        if (st.filled == 64) {
            md5_block(st, st.buf);
            st.filled = 0;
        }
    }
}

std::string lowercase_ext(std::string_view path)
{
    const size_t slash = path.find_last_of('/');
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot == std::string_view::npos || dot == 0)
        return {};
    return lower(name.substr(dot));
}

bool is_supported_image_ext(std::string_view ext)
{
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp"
        || ext == ".gif" || ext == ".bmp";
}

bool is_pdf_ext(std::string_view ext)
{
    return ext == ".pdf";
}

bool path_inside_root(const fs::path& candidate, const fs::path& root)
{
    std::error_code ec;
    const fs::path canon_root = fs::weakly_canonical(root, ec);
    if (ec || canon_root.empty())
        return false;
    const std::string root_s = canon_root.string();
    const std::string cand_s = candidate.string();
    if (cand_s == root_s)
        return true;
    const std::string prefix = root_s.back() == '/' ? root_s : root_s + "/";
    return starts_with(cand_s, prefix);
}

bool is_fresh_thumb(const fs::path& thumb_path, double source_mtime)
{
    const auto info = file_status(thumb_path);
    if (!info || !info->regular || info->size == 0)
        return false;
    return info->mtime + 0.001 >= source_mtime;
}

} // namespace

std::string md5_hex(std::string_view input)
{
    Md5State st;
    md5_update(st, reinterpret_cast<const uint8_t*>(input.data()), input.size());
    const uint64_t bit_len = st.total * 8u;
    uint8_t pad[64] = {0x80};
    const size_t pad_len = st.filled < 56 ? (56 - st.filled) : (120 - st.filled);
    md5_update(st, pad, pad_len);
    uint8_t len_bytes[8];
    for (int i = 0; i < 8; ++i)
        len_bytes[i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xffu);
    md5_update(st, len_bytes, 8);

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    for (int i = 0; i < 4; ++i) {
        for (int b = 0; b < 4; ++b) {
            const uint8_t byte = static_cast<uint8_t>((st.h[i] >> (b * 8)) & 0xffu);
            out.push_back(kHex[byte >> 4]);
            out.push_back(kHex[byte & 0x0fu]);
        }
    }
    return out;
}

void MimeOwnerCache::rebuild(const std::vector<AppEntry>& apps,
                             const std::vector<fs::path>& mimeapps_paths)
{
    m_by_mime.clear();
    std::unordered_map<std::string, OwnerAppInfo> by_id;
    by_id.reserve(apps.size() * 2);
    for (const AppEntry& app : apps) {
        OwnerAppInfo info{app.app_id, app.name, app.icon};
        if (!app.app_id.empty()) {
            by_id.emplace(app.app_id, info);
            by_id.emplace(lower(app.app_id), info);
        }
        for (const std::string& mime : app.mime_types) {
            const std::string key = lower(strip(mime));
            if (!key.empty() && !m_by_mime.contains(key))
                m_by_mime.emplace(key, info);
        }
    }

    std::vector<fs::path> files = mimeapps_paths;
    if (files.empty()) {
        files.push_back(xdg_config_home() / "mimeapps.list");
        files.push_back(fs::path("/etc/xdg/mimeapps.list"));
        files.push_back(fs::path("/usr/share/applications/mimeapps.list"));
    }

    // Earlier files win (user mimeapps.list overrides system defaults).
    std::unordered_set<std::string> explicit_set;
    for (const fs::path& file : files) {
        const auto contents = read_file(file);
        if (!contents)
            continue;
        bool in_defaults = false;
        for (const std::string& raw : splitlines(*contents)) {
            const std::string line = strip(raw);
            if (line.empty() || line.front() == '#' || line.front() == ';')
                continue;
            if (line.front() == '[' && line.back() == ']') {
                in_defaults = (line == "[Default Applications]");
                continue;
            }
            if (!in_defaults)
                continue;
            const size_t eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            const std::string mime = lower(strip(line.substr(0, eq)));
            if (mime.empty() || explicit_set.contains(mime))
                continue;
            for (const std::string& raw_id : split(line.substr(eq + 1), ";")) {
                const std::string id = strip(raw_id);
                if (id.empty())
                    continue;
                auto it = by_id.find(id);
                if (it == by_id.end())
                    it = by_id.find(lower(id));
                if (it != by_id.end()) {
                    m_by_mime[mime] = it->second;
                    explicit_set.insert(mime);
                    break;
                }
            }
        }
    }
}

std::optional<OwnerAppInfo> MimeOwnerCache::lookup(std::string_view mime) const
{
    if (mime.empty())
        return std::nullopt;
    const auto it = m_by_mime.find(lower(mime));
    if (it == m_by_mime.end())
        return std::nullopt;
    return it->second;
}

fs::path thumbs_cache_dir()
{
    return cache_dir() / "thumbs";
}

fs::path app_icons_dir()
{
    return cache_dir() / "app-icons";
}

fs::path xdg_thumbs_normal_dir()
{
    return xdg_cache_home() / "thumbnails" / "normal";
}

std::optional<std::string> find_cached_thumbnail(const std::string& source_path,
                                                   const fs::path& cache_dir_override,
                                                   const fs::path& xdg_dir_override)
{
    const auto src_info = file_status(fs::path(source_path));
    if (!src_info || !src_info->regular)
        return std::nullopt;

    const std::string key = md5_hex(file_uri(source_path)) + ".png";
    const fs::path xdg_candidate = (xdg_dir_override.empty() ? xdg_thumbs_normal_dir() : xdg_dir_override) / key;
    if (is_fresh_thumb(xdg_candidate, src_info->mtime))
        return xdg_candidate.string();

    const fs::path own_candidate = (cache_dir_override.empty() ? thumbs_cache_dir() : cache_dir_override) / key;
    if (is_fresh_thumb(own_candidate, src_info->mtime))
        return own_candidate.string();

    return std::nullopt;
}

std::optional<std::string> generate_thumbnail(const std::string& source_path,
                                              const SearchConfig& config,
                                              const fs::path& cache_dir_override,
                                              bool allow_outside_roots)
{
    const std::string ext = lowercase_ext(source_path);
    const bool is_img = is_supported_image_ext(ext);
    const bool is_pdf = is_pdf_ext(ext);
    if (!is_img && !is_pdf)
        return std::nullopt;

    std::error_code ec;
    const fs::path real = fs::canonical(fs::path(source_path), ec);
    if (ec || real.empty())
        return std::nullopt;

    if (!allow_outside_roots) {
        bool allowed = false;
        for (const std::string& root : config.indexed_dirs) {
            if (path_inside_root(real, fs::path(root))) {
                allowed = true;
                break;
            }
        }
        if (!allowed)
            return std::nullopt;
    }

    if (config.is_path_excluded(real) || config.is_path_excluded(fs::path(source_path)))
        return std::nullopt;

    const auto src_info = file_status(real);
    if (!src_info || !src_info->regular || src_info->size == 0)
        return std::nullopt;
    if (is_img && src_info->size > kMaxImageThumbBytes)
        return std::nullopt;
    if (is_pdf && src_info->size > kMaxPdfThumbBytes)
        return std::nullopt;

    if (auto existing = find_cached_thumbnail(source_path, cache_dir_override))
        return existing;

    const fs::path out_dir = cache_dir_override.empty() ? thumbs_cache_dir() : cache_dir_override;
    if (!make_private_dir(out_dir))
        return std::nullopt;

    const std::string key = md5_hex(file_uri(source_path));
    const fs::path dest = out_dir / (key + ".png");
    const std::string tmp_prefix = (out_dir / (".tmp-" + key + "-" + std::to_string(::getpid())
                                               + "-" + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())))).string();
    const fs::path tmp_png(tmp_prefix + ".png");

    // A separate, restricted process reads the file.
    Argv mode = {is_img ? "image" : "pdf"};
    if (is_pdf) {
        const auto pdftoppm = which("pdftoppm"); // poppler-utils; never Ghostscript
        if (!pdftoppm)
            return std::nullopt;
        mode.push_back(*pdftoppm);
    }
    if (!run_thumbnailer(mode, real, tmp_png, std::chrono::milliseconds(is_img ? 5000 : 2000)))
        return std::nullopt;

    fs::rename(tmp_png, dest, ec);
    if (ec) {
        fs::remove(tmp_png, ec);
        return std::nullopt;
    }
    return dest.string();
}

uint64_t prune_thumbnail_cache(const fs::path& cache_dir_override, uint64_t max_bytes)
{
    const fs::path dir = cache_dir_override.empty() ? thumbs_cache_dir() : cache_dir_override;
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
        return 0;

    struct Entry {
        fs::path path;
        uint64_t size = 0;
        double mtime = 0.0;
    };
    std::vector<Entry> entries;
    uint64_t total = 0;

    for (const fs::directory_entry& de : fs::directory_iterator(dir, ec)) {
        if (ec)
            break;
        const std::string name = de.path().filename().string();
        if (!ends_with(name, ".png") || starts_with(name, ".tmp-"))
            continue;
        if (const auto info = file_status(de.path()); info && info->regular) {
            entries.push_back({de.path(), info->size, info->mtime});
            total += info->size;
        }
    }

    if (total <= max_bytes)
        return total;

    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.mtime < b.mtime;
    });
    for (const Entry& e : entries) {
        if (total <= max_bytes)
            break;
        std::error_code rm_ec;
        if (fs::remove(e.path, rm_ec))
            total = total > e.size ? total - e.size : 0;
    }
    return total;
}

ThumbnailWorkerPool::ThumbnailWorkerPool(SearchConfig config, size_t worker_count)
    : m_config(std::move(config))
{
    const size_t n = std::clamp<size_t>(worker_count, 1, 2);
    m_workers.reserve(n);
    for (size_t i = 0; i < n; ++i)
        m_workers.emplace_back([this] { worker_loop(); });
}

ThumbnailWorkerPool::~ThumbnailWorkerPool()
{
    stop();
}

void ThumbnailWorkerPool::set_config(const SearchConfig& config)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_config = config;
    m_failed.clear();
}

void ThumbnailWorkerPool::stop()
{
    if (m_stop.exchange(true))
        return;
    m_cv.notify_all();
    for (std::thread& t : m_workers) {
        if (t.joinable())
            t.join();
    }
    m_workers.clear();
}

std::map<std::string, std::string> ThumbnailWorkerPool::lookup_or_enqueue(
    const std::vector<std::string>& paths, size_t* pending)
{
    std::map<std::string, std::string> ready;
    size_t queued_count = 0;
    bool notify = false;

    for (const std::string& p : paths) {
        if (p.empty())
            continue;
        const std::string ext = lowercase_ext(p);
        if (!is_supported_image_ext(ext) && !is_pdf_ext(ext))
            continue;
        if (auto cached = find_cached_thumbnail(p)) {
            ready.emplace(p, *cached);
            continue;
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_failed.contains(p))
            continue;
        if (m_queued_or_active.contains(p)) {
            ++queued_count;
            continue;
        }
        if (m_queue.size() >= 64) {
            const std::string dropped = std::move(m_queue.front());
            m_queue.pop_front();
            m_queued_or_active.erase(dropped);
        }
        m_queue.push_back(p);
        m_queued_or_active.insert(p);
        ++queued_count;
        notify = true;
    }

    if (notify)
        m_cv.notify_all();
    if (pending)
        *pending = queued_count;
    return ready;
}

void ThumbnailWorkerPool::worker_loop()
{
    ::setpriority(PRIO_PROCESS, 0, 10);
    for (;;) {
        std::string path;
        SearchConfig cfg;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_stop.load() || !m_queue.empty(); });
            if (m_stop.load() && m_queue.empty())
                return;
            path = std::move(m_queue.front());
            m_queue.pop_front();
            cfg = m_config;
        }

        const auto generated = generate_thumbnail(path, cfg);

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_queued_or_active.erase(path);
            if (!generated) {
                if (m_failed.size() > 512)
                    m_failed.clear();
                m_failed.insert(path);
            }
        }
        if (generated && m_generated_since_prune.fetch_add(1) >= 40) {
            m_generated_since_prune.store(0);
            prune_thumbnail_cache();
        }
    }
}

namespace {

// The shortcut that was inside an AppImage.
std::string shortcut_name(const std::string& key)
{
    return key + ".desktop";
}

// The name of the files made for an application.
std::string app_icon_key(const std::string& path, const FileStatus& source)
{
    return md5_hex(file_uri(path) + '\n' + std::to_string(source.mtime) + '\n' + std::to_string(source.size));
}

bool ready(const fs::path& file)
{
    const auto made = file_status(file);
    return made && made->regular && made->size > 0;
}

} // namespace

AppEntry known_appimage(const std::string& path, const fs::path& directory)
{
    const fs::path folder = directory.empty() ? app_icons_dir() : directory;
    AppEntry app;
    app.app_id = "appimage:" + path;
    app.icon = "application-vnd.appimage";
    app.desktop_path = path;
    app.source = "appimage";
    const auto source = file_status(path);
    const std::string key = source ? app_icon_key(path, *source) : "";
    if (const fs::path icon = folder / app_icon_name(key, kAppIconSizes.back()); source && ready(icon))
        app.icon = icon.string();
    describe_appimage(app, source ? folder / shortcut_name(key) : fs::path());
    return app;
}

AppIconCache::AppIconCache(fs::path directory)
    : m_directory(directory.empty() ? app_icons_dir() : std::move(directory))
{
}

AppIconCache::~AppIconCache()
{
    m_stop.store(true);
    if (m_worker.joinable())
        m_worker.join();
}

void AppIconCache::apply(std::vector<AppEntry>& apps)
{
    if (m_finished.exchange(false))
        m_worker.join();
    const bool working = m_worker.joinable();

    std::vector<Job> jobs;
    std::unordered_set<std::string> used;
    // Whether the application stays in the list.
    const auto finish = [&](AppEntry& app) {
        if (app.icon_source.empty())
            return true;
        const bool appimage = app.source == "appimage";
        const auto source = file_status(app.icon_source);
        if (!source || !source->regular || source->size == 0 || (!appimage && source->size > kMaxImageThumbBytes))
            return !appimage;
        // An updated application has another name here, because the interface
        // keeps the pictures it already drew by their path.
        const std::string key = app_icon_key(app.icon_source, *source);
        for (const int size : kAppIconSizes)
            used.insert(app_icon_name(key, size));
        used.insert(shortcut_name(key));
        // The largest is made last: when it is there, the others are too. The
        // shortcut comes after them, because an AppImage may have no icon.
        const fs::path icon = m_directory / app_icon_name(key, kAppIconSizes.back());
        const fs::path shortcut = m_directory / shortcut_name(key);
        const bool made = ready(appimage ? shortcut : icon);
        if (made && ready(icon))
            app.icon = icon.string();
        if (made && appimage)
            describe_appimage(app, shortcut);
        if (!made && !working && !m_failed.contains(key))
            jobs.push_back({app.icon_source, key, appimage});
        return made || !appimage;
    };
    std::erase_if(apps, [&](AppEntry& app) { return !finish(app); });
    if (working)
        return;

    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(m_directory, error)) {
        std::error_code ignored;
        if (!used.contains(entry.path().filename().string()))
            fs::remove(entry.path(), ignored);
    }
    if (!jobs.empty() && make_private_dir(m_directory))
        m_worker = std::thread([this, jobs = std::move(jobs)] { make(jobs); });
}

bool AppIconCache::make_file(const Argv& mode, const Job& job, const std::string& name)
{
    const fs::path unfinished = m_directory / (".tmp-" + name);
    std::error_code error;
    if (!run_thumbnailer(mode, job.source, unfinished, std::chrono::milliseconds(5000), &m_stop))
        return false;
    fs::rename(unfinished, m_directory / name, error);
    return !error;
}

void AppIconCache::make(const std::vector<Job>& jobs)
{
    for (const Job& job : jobs) {
        bool done = true;
        for (const int size : kAppIconSizes) {
            if (m_stop.load())
                return;
            done = make_file({job.appimage ? "appimage-icon" : "image", std::to_string(size)}, job,
                             app_icon_name(job.key, size));
            if (!done)
                break;
        }
        if (m_stop.load())
            return;
        if (job.appimage)
            done = make_file({"appimage"}, job, shortcut_name(job.key));
        if (!done)
            m_failed.insert(job.key);
    }
    m_finished.store(true);
}

} // namespace search_core
