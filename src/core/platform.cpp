#include "platform.h"

#include "identity.h"
#include "i18n.h"
#include "text.h"
#include "url.h"

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <csignal>
#include <cstring>
#include <fstream>
#include <mutex>
#include <pwd.h>
#include <stdexcept>
#include <thread>


namespace search_core {
namespace {

constexpr auto dev_null = "/dev/null";

// An executable path for argv[0], searching PATH the way execvp does.
std::optional<std::string> resolve_executable(const std::string& program)
{
    if (program.find('/') != std::string::npos) {
        std::error_code error;
        if (!fs::is_directory(program, error) && access(program.c_str(), X_OK) == 0)
            return program;
        return std::nullopt;
    }
    return which(program);
}

// Detached children, reaped once they finish so they do not linger as zombies.
// Only these: waitpid(-1) would also take the status that another thread is
// waiting for.
class DetachedChildren
{
public:
    void add(pid_t pid)
    {
        const std::lock_guard<std::mutex> guard(m_mutex);
        m_pids.push_back(pid);
    }
    void reap()
    {
        const std::lock_guard<std::mutex> guard(m_mutex);
        std::erase_if(m_pids, [](pid_t pid) { return waitpid(pid, nullptr, WNOHANG) != 0; });
    }

private:
    std::mutex m_mutex;
    std::vector<pid_t> m_pids;
};

DetachedChildren& detached_children()
{
    static DetachedChildren children;
    return children;
}

struct SpawnSetup {
    posix_spawn_file_actions_t actions{};
    posix_spawnattr_t attributes{};
    bool valid = false;

    SpawnSetup(int stdin_fd, int stdout_fd, int stderr_fd)
    {
        if (posix_spawn_file_actions_init(&actions) != 0 || posix_spawnattr_init(&attributes) != 0)
            return;
        short flags = POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGDEF;
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
        // Close every descriptor the parent did not pass on purpose.
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        if (posix_spawnattr_setflags(&attributes, flags) != 0)
            return;
        const int fds[3] = {stdin_fd, stdout_fd, stderr_fd};
        for (int index = 0; index < 3; ++index) {
            if (fds[index] >= 0) {
                if (posix_spawn_file_actions_adddup2(&actions, fds[index], index) != 0)
                    return;
            } else if (posix_spawn_file_actions_addopen(&actions, index, dev_null, index == 0 ? O_RDONLY : O_WRONLY, 0) != 0) {
                return;
            }
        }
        valid = true;
    }

    ~SpawnSetup()
    {
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attributes);
    }

    SpawnSetup(const SpawnSetup&) = delete;
    SpawnSetup& operator=(const SpawnSetup&) = delete;
};

class Pipe {
public:
    Pipe()
    {
        if (pipe2(fds_, O_CLOEXEC) != 0)
            fds_[0] = fds_[1] = -1;
    }
    ~Pipe()
    {
        for (const int fd : fds_)
            if (fd >= 0)
                close(fd);
    }
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;

