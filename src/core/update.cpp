#include "update.h"

#include "config.h"
#include "i18n.h"
#include "identity.h"
#include "text.h"
#include "update_install.h"

#include <algorithm>
#include <ctime>

namespace search_core {
namespace {

fs::path state_file() { return data_dir() / "update-state.json"; }

} // namespace

bool fetch_https(const std::string& address, const fs::path& path, uint64_t limit)
{
    const auto status = run_wait(
        {"curl", "-sS", "-f", "-L", "--proto", "=https", "--proto-redir", "=https", "--max-redirs", "5",
         "--max-filesize", std::to_string(limit), "--connect-timeout", "15", "--max-time", "600",
         "--speed-limit", "1024", "--speed-time", "30", "-A", kPackage, "-o", path.string(), "--", address},
        std::chrono::seconds(620));
    const auto info = file_status(path);
    // The limit of curl needs the server to tell the size first.
    if (status != 0 || !info || !info->regular || info->size == 0 || info->size > limit)
        return false;
    std::error_code error;
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write, error);
    return !error;
}

UpdateState UpdateState::load()
{
    UpdateState state;
    const auto text = read_file(state_file());
    const auto root = text && text->size() < 16384 ? Json::parse(*text) : std::nullopt;
    if (!root || !root->isObject())
        return state;
    const auto version = [&](const char* key) {
        const std::string value = json_string(*root, key);
        return is_version(value) ? value : std::string();
    };
    static const std::vector<std::string> phases = {"idle", "checking", "downloading", "ready",
                                                    "installing", "installed", "failed"};
    const std::string phase = json_string(*root, "phase");
    if (std::ranges::find(phases, phase) != phases.end())
        state.phase = phase;
    state.version = version("version");
    state.previous = version("previous");
    state.skipped = version("skipped");
    state.error = json_string(*root, "error");
    state.checked = (*root)["checked"].toInt();
    state.ask_after = (*root)["ask_after"].toInt();
    return state;
}

bool UpdateState::save() const
{
    make_private_dir(data_dir());
    return write_file_atomic(state_file(),
                             json_dump_line(Json::object({{"phase", phase}, {"version", version}, {"previous", previous},
                                                          {"error", error}, {"checked", checked}, {"ask_after", ask_after},
                                                          {"skipped", skipped}})) + "\n");
}

bool UpdateState::settle(const std::string& current)
{
    const std::string before = phase;
    if (phase == "checking" || phase == "downloading" || phase == "installing") // it was interrupted
        phase = version == current && phase == "installing" ? "installed" : "idle";
    else if (phase != "idle" && phase != "installed" && !version.empty() && !is_newer(version, current))
        phase = "idle"; // it was installed in another way
    else if (phase == "installed" && version != current)
        phase = "idle";
    if (phase != before)
        error.clear();
    return phase != before;
}

bool UpdateState::check_is_due(int64_t now) const
{
    // Without an answer, the next hour tries again. A clock that went back
    // does not stop the checks.
    return checked <= 0 || checked > now || now - checked >= kCheckEvery || phase == "failed" || error == "offline";
}

bool UpdateState::may_offer(int64_t now) const
{
    return phase == "ready" && skipped != version && (now >= ask_after || ask_after > now + kAskAgain);
}

std::string install_error(int status)
{
    switch (status) {
    case static_cast<int>(InstallResult::Done):
        return "";
    case static_cast<int>(InstallResult::Untrusted):
    case static_cast<int>(InstallResult::NotNewer):
        return "untrusted";
    case static_cast<int>(InstallResult::Busy):
        return "busy";
    case static_cast<int>(InstallResult::Conflict):
        return "conflict";
    case static_cast<int>(InstallResult::Restored):
        return "restored";
    case 126: // pkexec: the person refused, or the rules of the system did
    case 127:
        return "refused";
    default:
        return "install";
    }
}

fs::path update_folder() { return cache_dir() / "updates"; }
fs::path update_folder(const std::string& version) { return update_folder() / version; }

std::string update_error(const std::string& code)
{
    if (code == "offline")
        return tr("The updates could not be reached. Check the internet connection and try again.");
    if (code == "untrusted")
        return tr("The new version could not be confirmed as authentic, and was not installed. Try again later.");
    if (code == "download")
        return tr("The new version could not be downloaded. Check the internet connection and the free disk space.");
    if (code == "busy")
        return tr("Another program is installing software. Try again when it finishes.");
    if (code == "conflict")
        return tr("The new version needs something that this system does not have yet. Update the system and try again.");
    if (code == "refused")
        return tr("The installation was not authorized. Nothing was changed.");
    if (code == "restored")
        return tr("The new version did not open, so the previous one was put back.");
    return tr("The new version could not be installed. Try again later.");
}

