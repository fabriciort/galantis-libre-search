#include "indexer.h"

#include "mime.h"
#include "platform.h"
#include "text.h"
#include "url.h"
#include "xml.h"

#include <sys/inotify.h>
#include <sys/stat.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <set>
#include <unordered_set>

namespace search_core {
namespace {

constexpr const char* files_schema = R"(
                CREATE TABLE IF NOT EXISTS files (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    path TEXT UNIQUE NOT NULL,
                    name TEXT NOT NULL,
                    parent_dir TEXT NOT NULL,
                    is_dir INTEGER NOT NULL DEFAULT 0,
                    ext TEXT NOT NULL DEFAULT '',
                    size INTEGER NOT NULL DEFAULT 0,
                    mtime REAL NOT NULL DEFAULT 0,
                    mime TEXT NOT NULL DEFAULT '',
                    content TEXT NOT NULL DEFAULT ''
                )
                )";

constexpr const char* upsert_sql = R"(
                    INSERT INTO files(path, name, parent_dir, is_dir, ext, size, mtime, mime, content)
                    VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
                    ON CONFLICT(path) DO UPDATE SET
                        name=excluded.name,
                        parent_dir=excluded.parent_dir,
                        is_dir=excluded.is_dir,
                        ext=excluded.ext,
                        size=excluded.size,
                        mtime=excluded.mtime,
                        mime=excluded.mime,
                        content=excluded.content
                    )";

double wall_time()
{
    struct timespec now {};
    clock_gettime(CLOCK_REALTIME, &now);
    return static_cast<double>(now.tv_sec) + static_cast<double>(now.tv_nsec) * 1e-9;
}

// str(float): the shortest round-trip representation, with Python's ".0".
std::string python_float_text(double value)
{
    if (std::isnan(value))
        return "nan";
    if (std::isinf(value))
        return value < 0 ? "-inf" : "inf";
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, value);
    std::string text(buffer, result.ptr);
    if (text.find('.') == std::string::npos && text.find('e') == std::string::npos
        && text.find('E') == std::string::npos)
        text += ".0";
    return text;
}

std::string guess_or_default(std::string_view name)
{
    std::string mime = guess_mime_type(name);
    if (mime.empty())
        mime = "application/octet-stream";
    return mime;
}

std::string join_name(const std::string& directory, const std::string& name)
{
    return (fs::path(directory) / name).string();
}

struct WalkEntry {
    std::string name;
    bool is_dir = false;
    bool symlink = false;
};

// One scandir pass in readdir order, matching os.scandir().is_dir() (which
// follows symbolic links, while os.walk does not descend through them).
std::optional<std::vector<WalkEntry>> scan_directory(const fs::path& path)
{
    std::error_code error;
    fs::directory_iterator iterator(path, error);
    if (error)
        return std::nullopt;
    std::vector<WalkEntry> entries;
    const fs::directory_iterator end;
    while (iterator != end) {
        const fs::directory_entry& entry = *iterator;
        std::error_code type_error;
        WalkEntry item;
        item.name = entry.path().filename().string();
        item.is_dir = entry.is_directory(type_error);
        std::error_code link_error;
        item.symlink = entry.is_symlink(link_error);
        entries.push_back(std::move(item));
        iterator.increment(error);
        if (error)
            break;
    }
    return entries;
}

bool text_indexable(std::string_view suffix)
{
    static const std::unordered_set<std::string> extensions = {
        ".txt", ".md", ".markdown", ".rst", ".org", ".json", ".yaml", ".yml",
        ".toml", ".ini", ".cfg", ".conf", ".csv", ".tsv", ".xml", ".html",
        ".css", ".js", ".ts", ".tsx", ".jsx", ".py", ".sh", ".bash", ".zsh",
        ".c", ".h", ".cpp", ".hpp", ".rs", ".go", ".java", ".kt", ".swift",
        ".sql", ".desktop", ".service", ".log",
    };
    return extensions.contains(std::string(suffix));
}

struct PendingRow {
    std::string path;
    std::string name;
    std::string parent_dir;
    int is_dir = 0;
    std::string ext;
    int64_t size = 0;
    double mtime = 0;
    std::string mime;
    std::string content;
};

} // namespace

FileIndexStore::FileIndexStore(const SearchConfig& config, const fs::path& db_path)
    : m_config(std::make_shared<const SearchConfig>(config))
    , m_db_path(db_path.empty() ? index_db_file() : db_path)
{
    make_private_dir(m_db_path.parent_path());
    init_db();
}

FileIndexStore::~FileIndexStore() = default;

Database FileIndexStore::connect() const
{
    Database database = Database::open(m_db_path.string(), 10.0);
    database.exec("PRAGMA journal_mode=WAL;");
    database.exec("PRAGMA synchronous=NORMAL;");
    return database;
}

