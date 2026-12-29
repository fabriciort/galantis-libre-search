#include "update_install.h"

#include "release.h"

#include <array>
#include <vector>

#include <fcntl.h>
#include <sys/fsuid.h>
#include <sys/stat.h>
#include <unistd.h>

namespace search_core {
namespace {

// Copies a regular file of the owner, without following links and without going
// over the limit. The copy is the one that is checked and used.
bool copy_in(const fs::path& from, const fs::path& to, uint64_t limit, uid_t owner)
{
    // Opened as the owner, who then only reaches what they already could.
    const int before = ::setfsuid(owner);
    const int in = ::open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    ::setfsuid(static_cast<uid_t>(before));
    if (in < 0)
        return false;
    struct stat info {};
    bool ok = ::fstat(in, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == owner
        && static_cast<uint64_t>(info.st_size) <= limit;
    const int out = ok ? ::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600) : -1;
    ok = out >= 0;
    std::array<char, 65536> block {};
    uint64_t total = 0;
    while (ok) {
        const ssize_t count = ::read(in, block.data(), block.size());
        if (count == 0)
            break;
        total += count > 0 ? static_cast<uint64_t>(count) : 0;
        ok = count > 0 && total <= limit && ::write(out, block.data(), static_cast<size_t>(count)) == count;
    }
    if (out >= 0)
        ok = ::fsync(out) == 0 && ok;
    if (out >= 0)
        ::close(out);
    ::close(in);
    return ok;
}

// The package of a folder, copied to `to` and checked. Empty when it is not a
// release of the project.
struct Package {
    std::string version;
    fs::path path;
};
Package take(const fs::path& folder, const fs::path& to, const InstallHost& host)
{
    std::error_code error;
    if (!fs::create_directory(to, error)
        || !copy_in(folder / kUpdateManifest, to / kUpdateManifest, kMaxManifest, host.owner)
        || !copy_in(folder / kUpdateSignature, to / kUpdateSignature, 64, host.owner))
        return {};
    const auto release = read_release(read_file(to / kUpdateManifest).value_or(""),
                                      read_file(to / kUpdateSignature).value_or(""), host.key);
    if (!release)
        return {};
    const fs::path package = to / release->package.name;
    if (!copy_in(folder / release->package.name, package, release->package.size, host.owner)
        || !same_file(package, release->package))
        return {};
    return {release->version, package};
}

InstallResult install(const fs::path& folder, const InstallHost& host)
{
    const std::string current = host.installed();
    const Package update = take(folder, host.work / "update", host);
    if (update.version.empty() || current.empty())
        return InstallResult::Untrusted;
    if (!is_newer(update.version, current))
        return InstallResult::NotNewer;
    // It has to be the installed version: this is the only way back.
    const Package previous = take(folder / "previous", host.work / "previous", host);

    // Tried first, without changing anything. Another package never leaves the
    // system because of an update of Search.
    const auto apt = [&](std::initializer_list<std::string> more) {
        Argv arguments = {"install", "-y", "--no-remove", "-o", "Dpkg::Options::=--force-confdef",
                          "-o", "Dpkg::Options::=--force-confold"};
        arguments.insert(arguments.end(), more);
        return host.apt(arguments) == 0;
    };
    if (!apt({"--simulate", update.path.string()}))
        return InstallResult::Conflict;
    const bool done = apt({update.path.string()});
    const std::string now = host.installed();
    if (done && now == update.version && host.opens(update.version))
        return InstallResult::Done;
    if (now == current && host.opens(current)) // apt stopped before changing it
        return InstallResult::Failed;
    if (previous.version != current)
        return InstallResult::Failed;
    return apt({"--allow-downgrades", "--reinstall", previous.path.string()}) && host.opens(current)
        ? InstallResult::Restored
        : InstallResult::Failed;
}

} // namespace

InstallResult install_update(const fs::path& folder, const InstallHost& host)
{
    std::error_code error;
    fs::remove_all(host.work, error);
    if (!folder.is_absolute() || !make_private_dir(host.work))
        return InstallResult::Failed;
    const InstallResult result = install(folder, host);
    fs::remove_all(host.work, error);
    return result;
}

} // namespace search_core
