#include "migration.h"

#include "i18n.h"
#include "config.h"
#include "json_util.h"
#include "platform.h"
#include "shortcuts.h"
#include "sqlite.h"
#include "text.h"

#include <sqlite3.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iostream>
#include <thread>

namespace search_core {
namespace {

constexpr const char* kLegacyName = "cutefish-search";
constexpr const char* kLegacyBinary = "/usr/bin/cutefish-search";
constexpr const char* kLegacyAutostart = "cutefish-search-autostart.desktop";
constexpr const char* kLegacySockets[] = {"cutefish-search-ui.sock", "cutefish-search-daemon.sock"};
constexpr const char* kPartialSuffix = ".migrating";
constexpr uint64_t kFreeSpaceMargin = 64ULL << 20;

fs::path marker_file() { return data_dir() / "migration.json"; }

class Descriptor
{
public:
    explicit Descriptor(int fd)
        : m_fd(fd)
    {
    }
    ~Descriptor()
    {
        if (m_fd >= 0)
            ::close(m_fd);
    }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    int get() const { return m_fd; }

private:
    int m_fd;
};

// What went wrong decides whether it is worth trying again.
enum class CopyResult { Copied, Damaged, Failed };

bool sync_path(const fs::path& path, int flags)
{
    const Descriptor file(::open(path.c_str(), flags | O_CLOEXEC));
    return file.get() >= 0 && ::fsync(file.get()) == 0;
}

void remove_partial(const fs::path& partial)
{
    std::error_code error;
    for (const char* suffix : {"", "-wal", "-shm", "-journal"})
        fs::remove(partial.string() + suffix, error);
}

bool publish(const fs::path& partial, const fs::path& target)
{
    return ::chmod(partial.c_str(), 0600) == 0 && sync_path(partial, O_RDONLY)
        && ::rename(partial.c_str(), target.c_str()) == 0
        && sync_path(target.parent_path(), O_RDONLY | O_DIRECTORY);
}

bool is_damage(int code)
{
    code &= 0xff;
    return code == SQLITE_CORRUPT || code == SQLITE_NOTADB;
}

// The backup API gives one consistent snapshot, including what is still in
// the write-ahead log, even if the old program has the database open.
CopyResult copy_database(const fs::path& source, const fs::path& target)
{
    const fs::path partial = target.string() + kPartialSuffix;
    remove_partial(partial);
    CopyResult result = CopyResult::Failed;
    try {
        const Database from = Database::open_readonly(source.string(), 5.0);
        Database to = Database::open(partial.string(), 5.0);
        ::chmod(partial.c_str(), 0600);
        int code = SQLITE_ERROR;
        if (sqlite3_backup* backup = sqlite3_backup_init(to.handle(), "main", from.handle(), "main")) {
            // One step copies everything; retry only while the source is busy.
            for (int attempt = 0; attempt < 50; ++attempt) {
                code = sqlite3_backup_step(backup, -1);
                if (code != SQLITE_BUSY && code != SQLITE_LOCKED)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            const int finished = sqlite3_backup_finish(backup);
            if (code == SQLITE_DONE)
                code = finished;
        } else {
            code = sqlite3_extended_errcode(to.handle());
        }
        if (is_damage(code))
            result = CopyResult::Damaged;
        if (code == SQLITE_OK) {
            Statement check = to.prepare("PRAGMA quick_check(1)");
            result = check.step() && check.column_text(0) == "ok" ? CopyResult::Copied
                                                                   : CopyResult::Damaged;
        }
    } catch (const SqliteError&) {
        // Opening does not read the file: a file that is not a database only
        // fails here, on the first query.
        std::ifstream stream(source, std::ios::binary);
        std::string header(16, ' ');
        if (stream.read(header.data(), 16) || stream.gcount() > 0) {
            if (header != std::string("SQLite format 3\0", 16))
                result = CopyResult::Damaged;
        }
    }
    if (result == CopyResult::Copied && !publish(partial, target))
        result = CopyResult::Failed;
    if (result != CopyResult::Copied)
        remove_partial(partial);
    return result;
}

CopyResult copy_plain_file(const fs::path& source, const fs::path& target, bool durable)
{
    const fs::path partial = target.string() + kPartialSuffix;
    std::error_code error;
    fs::remove(partial, error);
    fs::copy_file(source, partial, fs::copy_options::overwrite_existing, error);
    if (error) {
        fs::remove(partial, error);
        return CopyResult::Failed;
    }
    const bool moved = durable
        ? publish(partial, target)
        : ::chmod(partial.c_str(), 0600) == 0 && ::rename(partial.c_str(), target.c_str()) == 0;
    if (!moved)
        fs::remove(partial, error);
    return moved ? CopyResult::Copied : CopyResult::Failed;
}

// The old program saved every setting, so its default blur is in the file even
// if nobody chose it. That value becomes the current default.
CopyResult copy_settings(const fs::path& source, const fs::path& target)
{
    constexpr int kLegacyDefaultBlur = 50;
    const auto contents = read_file(source);
    auto settings = contents ? Json::parse(*contents) : std::nullopt;
    if (!settings || !settings->isObject() || !(*settings)["blur_strength"].isNumber()
        || (*settings)["blur_strength"].toInt() != kLegacyDefaultBlur)
        return copy_plain_file(source, target, true);
    settings->insert("blur_strength", SearchConfig::kDefaultBlurStrength);
    const fs::path partial = target.string() + kPartialSuffix;
    if (write_file_atomic(partial, json_dump_line(*settings) + "\n",
                          fs::perms::owner_read | fs::perms::owner_write)
        && publish(partial, target))
        return CopyResult::Copied;
    remove_partial(partial);
    return CopyResult::Failed;
}

// The index can be rebuilt: do not fill the disk for it.
bool has_room_for(const fs::path& source, const fs::path& directory)
{
    std::error_code error;
    uint64_t needed = kFreeSpaceMargin;
    for (const char* suffix : {"", "-wal"}) {
        const uint64_t size = fs::file_size(source.string() + suffix, error);
        needed += error ? 0 : size;
    }
    const fs::space_info space = fs::space(directory, error);
    return error || space.available >= needed;
}

void copy_thumbnails(const fs::path& from, const fs::path& to, MigrationReport& report)
{
    std::error_code error;
    fs::directory_iterator entries(from, error);
    if (error || !make_private_dir(cache_dir()) || !make_private_dir(to))
        return;
    size_t copied = 0;
    for (const fs::directory_iterator end; entries != end; entries.increment(error)) {
        if (error)
            break;
        const fs::path name = entries->path().filename();
        if (name.extension() != ".png" || !entries->is_regular_file(error) || path_exists(to / name))
            continue;
        if (copy_plain_file(entries->path(), to / name, false) == CopyResult::Copied)
            ++copied;
    }
    if (copied > 0)
        report.copied.push_back(format(trn("{count} thumbnail", "{count} thumbnails", static_cast<int64_t>(copied)),
                                       {{"count", format_integer(static_cast<int64_t>(copied))}}));
}

Json name_list(const std::vector<std::string>& names)
{
    Json::Array list;
    for (const std::string& name : names)
        list.emplace_back(name);
    return Json(std::move(list));
}

bool write_marker(const MigrationReport& report)
{
    Json marker = Json::object();
    marker.insert("from", kLegacyName);
    marker.insert("finished_at", static_cast<int64_t>(std::time(nullptr)));
    marker.insert("copied", name_list(report.copied));
    marker.insert("kept", name_list(report.kept));
    marker.insert("skipped", name_list(report.skipped));
    return write_file_atomic(marker_file(), json_dump_line(marker) + "\n",
                             fs::perms::owner_read | fs::perms::owner_write);
}

// Processes of this user started as `/usr/bin/cutefish-search --background`.
std::vector<pid_t> legacy_residents()
{
    std::vector<pid_t> found;
    std::error_code error;
    for (fs::directory_iterator entry("/proc", error), end; !error && entry != end; entry.increment(error)) {
        const std::string name = entry->path().filename().string();
        if (name.find_first_not_of("0123456789") != std::string::npos)
            continue;
        struct stat owner {};
        if (::stat(entry->path().c_str(), &owner) != 0 || owner.st_uid != ::getuid())
            continue;
        const auto command = read_file(entry->path() / "cmdline");
        if (command && starts_with(*command, std::string(kLegacyBinary) + '\0' + "--background"))
            found.push_back(static_cast<pid_t>(std::stol(name)));
    }
    return found;
}

} // namespace

bool legacy_data_pending()
{
    if (path_exists(marker_file()))
        return false;
    return path_is_dir(xdg_config_home() / kLegacyName) || path_is_dir(xdg_data_home() / kLegacyName);
}

MigrationReport migrate_legacy_data()
{
    MigrationReport report;
    if (!legacy_data_pending())
        return report;

    auto fail = [&](const std::string& what) {
        report.status = MigrationStatus::Failed;
        report.error = format(tr("{name} of the previous version could not be copied. Check the free disk space and "
                                "try again. Your old data was not changed."),
                              {{"name", what}});
        return report;
    };

    if (!make_private_dir(config_dir()) || !make_private_dir(data_dir()))
        return fail(tr("The data"));
    const Descriptor lock(::open((data_dir() / ".migration.lock").c_str(),
                                 O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600));
    if (lock.get() < 0 || ::flock(lock.get(), LOCK_EX) != 0)
        return fail(tr("The data"));
    // Another process may have finished while this one waited.
    if (!legacy_data_pending())
        return report;

    std::error_code error;
    const fs::path old_config = xdg_config_home() / kLegacyName;
    const fs::path old_data = xdg_data_home() / kLegacyName;
    for (const char* name : {"config.json", "config.json.bak", "actions.json", "actions.json.bak"}) {
        if (!fs::is_regular_file(old_config / name, error))
            continue;
        const bool settings = std::string_view(name).starts_with("config.json");
        if (path_exists(config_dir() / name)) {
            report.kept.emplace_back(name);
        } else if ((settings ? copy_settings(old_config / name, config_dir() / name)
                             : copy_plain_file(old_config / name, config_dir() / name, true))
                   == CopyResult::Copied) {
            report.copied.emplace_back(name);
        } else {
            return fail(name);
        }
    }
    // The index goes last: it is the largest, and the only one that can be rebuilt.
    for (const char* name : {"state.db", "clipboard.db", "index.db"}) {
        const bool rebuildable = std::string_view(name) == "index.db";
        if (!fs::is_regular_file(old_data / name, error))
            continue;
        if (path_exists(data_dir() / name)) {
            report.kept.emplace_back(name);
            continue;
        }
        if (rebuildable && !has_room_for(old_data / name, data_dir())) {
            report.skipped.emplace_back(name);
            continue;
        }
        const CopyResult result = copy_database(old_data / name, data_dir() / name);
        if (result == CopyResult::Copied)
            report.copied.emplace_back(name);
        else if (result == CopyResult::Damaged || rebuildable)
            report.skipped.emplace_back(name);
        else
            return fail(name);
    }
    copy_thumbnails(xdg_cache_home() / kLegacyName / "thumbs", cache_dir() / "thumbs", report);

    if (!write_marker(report))
        return fail(tr("The data"));
    report.status = MigrationStatus::Completed;
    return report;
}

void retire_legacy_session()
{
    // Stopped apart from being disabled: the old package is usually gone by now,
    // and `disable --now` gives up on a missing unit file before stopping it.
    for (const char* verb : {"stop", "disable"}) {
        run_wait({"systemctl", "--user", verb, "cutefish-searchd.service",
                  "cutefish-search-ui.service"},
                 std::chrono::milliseconds(10000));
    }

    for (const pid_t pid : legacy_residents())
        ::kill(pid, SIGTERM);
    for (int attempt = 0; attempt < 20 && !legacy_residents().empty(); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Left behind by a resident that was killed: they would look like a session
    // that is still open.
    if (legacy_residents().empty() && !path_exists(kLegacyBinary)) {
        std::error_code error;
        for (const char* name : kLegacySockets)
            fs::remove(xdg_runtime_dir() / name, error);
    }

    // The old entry stays in /etc until the old package is purged. A user
    // entry with the same name turns it off without root.
    const fs::path user_entry = xdg_config_home() / "autostart" / kLegacyAutostart;
    if (path_exists(fs::path("/etc/xdg/autostart") / kLegacyAutostart) && !path_exists(user_entry)) {
        write_file_atomic(user_entry,
                          "[Desktop Entry]\nType=Application\nName=cutefish-search\n"
                          "Exec=/usr/bin/cutefish-search --background\nHidden=true\n",
                          fs::perms::owner_read | fs::perms::owner_write);
    }
}

bool legacy_session_running()
{
    return !path_exists(kLegacyBinary)
        && std::any_of(std::begin(kLegacySockets), std::end(kLegacySockets),
                       [](const char* name) { return path_exists(xdg_runtime_dir() / name); });
}

bool migrate_from_legacy()
{
    const bool pending = legacy_data_pending();
    if (!pending && !legacy_session_running())
        return true;
    use_language(SearchConfig::load().ui_language);
    retire_legacy_session();
    // At the start of a session the compositor may not answer yet. The resident
    // tries again when it registers the shortcut.
    try {
        adopt_legacy_shortcut();
    } catch (const std::exception& error) {
        std::cerr << "shortcut: " << error.what() << "\n";
    }
    if (!pending)
        return true;
    const MigrationReport report = migrate_legacy_data();
    if (report.status == MigrationStatus::Failed) {
        std::cerr << report.error << "\n";
        return false;
    }
    if (report.status == MigrationStatus::Completed) {
        std::cerr << format(tr("Data copied from {name}: {files}"),
                            {{"name", kLegacyName}, {"files", join(report.copied, ", ")}})
                  << "\n";
        if (!report.kept.empty())
            std::cerr << format(tr("Already there: {files}"), {{"files", join(report.kept, ", ")}}) << "\n";
        if (!report.skipped.empty())
            std::cerr << format(tr("Not copied: {files}"), {{"files", join(report.skipped, ", ")}}) << "\n";
    }
    return true;
}

} // namespace search_core
