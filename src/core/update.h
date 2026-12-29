// Looks for new versions of Search, downloads them and remembers how far each
// one went. The installation is in update_install.h, in another program.
#pragma once

#include "json_util.h"
#include "platform.h"
#include "release.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace search_core {

inline constexpr int64_t kCheckEvery = 24 * 3600;
inline constexpr int64_t kAskAgain = 24 * 3600;
inline constexpr int64_t kQuiet = 120; // seconds without using the panel

// Downloads `address` to `path`, up to `limit` bytes. Replaced in the tests.
using Fetch = std::function<bool(const std::string& address, const fs::path& path, uint64_t limit)>;
bool fetch_https(const std::string& address, const fs::path& path, uint64_t limit);

// Where the updates are, and how far they went. Read by the preferences and by
// the window of the news.
struct UpdateState {
    // "idle", "checking", "downloading", "ready", "installing", "installed" or
    // "failed".
    std::string phase = "idle";
    std::string version; // the one of the phase
    std::string previous; // the one before an installation
    std::string error; // a code, see update_error()
    int64_t checked = 0; // the last answer, in seconds since 1970
    int64_t ask_after = 0; // "Later" was chosen
    std::string skipped; // "Skip This Version" was chosen

    // Closes what an earlier run left open, now that `current` is installed.
    // True when something changed.
    bool settle(const std::string& current);
    bool check_is_due(int64_t now) const;
    // A version is ready, was not refused and nobody asked to wait.
    bool may_offer(int64_t now) const;

    static UpdateState load();
    bool save() const;
};
fs::path update_folder();
fs::path update_folder(const std::string& version);
// What a code means, in the language in use.
std::string update_error(const std::string& code);
// The code of an exit status of the installer or of pkexec, "" for success.
std::string install_error(int status);
// True when this edition was built with a key and an address.
bool updates_available();

class Updater
{
public:
    Updater(std::string current, std::string releases, std::string key, Fetch fetch);

    // Looks for a new version and downloads it with its pictures. `changed` runs
    // at each phase. The result is also saved.
    UpdateState check(const std::function<void(const UpdateState&)>& changed = {}) const;
    // The release that was downloaded, checked again. Nullopt when there is none.
    std::optional<Release> downloaded(const std::string& version) const;

private:
    std::string m_current;
    std::string m_releases;
    std::string m_key;
    Fetch m_fetch;

    std::optional<Release> fetch_release(const std::string& address, const fs::path& folder) const;
};

} // namespace search_core