bool updates_available() { return std::string_view(kUpdateKey).size() == 64 && starts_with(kReleases, "https://"); }

Updater::Updater(std::string current, std::string releases, std::string key, Fetch fetch)
    : m_current(std::move(current))
    , m_releases(std::move(releases))
    , m_key(std::move(key))
    , m_fetch(std::move(fetch))
{
}

std::optional<Release> Updater::fetch_release(const std::string& address, const fs::path& folder) const
{
    if (!m_fetch(address + kUpdateManifest, folder / kUpdateManifest, kMaxManifest)
        || !m_fetch(address + kUpdateSignature, folder / kUpdateSignature, 64))
        return std::nullopt;
    return read_release(read_file(folder / kUpdateManifest).value_or(""),
                        read_file(folder / kUpdateSignature).value_or(""), m_key);
}

std::optional<Release> Updater::downloaded(const std::string& version) const
{
    if (!is_version(version))
        return std::nullopt;
    const fs::path folder = update_folder(version);
    const auto info = file_status(folder / kUpdateManifest);
    if (!info || !info->regular || info->size > kMaxManifest)
        return std::nullopt;
    auto release = read_release(read_file(folder / kUpdateManifest).value_or(""),
                                read_file(folder / kUpdateSignature).value_or(""), m_key);
    if (!release || release->version != version || !same_file(folder / release->package.name, release->package))
        return std::nullopt;
    for (const UpdateFile& picture : release->pictures) {
        if (!same_file(folder / picture.name, picture))
            return std::nullopt;
    }
    return release;
}

UpdateState Updater::check(const std::function<void(const UpdateState&)>& changed) const
{
    UpdateState state = UpdateState::load();
    const auto move_to = [&](const std::string& phase, const std::string& error = {}) {
        state.phase = phase;
        state.error = error;
        state.save();
        if (changed)
            changed(state);
        return state;
    };
    // A version that was already downloaded can still be installed.
    const auto failed = [&](const std::string& error) {
        return move_to(is_newer(state.version, m_current) && downloaded(state.version) ? "ready" : "failed", error);
    };
    std::error_code ignored;
    const fs::path arriving = update_folder() / "arriving";
    make_private_dir(cache_dir());
    make_private_dir(update_folder());
    fs::remove_all(arriving, ignored);
    if (!make_private_dir(arriving))
        return failed("download");

    move_to("checking");
    const std::string latest = m_releases + "/latest/download/";
    const auto release = fetch_release(latest, arriving);
    if (!release)
        return failed(path_exists(arriving / kUpdateSignature) ? "untrusted" : "offline");
    state.checked = std::time(nullptr);
    if (!is_newer(release->version, m_current)) {
        fs::remove_all(arriving, ignored);
        state.version.clear();
        return move_to("idle");
    }
    state.version = release->version;
    if (downloaded(release->version)) {
        fs::remove_all(arriving, ignored);
        return move_to("ready");
    }

    move_to("downloading");
    // From the release of this version, in case a newer one comes out meanwhile.
    const std::string files = m_releases + "/download/v" + release->version + "/";
    std::vector<UpdateFile> wanted = release->pictures;
    wanted.push_back(release->package);
    for (const UpdateFile& file : wanted) {
        if (!m_fetch(files + file.name, arriving / file.name, file.size))
            return move_to("failed", "download");
        if (!same_file(arriving / file.name, file))
            return move_to("failed", "untrusted");
    }
    // The installed version too, to put it back if the new one does not open.
    // The ones before 0.6.3 were not signed, and an update works without it.
    const fs::path previous = arriving / "previous";
    if (make_private_dir(previous)) {
        const std::string address = m_releases + "/download/v" + m_current + "/";
        const auto installed = fetch_release(address, previous);
        if (!installed || installed->version != m_current
            || !m_fetch(address + installed->package.name, previous / installed->package.name, installed->package.size)
            || !same_file(previous / installed->package.name, installed->package))
            fs::remove_all(previous, ignored);
    }
    for (const auto& entry : fs::directory_iterator(update_folder(), ignored)) {
        if (entry.path() != arriving)
            fs::remove_all(entry.path(), ignored);
    }
    std::error_code moved;
    fs::rename(arriving, update_folder(release->version), moved);
    if (moved || !downloaded(release->version))
        return move_to("failed", "download");
    return move_to("ready");
}

} // namespace search_core