Database* FileIndexStore::read_db() const
{
    struct stat st{};
    if (::stat(m_db_path.c_str(), &st) != 0) {
        m_read_db.reset();
        m_read_ino = 0;
        return nullptr;
    }
    if (!m_read_db || m_read_ino != st.st_ino) {
        m_read_db.reset();
        m_read_db = Database::open_readonly(m_db_path.string(), 1.0);
        m_read_ino = st.st_ino;
    }
    return &*m_read_db;
}

void FileIndexStore::reset_read_db() const
{
    m_read_db.reset();
    m_read_ino = 0;
}

void FileIndexStore::init_db()
{
    Database database = connect();
    database.exec(files_schema);
    database.exec("CREATE INDEX IF NOT EXISTS idx_files_name ON files(name COLLATE NOCASE);");
    database.exec("CREATE INDEX IF NOT EXISTS idx_files_mtime ON files(mtime DESC);");
    database.exec("CREATE INDEX IF NOT EXISTS idx_files_appimage ON files(path) WHERE ext = '.appimage';");
    database.exec(R"(
                CREATE VIRTUAL TABLE IF NOT EXISTS files_fts USING fts5(
                    name,
                    parent_dir,
                    content,
                    content='files',
                    content_rowid='id',
                    tokenize='unicode61 remove_diacritics 2'
                )
                )");
    database.exec(R"(
                CREATE TRIGGER IF NOT EXISTS files_ai AFTER INSERT ON files BEGIN
                    INSERT INTO files_fts(rowid, name, parent_dir, content)
                    VALUES (new.id, new.name, new.parent_dir, new.content);
                END;
                )");
    database.exec(R"(
                CREATE TRIGGER IF NOT EXISTS files_ad AFTER DELETE ON files BEGIN
                    INSERT INTO files_fts(files_fts, rowid, name, parent_dir, content)
                    VALUES ('delete', old.id, old.name, old.parent_dir, old.content);
                END;
                )");
    database.exec(R"(
                CREATE TRIGGER IF NOT EXISTS files_au AFTER UPDATE ON files BEGIN
                    INSERT INTO files_fts(files_fts, rowid, name, parent_dir, content)
                    VALUES ('delete', old.id, old.name, old.parent_dir, old.content);
                    INSERT INTO files_fts(rowid, name, parent_dir, content)
                    VALUES (new.id, new.name, new.parent_dir, new.content);
                END;
                )");
    database.exec(R"(
                CREATE TABLE IF NOT EXISTS index_meta (
                    key TEXT PRIMARY KEY,
                    value TEXT NOT NULL
                )
                )");
}

void FileIndexStore::set_config(const SearchConfig& config)
{
    m_config = std::make_shared<const SearchConfig>(config);
}

Json FileIndexStore::get_stats() const
{
    try {
        Database database = connect();
        int64_t total = 0;
        {
            Statement count = database.prepare("SELECT COUNT(*) FROM files");
            if (count.step())
                total = count.column_int(0);
        }
        std::map<std::string, std::string, std::less<>> meta;
        {
            Statement select = database.prepare("SELECT key, value FROM index_meta");
            while (select.step())
                meta[select.column_text(0)] = select.column_text(1);
        }
        double last_indexed = 0;
        if (const auto found = meta.find("last_indexed"); found != meta.end()) {
            const auto parsed = parse_float(found->second);
            last_indexed = parsed.value_or(0);
        }
        const auto status = meta.find("status");
        const bool indexing = m_indexing.load() || (status != meta.end() && status->second == "indexing");
        std::string phase;
        std::string current_dir;
        {
            std::lock_guard<std::mutex> pguard(m_progress_lock);
            phase = m_phase;
            current_dir = m_current_dir;
        }
        int64_t db_size_bytes = 0;
        if (const auto st = file_status(m_db_path))
            db_size_bytes = static_cast<int64_t>(st->size);

        Json stats = Json::object();
        stats.insert("total_files", total);
        stats.insert("indexing", indexing);
        stats.insert("last_indexed", last_indexed);
        stats.insert("processed", m_processed.load());
        stats.insert("estimated_total", std::max<int64_t>(m_estimated_total.load(), total));
        stats.insert("phase", indexing ? (phase.empty() ? std::string("indexing") : phase) : std::string("ready"));
        stats.insert("current_dir", current_dir);
        stats.insert("db_size_bytes", db_size_bytes);
        return stats;
    } catch (const SqliteError&) {
        Json stats = Json::object();
        stats.insert("total_files", static_cast<int64_t>(0));
        stats.insert("indexing", m_indexing.load());
        stats.insert("last_indexed", 0.0);
        stats.insert("processed", m_processed.load());
        stats.insert("estimated_total", m_estimated_total.load());
        stats.insert("phase", std::string("ready"));
        stats.insert("current_dir", std::string());
        stats.insert("db_size_bytes", static_cast<int64_t>(0));
        return stats;
    }
}