    bool valid() const { return fds_[0] >= 0; }
    int read_end() const { return fds_[0]; }
    int write_end() const { return fds_[1]; }
    void close_read()
    {
        if (fds_[0] >= 0) {
            close(fds_[0]);
            fds_[0] = -1;
        }
    }
    void close_write()
    {
        if (fds_[1] >= 0) {
            close(fds_[1]);
            fds_[1] = -1;
        }
    }

private:
    int fds_[2] = {-1, -1};
};

// Starts argv with the given descriptors (-1: /dev/null). Returns the pid.
std::optional<pid_t> start(const Argv& argv, int stdin_fd, int stdout_fd, int stderr_fd,
                           char* const* environment = nullptr)
{
    if (argv.empty())
        return std::nullopt;
    const auto program = resolve_executable(argv.front());
    if (!program)
        return std::nullopt;
    std::vector<char*> pointers;
    pointers.reserve(argv.size() + 1);
    for (const std::string& arg : argv)
        pointers.push_back(const_cast<char*>(arg.c_str()));
    pointers.push_back(nullptr);
    SpawnSetup setup(stdin_fd, stdout_fd, stderr_fd);
    if (!setup.valid)
        return std::nullopt;
    detached_children().reap();
    // The language chosen for the search is not the one of the other programs.
    std::vector<std::string> inherited;
    std::vector<char*> variables;
    if (!environment) {
        inherited = child_environment();
        for (std::string& entry : inherited)
            variables.push_back(entry.data());
        variables.push_back(nullptr);
        environment = variables.data();
    }
    pid_t pid = -1;
    const int rc = posix_spawn(&pid, program->c_str(), &setup.actions, &setup.attributes, pointers.data(), environment);
    if (rc != 0)
        return std::nullopt;
    return pid;
}

bool timed_out(std::chrono::steady_clock::time_point deadline)
{
    return std::chrono::steady_clock::now() >= deadline;
}

// Waits for the process to end before the deadline. Nullopt on a timeout.
std::optional<int> wait_until(pid_t pid, std::chrono::steady_clock::time_point deadline,
                              const std::atomic<bool>* cancel = nullptr)
{
    for (;;) {
        int status = 0;
        const pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
            if (WIFEXITED(status))
                return WEXITSTATUS(status);
            if (WIFSIGNALED(status))
                return -WTERMSIG(status);
            return 1;
        }
        if (timed_out(deadline) || (cancel && *cancel)) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return std::nullopt;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

} // namespace

std::optional<std::string> env(const char* name)
{
    const char* value = std::getenv(name);
    if (!value)
        return std::nullopt;
    return std::string(value);
}

std::optional<std::string> which(std::string_view name)
{
    const auto executable = [](const std::string& candidate) {
        struct stat info {};
        if (stat(candidate.c_str(), &info) != 0)
            return false;
        if (access(candidate.c_str(), X_OK) != 0)
            return false;
        return !S_ISDIR(info.st_mode);
    };
    const std::string program(name);
    if (program.find('/') != std::string::npos)
        return executable(program) ? std::optional(program) : std::nullopt;
    std::string search_path = env("PATH").value_or(":/bin:/usr/bin");
    for (const std::string& dir : split(search_path, ":")) {
        const std::string candidate = dir + "/" + program;
        if (executable(candidate))
            return candidate;
    }
    return std::nullopt;
}

std::string self_executable()
{
    char buffer[4096];
    const ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof buffer - 1);
    if (length > 0)
        return std::string(buffer, static_cast<size_t>(length));
    return kProgram;
}

std::string program_path(std::string_view name)
{
    const fs::path sibling = fs::path(self_executable()).parent_path() / name;
    if (std::error_code error; fs::is_regular_file(sibling, error))
        return sibling.string();
    return std::string(kProgramFolder) + "/" + std::string(name);
}

bool spawn_detached(const Argv& argv)
{
    const auto pid = start(argv, -1, -1, -1);
    if (pid)
        detached_children().add(*pid);
    return pid.has_value();
}

std::optional<int> spawn_listening(const Argv& argv)
{
    int ends[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0)
        return std::nullopt;
    const auto pid = start(argv, ends[1], -1, -1);
    ::close(ends[1]);
    if (!pid) {
        ::close(ends[0]);
        return std::nullopt;
    }
    detached_children().add(*pid);
    return ends[0];
}

std::optional<pid_t> spawn_child(const Argv& argv, const std::vector<std::string>& extra)
{
    std::vector<std::string> variables = child_environment();
    variables.insert(variables.end(), extra.begin(), extra.end());
    std::vector<char*> pointers;
    for (std::string& entry : variables)
        pointers.push_back(entry.data());
    pointers.push_back(nullptr);
    return start(argv, -1, -1, -1, pointers.data());
}

std::optional<int> wait_child(pid_t pid, std::chrono::milliseconds limit, const std::stop_token& stop)
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!stop.stop_requested() && !timed_out(deadline)) {
        int status = 0;
        if (waitpid(pid, &status, WNOHANG) == pid)
            return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    detached_children().add(pid);
    return std::nullopt;
}

