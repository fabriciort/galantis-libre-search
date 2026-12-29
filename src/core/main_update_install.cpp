// The only program of Search that runs as root, through pkexec. It takes the
// folder of a downloaded version and nothing else.
#include "identity.h"
#include "text.h"
#include "release.h"
#include "update_install.h"

#include <cerrno>
#include <cstdlib>
#include <pwd.h>
#include <string>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace search_core;

namespace {

constexpr auto kInstallLimit = std::chrono::minutes(30);
constexpr auto kStartLimit = std::chrono::seconds(20);

std::string installed_version()
{
    const auto answer = run_capture({"/usr/bin/dpkg-query", "-W", "-f=${db:Status-Abbrev} ${Version}", kPackage},
                                    std::chrono::seconds(20));
    if (!answer || answer->status != 0 || !starts_with(answer->out, "ii "))
        return {};
    return strip(answer->out.substr(3));
}

// True while another program holds the lock of dpkg.
bool dpkg_in_use()
{
    for (const char* path : {"/var/lib/dpkg/lock-frontend", "/var/lib/dpkg/lock"}) {
        const int file = ::open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        if (file < 0)
            continue;
        struct flock lock {};
        lock.l_type = F_WRLCK;
        lock.l_whence = SEEK_SET;
        const bool used = ::fcntl(file, F_SETLK, &lock) != 0 && (errno == EACCES || errno == EAGAIN);
        ::close(file);
        if (used)
            return true;
    }
    return false;
}

int run_apt(const Argv& arguments)
{
    Argv argv = {"/usr/bin/apt-get", "-q", "-o", "DPkg::Lock::Timeout=60"};
    argv.insert(argv.end(), arguments.begin(), arguments.end());
    const auto child = spawn_child(argv, {"DEBIAN_FRONTEND=noninteractive", "LC_ALL=C.UTF-8"});
    return child ? wait_child(*child, kInstallLimit, {}).value_or(-1) : -1;
}

// The person who asked, as pkexec tells it.
const passwd* caller()
{
    const char* text = ::getenv("PKEXEC_UID");
    char* end = nullptr;
    const unsigned long uid = text ? std::strtoul(text, &end, 10) : 0;
    return uid >= 1000 && uid < 65534 && end && *end == '\0' ? ::getpwuid(static_cast<uid_t>(uid)) : nullptr;
}

// The command and the interface start and end by themselves, as that person.
bool opens(const std::string& user, const std::string& version)
{
    const Argv as_user = {"/usr/sbin/runuser", "-u", user, "--"};
    Argv command = as_user;
    command.insert(command.end(), {std::string("/usr/bin/") + kPackage, "--version"});
    const auto answer = run_capture(command, kStartLimit);
    if (!answer || answer->status != 0 || strip(answer->out) != std::string(kPackage) + " " + version)
        return false;
    Argv interface = as_user;
    interface.insert(interface.end(), {std::string(kProgramFolder) + "/overlay", "--headless"});
    const auto drawn = run_capture(interface, kStartLimit, "\n"); // nothing to do: it draws and ends
    return drawn && drawn->status == 0;
}

} // namespace

int main(int argc, char** argv)
{
    const passwd* user = caller();
    if (argc != 2 || ::geteuid() != 0 || !user)
        return static_cast<int>(InstallResult::Failed);
    const std::string name = user->pw_name;
    InstallHost host;
    host.owner = user->pw_uid;
    // Only what the programs below need, whatever the caller had.
    ::clearenv();
    ::setenv("PATH", "/usr/sbin:/usr/bin:/sbin:/bin", 1);
    ::setenv("HOME", "/root", 1);
    ::umask(022);
    (void)!::chdir("/");

    const std::string base = std::string("/run/") + kPackage + "-update";
    const int guard = ::open((base + ".lock").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (guard < 0)
        return static_cast<int>(InstallResult::Failed);
    if (::flock(guard, LOCK_EX | LOCK_NB) != 0 || dpkg_in_use())
        return static_cast<int>(InstallResult::Busy);
    host.key = kUpdateKey;
    host.work = base;
    host.installed = installed_version;
    host.apt = run_apt;
    host.opens = [&](const std::string& version) { return opens(name, version); };
    return static_cast<int>(install_update(argv[1], host));
}