bool FileIndexStore::vacuum()
{
    if (m_indexing.load())
        return false;
    std::lock_guard<std::mutex> guard(m_lock);
    {
        std::lock_guard<std::mutex> read_guard(m_read_lock);
        reset_read_db();
    }
    try {
        Database database = connect();
        database.exec("PRAGMA wal_checkpoint(TRUNCATE);");
        database.exec("VACUUM;");
        return true;
    } catch (const SqliteError&) {
        return false;
    }
}

void FileIndexStore::set_meta(Database& database, const std::string& key, const std::string& value)
{
    Statement statement = database.prepare(
        "INSERT INTO index_meta(key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    statement.bind(1, key);
    statement.bind(2, value);
    statement.step();
}

std::string FileIndexStore::read_text_snippet(const fs::path& path, int64_t size) const
{
    if (!config()->index_file_contents)
        return {};
    if (!text_indexable(lower(path_suffix(path.string()))))
        return {};
    if (size <= 0 || size > static_cast<int64_t>(config()->max_content_file_kb) * 1024)
        return {};
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return {};
    std::string data(16384, '\0');
    stream.read(data.data(), static_cast<std::streamsize>(data.size()));
    data.resize(static_cast<size_t>(stream.gcount()));
    if (data.find('\0') != std::string::npos)
        return {};
    return utf8_sanitize(data, false);
}

bool FileIndexStore::upsert_path(const fs::path& path)
{
    if (config()->is_path_excluded(path))
        return false;
    const auto status = file_status(path);
    if (!status) {
        remove_path(path.string());
        return false;
    }

    const bool is_dir = path_is_dir(path);
    const std::string ext = is_dir ? std::string() : lower(path_suffix(path.string()));
    const std::string mime = is_dir ? "inode/directory" : guess_or_default(path.filename().string());
    const std::string content = is_dir ? std::string() : read_text_snippet(path, static_cast<int64_t>(status->size));

    std::lock_guard<std::mutex> guard(m_lock);
    Database database = connect();
    Statement statement = database.prepare(upsert_sql);
    statement.bind(1, path.string());
    statement.bind(2, path.filename().string());
    statement.bind(3, path.parent_path().string());
    statement.bind(4, static_cast<int64_t>(is_dir ? 1 : 0));
    statement.bind(5, ext);
    statement.bind(6, static_cast<int64_t>(status->size));
    statement.bind(7, status->mtime);
    statement.bind(8, mime);
    statement.bind(9, content);
    statement.step();
    return true;
}

void FileIndexStore::remove_path(const std::string& path)
{
    std::string trimmed = path;
    while (!trimmed.empty() && trimmed.back() == '/')
        trimmed.pop_back();
    std::lock_guard<std::mutex> guard(m_lock);
    Database database = connect();
    Statement statement = database.prepare("DELETE FROM files WHERE path = ? OR path LIKE ?");
    statement.bind(1, path);
    statement.bind(2, trimmed + "/%");
    statement.step();
}

int64_t FileIndexStore::rebuild_index(const std::atomic<bool>* stop)
{
    struct IndexingGuard {
        FileIndexStore& self;
        ~IndexingGuard()
        {
            std::lock_guard<std::mutex> pguard(self.m_progress_lock);
            self.m_phase = "ready";
            self.m_current_dir.clear();
            self.m_indexing = false;
        }
    } guard {*this};
    m_indexing = true;
    m_processed = 0;
    {
        std::lock_guard<std::mutex> pguard(m_progress_lock);
        m_phase = "indexing";
        m_current_dir.clear();
    }

    int64_t count = 0;
    std::unordered_set<std::string> seen_paths;
    std::vector<PendingRow> batch;
    bool aborted = false;

    auto flush_batch = [&]() {
        if (batch.empty())
            return;
        std::lock_guard<std::mutex> lock(m_lock);
        Database database = connect();
        database.exec("BEGIN");
        try {
            Statement statement = database.prepare(upsert_sql);
            for (const PendingRow& row : batch) {
                statement.bind(1, row.path);
                statement.bind(2, row.name);
                statement.bind(3, row.parent_dir);
                statement.bind(4, static_cast<int64_t>(row.is_dir));
                statement.bind(5, row.ext);
                statement.bind(6, row.size);
                statement.bind(7, row.mtime);
                statement.bind(8, row.mime);
                statement.bind(9, row.content);
                statement.step();
                statement.reset();
            }
            database.exec("COMMIT");
        } catch (...) {
            database.exec("ROLLBACK");
            throw;
        }
        batch.clear();
    };

    std::map<std::string, double, std::less<>> existing;
    {
        Database database = connect();
        set_meta(database, "status", "indexing");
        Statement select = database.prepare("SELECT path, mtime FROM files");
        while (select.step())
            existing[select.column_text(0)] = select.column_double(1);
    }
    m_estimated_total = static_cast<int64_t>(existing.size());

    std::function<bool(const std::string&, bool)> visit = [&](const std::string& dirpath,
                                                              bool is_root) -> bool {
        if (stop && stop->load()) {
            aborted = true;
            return false;
        }
        {
            std::lock_guard<std::mutex> pguard(m_progress_lock);
            m_current_dir = dirpath;
        }
        const auto scanned = scan_directory(fs::path(dirpath));
        if (!scanned)
            return true;

        std::vector<std::pair<std::string, bool>> dirnames; // name, is_symlink
        std::vector<std::string> filenames;
        for (const WalkEntry& entry : *scanned) {
            if (entry.is_dir)
                dirnames.emplace_back(entry.name, entry.symlink);
            else
                filenames.push_back(entry.name);
        }

        if (!is_root) {
            seen_paths.insert(dirpath);
            if (const auto status = file_status(fs::path(dirpath))) {
                const auto known = existing.find(dirpath);
                if (known == existing.end() || known->second != status->mtime) {
                    PendingRow row;
                    row.path = dirpath;
                    row.name = path_name(dirpath);
                    row.parent_dir = path_parent(dirpath);
                    row.is_dir = 1;
                    row.mtime = status->mtime;
                    row.mime = "inode/directory";
                    batch.push_back(std::move(row));
                }
                ++count;
                m_processed = count;
            }
        }

        for (const std::string& fname : filenames) {
            if (count >= config()->max_indexed_files)
                break;
            const std::string fstr = join_name(dirpath, fname);
            if (config()->is_path_excluded(fs::path(fstr)))
                continue;
            seen_paths.insert(fstr);
            ++count;
            m_processed = count;
            const auto status = file_status(fs::path(fstr));
            if (!status)
                continue;
            const auto known = existing.find(fstr);
            if (known != existing.end() && known->second == status->mtime)
                continue;
            PendingRow row;
            row.path = fstr;
            row.name = fname;
            row.parent_dir = dirpath;
            row.ext = lower(path_suffix(fname));
            row.size = static_cast<int64_t>(status->size);
            row.mtime = status->mtime;
            row.mime = guess_or_default(fname);
            row.content = read_text_snippet(fs::path(fstr), static_cast<int64_t>(status->size));
            batch.push_back(std::move(row));
            if (batch.size() >= 300)
                flush_batch();
        }
        if (count >= config()->max_indexed_files)
            return false;

        for (const auto& [dirname, symlink] : dirnames) {
            if (symlink)
                continue; // os.walk(followlinks=False) never descends links
            const std::string child = join_name(dirpath, dirname);
            if (config()->is_path_excluded(fs::path(child)))
                continue;
            if (!visit(child, false))
                return false;
        }
        return true;
    };

    const auto roots = config(); // keeps the list alive during the walk
    for (const std::string& root_raw : roots->indexed_dirs) {
        const std::string root = pure_path(expand_user(root_raw));
        if (!path_is_dir(fs::path(root)))
            continue;
        if (!visit(root, true)) {
            if (aborted)
                return count;
            // max_indexed_files: Python only breaks the walk of this root
            continue;
        }
    }

    flush_batch();

    std::vector<std::string> stale;
    for (const auto& entry : existing) {
        if (!seen_paths.contains(entry.first))
            stale.push_back(entry.first);
    }
    if (!stale.empty()) {
        {
            std::lock_guard<std::mutex> pguard(m_progress_lock);
            m_phase = "pruning";
        }
        std::lock_guard<std::mutex> lock(m_lock);
        Database database = connect();
        for (size_t i = 0; i < stale.size(); i += 500) {
            const size_t end = std::min(stale.size(), i + 500);
            std::string sql = "DELETE FROM files WHERE path IN (";
            for (size_t j = i; j < end; ++j) {
                if (j != i)
                    sql += ",";
                sql += "?";
            }
            sql += ")";
            Statement statement = database.prepare(sql);
            for (size_t j = i; j < end; ++j)
                statement.bind(static_cast<int>(j - i + 1), stale[j]);
            statement.step();
        }
    }

    m_processed = count;
    m_estimated_total = count;
    {
        Database database = connect();
        set_meta(database, "status", "ready");
        set_meta(database, "last_indexed", python_float_text(wall_time()));
    }
    m_indexed_count = count;
    return count;
}

std::vector<FileEntry> FileIndexStore::search(std::string_view query, size_t limit, bool dirs_only,
                                              std::string_view mime_pattern, bool names_only)
{
    const std::string q = strip(query);
    if (q.empty() && !dirs_only && mime_pattern.empty())
        return recent_files(limit);

    std::vector<std::string> tokens;
    {
        std::string cleaned = replace_all(replace_all(q, "\"", " "), "'", " ");
        for (const std::string& token : split_ws(cleaned)) {
            if (!token.empty())
                tokens.push_back(token);
        }
    }
    if (!q.empty() && tokens.empty())
        return {};

    std::string fts_terms;
    for (size_t i = 0; i < tokens.size() && i < 6; ++i) {
        if (i != 0)
            fts_terms += " AND ";
        fts_terms += "\"" + tokens[i] + "\"*";
    }
    const std::string like_pat = "%" + q + "%";

    std::vector<std::pair<std::string, FileEntry>> found;
    std::unordered_set<std::string> seen;
    auto record = [&](FileEntry entry) {
        if (seen.insert(entry.path).second)
            found.emplace_back(entry.path, std::move(entry));
    };

    const std::string dir_filter = dirs_only ? "AND is_dir = 1" : "";
    const bool has_mime = !mime_pattern.empty();

    try {
        std::lock_guard<std::mutex> read_guard(m_read_lock);
        Database* db_ptr = read_db();
        if (!db_ptr)
            return {};
        Database& database = *db_ptr;

        auto read_row = [](Statement& select) {
            FileEntry entry;
            entry.path = select.column_text(0);
            entry.name = select.column_text(1);
            entry.parent_dir = select.column_text(2);
            entry.is_dir = select.column_int(3) != 0;
            entry.ext = select.column_text(4);
            entry.size = select.column_int(5);
            entry.mtime = select.column_double(6);
            entry.mime = select.column_text(7);
            return entry;
        };

        // Fast path: exploit idx_files_name (COLLATE NOCASE) with a prefix range scan
        // before falling back to a full-table substring LIKE scan.
        const bool can_prefix_index = !q.empty()
            && static_cast<unsigned char>(q[0]) < 128
            && q.find('%') == std::string::npos
            && q.find('_') == std::string::npos;
        if (can_prefix_index) {
            std::string sql = "SELECT path, name, parent_dir, is_dir, ext, size, mtime, mime FROM files "
                              "WHERE name LIKE ? COLLATE NOCASE "
                + dir_filter
                + (has_mime ? " AND mime LIKE ?" : "")
                + " ORDER BY CASE WHEN lower(name) = lower(?) THEN 0 ELSE 1 END, mtime DESC LIMIT ?";
            Statement select = database.prepare(sql);
            int parameter = 1;
            select.bind(parameter++, q + "%");
            if (has_mime)
                select.bind(parameter++, std::string(mime_pattern));
            select.bind(parameter++, q);
            select.bind(parameter++, static_cast<int64_t>(limit));
            while (select.step())
                record(read_row(select));
        }

        if (found.size() < limit) {
            std::string sql = "SELECT path, name, parent_dir, is_dir, ext, size, mtime, mime FROM files "
                              "WHERE name LIKE ? COLLATE NOCASE "
                + dir_filter
                + (has_mime ? " AND mime LIKE ?" : "")
                + " ORDER BY CASE WHEN lower(name) = lower(?) THEN 0 "
                  "WHEN lower(name) LIKE lower(?) THEN 1 ELSE 2 END, mtime DESC LIMIT ?";
            Statement select = database.prepare(sql);
            int parameter = 1;
            select.bind(parameter++, like_pat);
            if (has_mime)
                select.bind(parameter++, std::string(mime_pattern));
            select.bind(parameter++, q);
            select.bind(parameter++, q + "%");
            select.bind(parameter++, static_cast<int64_t>(limit));
            while (select.step())
                record(read_row(select));
        }

        // Skip single-character FTS prefix scans (175-343 ms on large content indexes).
        const bool allow_fts = !tokens.empty() && !names_only && found.size() < limit
            && (tokens.size() > 1 || cp_length(tokens[0]) >= 2);
        if (allow_fts) {
            try {
                std::string sql =
                    "SELECT f.path, f.name, f.parent_dir, f.is_dir, f.ext, f.size, f.mtime, f.mime, "
                    "snippet(files_fts, 2, '[', ']', '…', 12) "
                    "FROM files_fts JOIN files f ON f.id = files_fts.rowid "
                    "WHERE files_fts MATCH ? "
                    + dir_filter + (has_mime ? " AND f.mime LIKE ?" : "")
                    + " ORDER BY bm25(files_fts, 10.0, 2.0, 1.0), f.mtime DESC LIMIT ?";
                Statement select = database.prepare(sql);
                int parameter = 1;
                select.bind(parameter++, fts_terms);
                if (has_mime)
                    select.bind(parameter++, std::string(mime_pattern));
                select.bind(parameter++, static_cast<int64_t>(limit));
                while (select.step()) {
                    FileEntry entry = read_row(select);
                    entry.snippet = select.column_null(8) ? std::string() : select.column_text(8);
                    record(std::move(entry));
                }
            } catch (const SqliteError&) {
                // malformed FTS query: Python caught OperationalError here
            }
        }
    } catch (const SqliteError&) {
        std::lock_guard<std::mutex> read_guard(m_read_lock);
        reset_read_db();
    }

    if (!(has_mime || names_only) && config()->enable_plocate_fallback && found.size() < limit
        && cp_length(q) >= 3) {
        const std::string tool = which("plocate").value_or(which("locate").value_or(""));
        if (!tool.empty()) {
            const auto output = run_capture(
                {tool, "-i", "-l", std::to_string(limit), q}, std::chrono::milliseconds(600));
            if (output) {
                const std::string decoded = utf8_sanitize(output->out, false);
                if (decoded.size() == output->out.size()) {
                    const std::string home = home_directory();
                    for (const std::string& raw_line : splitlines(decoded)) {
                        if (found.size() >= limit)
                            break;
                        if (!starts_with(raw_line, home) || seen.contains(raw_line))
                            continue;
                        const std::string line = pure_path(raw_line);
                        const fs::path path(line);
                        if (config()->is_path_excluded(path) || !path_exists(path))
                            continue;
                        const bool is_dir = path_is_dir(path);
                        if (dirs_only && !is_dir)
                            continue;
                        const auto status = follow_status(path);
                        if (!status)
                            continue;
                        FileEntry entry;
                        entry.path = line;
                        entry.name = path_name(line);
                        entry.parent_dir = path_parent(line);
                        entry.is_dir = is_dir;
                        entry.ext = is_dir ? std::string() : lower(path_suffix(entry.name));
                        entry.size = is_dir ? 0 : static_cast<int64_t>(status->size);
                        entry.mtime = status->mtime;
                        entry.mime = is_dir ? "inode/directory" : guess_or_default(entry.name);
                        record(std::move(entry));
                    }
                }
            }
        }
    }

    std::vector<FileEntry> results;
    for (size_t i = 0; i < found.size() && i < limit; ++i)
        results.push_back(std::move(found[i].second));
    return results;
}

std::vector<FileEntry> FileIndexStore::recent_files(size_t limit)
{
    std::vector<std::pair<std::string, FileEntry>> entries;
    std::unordered_set<std::string> seen;
    auto add = [&](FileEntry entry) {
        if (seen.insert(entry.path).second)
            entries.emplace_back(entry.path, std::move(entry));
    };

    const fs::path xbel = (env("XDG_DATA_HOME") && !env("XDG_DATA_HOME")->empty()
                               ? fs::path(*env("XDG_DATA_HOME"))
                               : fs::path(home_directory()) / ".local" / "share")
        / "recently-used.xbel";
    if (path_exists(xbel) && !path_is_dir(xbel)) {
        try {
            const auto contents = read_file(xbel);
            const auto tree = contents ? xml_parse(*contents) : std::nullopt;
            if (tree) {
                std::vector<const XmlNode*> bookmarks;
                for (const XmlNode& child : tree->children) {
                    if (child.name == "bookmark")
                        bookmarks.push_back(&child);
                }
                auto modified = [](const XmlNode* node) {
                    const std::string* value = node->attribute("modified");
                    return value ? *value : std::string();
                };
                std::stable_sort(bookmarks.begin(), bookmarks.end(),
                                 [&](const XmlNode* left, const XmlNode* right) {
                                     return modified(left) > modified(right);
                                 });
                for (const XmlNode* bookmark : bookmarks) {
                    if (entries.size() >= limit)
                        break;
                    const std::string* href = bookmark->attribute("href");
                    const std::string url = href ? *href : "";
                    if (!starts_with(url, "file://"))
                        continue;
                    const UrlParts parts = urlsplit(url);
                    const fs::path fpath = pure_path(percent_decode(parts.path));
                    if (!path_exists(fpath) || config()->is_path_excluded(fpath))
                        continue;
                    const auto status = follow_status(fpath);
                    if (!status)
                        continue;
                    const bool is_dir = path_is_dir(fpath);
                    FileEntry entry;
                    entry.path = fpath.string();
                    entry.name = fpath.filename().string();
                    entry.parent_dir = fpath.parent_path().string();
                    entry.is_dir = is_dir;
                    entry.ext = is_dir ? std::string() : lower(path_suffix(entry.name));
                    entry.size = is_dir ? 0 : static_cast<int64_t>(status->size);
                    entry.mtime = status->mtime;
                    entry.mime = is_dir ? "inode/directory" : guess_or_default(entry.name);
                    entry.from_recent = true;
                    add(std::move(entry));
                }
            }
        } catch (const std::exception&) {
            // ET.ParseError and the other failures were all swallowed
        }
    }

    if (entries.size() < limit) {
        try {
            std::lock_guard<std::mutex> read_guard(m_read_lock);
            Database* db_ptr = read_db();
            if (db_ptr) {
                Statement select = db_ptr->prepare(
                    "SELECT path, name, parent_dir, is_dir, ext, size, mtime, mime FROM files "
                    "WHERE is_dir = 0 ORDER BY mtime DESC LIMIT ?");
                select.bind(1, static_cast<int64_t>(limit));
                while (select.step()) {
                    const std::string path = select.column_text(0);
                    if (seen.contains(path) || !path_exists(fs::path(path)))
                        continue;
                    FileEntry entry;
                    entry.path = path;
                    entry.name = select.column_text(1);
                    entry.parent_dir = select.column_text(2);
                    entry.is_dir = select.column_int(3) != 0;
                    entry.ext = select.column_text(4);
                    entry.size = select.column_int(5);
                    entry.mtime = select.column_double(6);
                    entry.mime = select.column_text(7);
                    add(std::move(entry));
                }
            }
        } catch (const SqliteError&) {
            std::lock_guard<std::mutex> read_guard(m_read_lock);
            reset_read_db();
        }
    }

    std::vector<FileEntry> results;
    for (size_t i = 0; i < entries.size() && i < limit; ++i)
        results.push_back(std::move(entries[i].second));
    return results;
}

std::vector<std::string> FileIndexStore::appimage_paths(size_t limit)
{
    std::vector<std::string> paths;
    std::lock_guard<std::mutex> read_guard(m_read_lock);
    try {
        if (Database* database = read_db()) {
            Statement select = database->prepare(
                "SELECT path FROM files WHERE ext = '.appimage' ORDER BY path LIMIT ?");
            select.bind(1, static_cast<int64_t>(limit));
            while (select.step())
                paths.push_back(select.column_text(0));
        }
    } catch (const SqliteError&) {
        reset_read_db();
    }
    return paths;
}

std::vector<FileEntry> FileIndexStore::files_by_mimes(const std::vector<std::string>& mimes,
                                                      std::string_view query, size_t limit)
{
    std::vector<std::string> clean_mimes;
    for (const std::string& raw : mimes) {
        const std::string m = lower(strip(raw));
        if (!m.empty() && m != "inode/directory"
            && std::find(clean_mimes.begin(), clean_mimes.end(), m) == clean_mimes.end()) {
            clean_mimes.push_back(m);
        }
    }
    if (clean_mimes.empty() || limit == 0)
        return {};

    auto mime_matches = [&](const std::string& candidate) {
        const std::string c = lower(candidate);
        for (const std::string& m : clean_mimes) {
            if (!m.empty() && m.back() == '/') {
                if (starts_with(c, m))
                    return true;
            } else if (!m.empty() && m.back() == '*') {
                if (starts_with(c, m.substr(0, m.size() - 1)))
                    return true;
            } else if (c == m) {
                return true;
            }
        }
        return false;
    };

    const std::string q = strip(query);
    const std::string q_lower = lower(q);
    std::vector<FileEntry> out;
    std::unordered_set<std::string> seen;
    auto push = [&](FileEntry e) {
        if (e.is_dir || !mime_matches(e.mime))
            return;
        if (!q_lower.empty() && lower(e.name).find(q_lower) == std::string::npos)
            return;
        if (seen.insert(e.path).second)
            out.push_back(std::move(e));
    };

    for (FileEntry& f : recent_files(std::max<size_t>(limit * 3, 60))) {
        if (out.size() >= limit)
            break;
        push(std::move(f));
    }

    if (out.size() < limit) {
        try {
            std::lock_guard<std::mutex> read_guard(m_read_lock);
            Database* db_ptr = read_db();
            if (db_ptr) {
                std::string sql =
                    "SELECT path, name, parent_dir, is_dir, ext, size, mtime, mime FROM files "
                    "WHERE is_dir = 0 AND (";
                for (size_t i = 0; i < clean_mimes.size(); ++i) {
                    if (i) sql += " OR ";
                    const std::string& m = clean_mimes[i];
                    sql += (m.back() == '/' || m.back() == '*') ? "lower(mime) LIKE ?" : "lower(mime) = ?";
                }
                sql += ")";
                if (!q.empty())
                    sql += " AND name LIKE ? COLLATE NOCASE";
                sql += " ORDER BY mtime DESC LIMIT ?";
                Statement select = db_ptr->prepare(sql);
                int idx = 1;
                for (const std::string& m : clean_mimes) {
                    if (m.back() == '/')
                        select.bind(idx++, m + "%");
                    else if (m.back() == '*')
                        select.bind(idx++, m.substr(0, m.size() - 1) + "%");
                    else
                        select.bind(idx++, m);
                }
                if (!q.empty())
                    select.bind(idx++, "%" + q + "%");
                select.bind(idx++, static_cast<int64_t>(limit));
                while (select.step() && out.size() < limit) {
                    const std::string path = select.column_text(0);
                    if (seen.contains(path) || !path_exists(fs::path(path)))
                        continue;
                    FileEntry entry;
                    entry.path = path;
                    entry.name = select.column_text(1);
                    entry.parent_dir = select.column_text(2);
                    entry.is_dir = select.column_int(3) != 0;
                    entry.ext = select.column_text(4);
                    entry.size = select.column_int(5);
                    entry.mtime = select.column_double(6);
                    entry.mime = select.column_text(7);
                    push(std::move(entry));
                }
            }
        } catch (const SqliteError&) {
            std::lock_guard<std::mutex> read_guard(m_read_lock);
            reset_read_db();
        }
    }
    return out;
}

// ------------------------------------------------------------------ inotify --

LinuxInotifyWatcher::LinuxInotifyWatcher(FileIndexStore& store, size_t max_watches)
    : m_store(store)
    , m_max_watches(max_watches)
{
}

LinuxInotifyWatcher::~LinuxInotifyWatcher()
{
    stop();
}

bool LinuxInotifyWatcher::start()
{
    m_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (m_fd < 0)
        return false;
    register_roots();
    m_thread = std::thread([this] { loop(); });
    return true;
}

void LinuxInotifyWatcher::stop()
{
    m_stop = true;
    const int fd = m_fd.exchange(-1);
    if (fd >= 0)
        ::close(fd);
    if (m_thread.joinable())
        m_thread.join();
}

void LinuxInotifyWatcher::add_watch(const fs::path& directory)
{
    if (m_fd < 0 || m_watches.size() >= m_max_watches)
        return;
    if (m_store.config()->is_path_excluded(directory))
        return;
    const int wd = inotify_add_watch(m_fd, directory.c_str(),
                                     IN_CLOSE_WRITE | IN_MOVED_FROM | IN_MOVED_TO | IN_CREATE | IN_DELETE);
    if (wd >= 0)
        m_watches[wd] = directory;
}

void LinuxInotifyWatcher::register_roots()
{
    std::function<void(const std::string&)> walk = [&](const std::string& dirpath) {
        const auto scanned = scan_directory(fs::path(dirpath));
        if (!scanned)
            return;
        std::vector<std::string> dirnames;
        for (const WalkEntry& entry : *scanned) {
            if (!entry.is_dir)
                continue;
            const std::string child = join_name(dirpath, entry.name);
            if (m_store.config()->is_path_excluded(fs::path(child)))
                continue;
            add_watch(fs::path(child));
            if (m_watches.size() >= m_max_watches)
                return;
            dirnames.push_back(child);
        }
        for (const std::string& child : dirnames) {
            walk(child);
            if (m_watches.size() >= m_max_watches)
                return;
        }
    };
    const auto roots = m_store.config();
    for (const std::string& root_raw : roots->indexed_dirs) {
        const std::string root = pure_path(expand_user(root_raw));
        if (!path_is_dir(fs::path(root)))
            continue;
        add_watch(fs::path(root));
        walk(root);
        if (m_watches.size() >= m_max_watches)
            return;
    }
}

void LinuxInotifyWatcher::loop()
{
    while (!m_stop) {
        const int fd = m_fd;
        if (fd < 0)
            break;
        struct pollfd descriptor {
            fd, POLLIN, 0
        };
        const int ready = poll(&descriptor, 1, 1000);
        if (ready <= 0)
            continue;
        char buffer[16384];
        const ssize_t length = ::read(fd, buffer, sizeof buffer);
        if (length <= 0)
            continue;
        size_t offset = 0;
        while (offset + sizeof(struct inotify_event) <= static_cast<size_t>(length)) {
            struct inotify_event event {};
            std::memcpy(&event, buffer + offset, sizeof event);
            offset += sizeof event;
            std::string name;
            if (event.len > 0 && offset + event.len <= static_cast<size_t>(length)) {
                name.assign(buffer + offset, event.len);
                offset += event.len;
                const size_t end = name.find_last_not_of('\0');
                name.resize(end == std::string::npos ? 0 : end + 1);
            }
            const auto parent = m_watches.find(event.wd);
            if (parent == m_watches.end() || name.empty())
                continue;
            const fs::path target = parent->second / name;
            if (event.mask & (IN_DELETE | IN_MOVED_FROM)) {
                m_store.remove_path(target.string());
            } else if (event.mask & (IN_CREATE | IN_CLOSE_WRITE | IN_MOVED_TO)) {
                if (event.mask & IN_ISDIR)
                    add_watch(target);
                m_store.upsert_path(target);
            }
        }
    }
}

} // namespace search_core