std::optional<ProcessOutput> run_capture(const Argv& argv, std::chrono::milliseconds timeout, std::string_view input,
                                         size_t max_output)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    Pipe output;
    Pipe input_pipe;
    if (!output.valid() || (!input.empty() && !input_pipe.valid()))
        return std::nullopt;
    const bool feeds = !input.empty() && input_pipe.valid();
    const auto pid = start(argv, feeds ? input_pipe.read_end() : -1, output.write_end(), -1);
    if (!pid)
        return std::nullopt;
    output.close_write();
    if (feeds)
        input_pipe.close_read();

    ProcessOutput result;
    size_t sent = 0;
    std::string remaining(input);
    bool writer_open = feeds;
    // Writes the input and drains the output together, so a child that
    // produces output before reading all of its input cannot deadlock.
    while (output.read_end() >= 0 || writer_open) {
        pollfd fds[2];
        int count = 0;
        if (output.read_end() >= 0) {
            fds[count++] = {output.read_end(), POLLIN, 0};
        }
        if (writer_open) {
            fds[count++] = {input_pipe.write_end(), POLLOUT, 0};
        }
        if (poll(fds, static_cast<nfds_t>(count), 50) < 0 && errno != EINTR)
            break;
        if (count == 2 && (fds[1].revents & (POLLOUT | POLLERR | POLLHUP))) {
            const ssize_t written = write(input_pipe.write_end(), remaining.data() + sent, remaining.size() - sent);
            if (written > 0) {
                sent += static_cast<size_t>(written);
                if (sent == remaining.size())
                    writer_open = false;
            } else if (written < 0 && errno != EINTR && errno != EAGAIN) {
                writer_open = false;
            }
            if (!writer_open)
                input_pipe.close_write();
        }
        if (count >= 1 && (fds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            char buffer[8192];
            const ssize_t got = read(output.read_end(), buffer, sizeof buffer);
            if (got > 0)
                result.out.append(buffer, static_cast<size_t>(got));
            else if (got == 0 || (got < 0 && errno != EINTR && errno != EAGAIN))
                output.close_read();
        }
        if (timed_out(deadline) || result.out.size() > max_output) {
            kill(*pid, SIGKILL);
            int status = 0;
            waitpid(*pid, &status, 0);
            return std::nullopt;
        }
    }
    if (writer_open)
        input_pipe.close_write();
    const auto status = wait_until(*pid, deadline);
    if (!status)
        return std::nullopt;
    result.status = *status;
    return result;
}

std::optional<int> run_wait(const Argv& argv, std::chrono::milliseconds timeout)
{
    const auto pid = start(argv, -1, -1, -1);
    if (!pid)
        return std::nullopt;
    return wait_until(*pid, std::chrono::steady_clock::now() + timeout);
}

std::optional<int> run_isolated(const Argv& argv, int stdin_fd, int stdout_fd,
                                std::chrono::milliseconds timeout, const std::atomic<bool>* cancel)
{
    char path[] = "PATH=/usr/bin:/bin";
    char* const environment[] = {path, nullptr};
    const auto pid = start(argv, stdin_fd, stdout_fd, -1, environment);
    if (!pid)
        return std::nullopt;
    return wait_until(*pid, std::chrono::steady_clock::now() + timeout, cancel);
}

bool make_private_dir(const fs::path& path)
{
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    if (::mkdir(path.c_str(), 0700) == 0)
        return true;
    struct stat info {};
    if (::stat(path.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) || info.st_uid != ::getuid())
        return false;
    return (info.st_mode & 077) == 0 || ::chmod(path.c_str(), 0700) == 0;
}

void make_file_private(const fs::path& path)
{
    struct stat info {};
    if (::lstat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == ::getuid()
        && (info.st_mode & 077) != 0)
        ::chmod(path.c_str(), 0600);
}

const std::string& home_directory()
{
    static const std::string home = [] {
        if (const auto directory = env("HOME"); directory && !directory->empty())
            return *directory;
        if (const passwd* entry = getpwuid(getuid()))
            return std::string(entry->pw_dir);
        return std::string("/");
    }();
    return home;
}

std::string expand_user(std::string_view path)
{
    if (path == "~")
        return home_directory();
    if (starts_with(path, "~/"))
        return home_directory() + std::string(path.substr(1));
    if (starts_with(path, "~")) {
        const size_t slash = path.find('/');
        const std::string user(path.substr(1, slash == std::string_view::npos ? slash : slash - 1));
        if (const passwd* entry = getpwnam(user.c_str()))
            return std::string(entry->pw_dir) + (slash == std::string_view::npos ? "" : std::string(path.substr(slash)));
    }
    return std::string(path);
}

std::string pure_path(std::string_view path)
{
    if (path.empty())
        return ".";
    const bool absolute = path.front() == '/';
    std::vector<std::string> parts;
    for (const std::string& part : split(path, "/")) {
        if (!part.empty() && part != ".")
            parts.push_back(part);
    }
    if (absolute)
        return parts.empty() ? "/" : "/" + join(parts, "/");
    return parts.empty() ? "." : join(parts, "/");
}

bool is_absolute(std::string_view path)
{
    return !path.empty() && path.front() == '/';
}

std::string absolute_path(std::string_view path)
{
    if (is_absolute(path))
        return pure_path(path);
    std::error_code error;
    const std::string cwd = fs::current_path(error).string();
    if (error)
        return pure_path(path);
    return pure_path(cwd + "/" + std::string(path));
}

std::string path_name(std::string_view path)
{
    const std::string normalized = pure_path(path);
    if (normalized == "/" || normalized == ".")
        return {};
    const size_t slash = normalized.rfind('/');
    return normalized.substr(slash + 1);
}

std::string path_parent(std::string_view path)
{
    const std::string normalized = pure_path(path);
    if (normalized == "/" || normalized == ".")
        return normalized;
    const size_t slash = normalized.rfind('/');
    if (slash == std::string::npos)
        return ".";
    if (slash == 0)
        return "/";
    return normalized.substr(0, slash);
}

std::string path_suffix(std::string_view path)
{
    const std::string name = path_name(path);
    const size_t dot = name.rfind('.');
    if (dot != std::string::npos && dot > 0 && dot + 1 < name.size())
        return name.substr(dot);
    return {};
}

std::string path_stem(std::string_view path)
{
    const std::string name = path_name(path);
    return name.substr(0, name.size() - path_suffix(path).size());
}

std::string file_uri(std::string_view path)
{
    return "file://" + percent_encode(path, "/");
}

fs::path xdg_config_home()
{
    if (const auto dir = env("XDG_CONFIG_HOME"); dir && !dir->empty())
        return *dir;
    return fs::path(home_directory()) / ".config";
}

fs::path xdg_data_home()
{
    if (const auto dir = env("XDG_DATA_HOME"); dir && !dir->empty())
        return *dir;
    return fs::path(home_directory()) / ".local" / "share";
}

fs::path xdg_cache_home()
{
    if (const auto dir = env("XDG_CACHE_HOME"); dir && !dir->empty())
        return *dir;
    return fs::path(home_directory()) / ".cache";
}

fs::path xdg_runtime_dir()
{
    if (const auto dir = env("XDG_RUNTIME_DIR"); dir && !dir->empty() && fs::is_directory(*dir))
        return *dir;
    const fs::path fallback = std::string("/tmp/") + kPackage + "-" + std::to_string(getuid());
    // Anyone can create names in /tmp: accept only a real directory of ours.
    struct stat info {};
    if (!make_private_dir(fallback) || ::lstat(fallback.c_str(), &info) != 0 || !S_ISDIR(info.st_mode))
        throw std::runtime_error("unsafe temporary folder: " + fallback.string());
    return fallback;
}

std::optional<FileStatus> file_status(const fs::path& path)
{
    struct stat info {};
    if (::lstat(path.c_str(), &info) != 0)
        return std::nullopt;
    FileStatus status;
    status.size = static_cast<uint64_t>(info.st_size);
    status.mtime = static_cast<double>(info.st_mtim.tv_sec) + static_cast<double>(info.st_mtim.tv_nsec) * 1e-9;
    status.regular = S_ISREG(info.st_mode) != 0;
    status.symlink = S_ISLNK(info.st_mode) != 0;
    if (status.symlink) {
        struct stat target {};
        status.directory = ::stat(path.c_str(), &target) == 0 && S_ISDIR(target.st_mode) != 0;
    } else {
        status.directory = S_ISDIR(info.st_mode) != 0;
    }
    return status;
}

std::optional<FileStatus> follow_status(const fs::path& path)
{
    struct stat info {};
    if (::stat(path.c_str(), &info) != 0)
        return std::nullopt;
    FileStatus status;
    status.size = static_cast<uint64_t>(info.st_size);
    status.mtime = static_cast<double>(info.st_mtim.tv_sec) + static_cast<double>(info.st_mtim.tv_nsec) * 1e-9;
    status.regular = S_ISREG(info.st_mode) != 0;
    status.directory = S_ISDIR(info.st_mode) != 0;
    status.symlink = false;
    return status;
}

bool path_exists(const fs::path& path)
{
    std::error_code error;
    return fs::exists(path, error);
}

bool path_is_dir(const fs::path& path)
{
    std::error_code error;
    return fs::is_directory(path, error);
}

std::optional<std::string> read_file(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

bool write_file(const fs::path& path, std::string_view contents, fs::perms mode)
{
    {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        if (!stream)
            return false;
        stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        if (!stream)
            return false;
    }
    if (mode != fs::perms::unknown) {
        std::error_code error;
        fs::permissions(path, mode, fs::perm_options::replace, error);
    }
    return true;
}

namespace {

bool write_temp_and_rename(const fs::path& target, std::string_view contents, fs::perms mode)
{
    static std::atomic<uint64_t> counter{0};
    const fs::path parent = target.parent_path().empty() ? fs::path(".") : target.parent_path();
    std::error_code error;
    fs::create_directories(parent, error);

    const std::string tmp_name = target.filename().string() + ".tmp."
        + std::to_string(::getpid()) + "." + std::to_string(++counter);
    const fs::path tmp_path = parent / tmp_name;

    mode_t posix_mode = 0600;
    if (mode != fs::perms::unknown)
        posix_mode = static_cast<mode_t>(mode & fs::perms::mask);

    const int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, posix_mode);
    if (fd < 0)
        return false;

    const char* ptr = contents.data();
    size_t remaining = contents.size();
    bool ok = true;
    while (remaining > 0) {
        const ssize_t written = ::write(fd, ptr, remaining);
        if (written < 0) {
            if (errno == EINTR)
                continue;
            ok = false;
            break;
        }
        ptr += written;
        remaining -= static_cast<size_t>(written);
    }
    if (ok && ::fchmod(fd, posix_mode) != 0)
        ok = false;
    if (ok && ::fsync(fd) != 0)
        ok = false;
    if (::close(fd) != 0)
        ok = false;

    if (!ok) {
        ::unlink(tmp_path.c_str());
        return false;
    }
    if (::rename(tmp_path.c_str(), target.c_str()) != 0) {
        ::unlink(tmp_path.c_str());
        return false;
    }
    const int dir_fd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY);
    if (dir_fd >= 0) {
        (void)::fsync(dir_fd);
        ::close(dir_fd);
    }
    return true;
}

} // namespace

bool write_file_atomic(const fs::path& path, std::string_view contents, fs::perms mode,
                       std::optional<std::string_view> backup_contents)
{
    if (backup_contents && !backup_contents->empty()) {
        fs::path backup = path;
        backup += ".bak";
        if (!write_temp_and_rename(backup, *backup_contents, mode))
            return false;
    }
    return write_temp_and_rename(path, contents, mode);
}

} // namespace search_core
