// Process and path helpers that replace shutil.which, subprocess, pathlib
// and the XDG directory lookups.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

namespace fs = std::filesystem;
using Argv = std::vector<std::string>;

// shutil.which(): the full path of an executable on PATH, or nullopt.
std::optional<std::string> which(std::string_view name);

// This program, and another one of the search: beside this one, as in the build
// folder, or where the package leaves it.
std::string self_executable();
std::string program_path(std::string_view name);

// Starts a process detached from this one (stdout and stderr discarded, in
// its own session) and does not wait for it. False when it cannot start.
bool spawn_detached(const Argv& argv);
// The same, with a way to tell it something: a socket that is its standard
// input. To be written with MSG_NOSIGNAL, because it may have ended.
std::optional<int> spawn_listening(const Argv& argv);
// The same, with more variables ("NAME=value"), for a program to be followed
// with wait_child().
std::optional<pid_t> spawn_child(const Argv& argv, const std::vector<std::string>& extra);
// The exit status of a program that ended within `limit`, negative for a
// signal. Nullopt when it goes on, and then nobody has to wait for it.
std::optional<int> wait_child(pid_t pid, std::chrono::milliseconds limit, const std::stop_token& stop);

struct ProcessOutput {
    int status = -1; // exit status, or -signal when killed by a signal
    std::string out; // standard output
};
// Runs argv to completion, capturing standard output. Nullopt when the
// process cannot start, `timeout` expires or it writes more than `max_output`
// (the process is then killed).
std::optional<ProcessOutput> run_capture(const Argv& argv, std::chrono::milliseconds timeout,
                                         std::string_view input = {},
                                         size_t max_output = 16u << 20);
// Runs argv to completion and returns its exit status, or nullopt on a
// launch failure or timeout.
std::optional<int> run_wait(const Argv& argv, std::chrono::milliseconds timeout);
// The same with the given standard input and output, and an environment that
// holds only PATH: for programs that handle untrusted files.
// Setting `cancel` from another thread kills the program.
std::optional<int> run_isolated(const Argv& argv, int stdin_fd, int stdout_fd,
                                std::chrono::milliseconds timeout,
                                const std::atomic<bool>* cancel = nullptr);

// Home directory: $HOME, or the password database when it is unset.
const std::string& home_directory();
std::optional<std::string> env(const char* name);
std::string expand_user(std::string_view path);

// pathlib.PurePosixPath normalisation: "." is dropped, repeated separators
// collapse, a trailing separator is removed and ".." is kept.
std::string pure_path(std::string_view path);
bool is_absolute(std::string_view path);
// Path.absolute(): prefixes the working directory, without resolving links.
std::string absolute_path(std::string_view path);
std::string path_name(std::string_view path);
std::string path_parent(std::string_view path);
std::string path_stem(std::string_view path);
// Path.suffix: ".md" for "notes.md", empty for "notes" and ".bashrc".
std::string path_suffix(std::string_view path);
// Path.as_uri().
std::string file_uri(std::string_view path);

// Creates a directory of our own, readable only by this user.
bool make_private_dir(const fs::path& path);
// Closes an existing file to the other users.
void make_file_private(const fs::path& path);

fs::path xdg_config_home();
fs::path xdg_data_home();
fs::path xdg_cache_home();
fs::path xdg_runtime_dir();

struct FileStatus {
    uint64_t size = 0;
    double mtime = 0; // seconds with the same rounding as os.stat().st_mtime
    bool directory = false; // follows symbolic links
    bool regular = false; // lstat: a regular file itself
    bool symlink = false;
};
std::optional<FileStatus> file_status(const fs::path& path);
// The same through stat(), following symbolic links (Path.stat()/exists()).
std::optional<FileStatus> follow_status(const fs::path& path);
bool path_exists(const fs::path& path);
bool path_is_dir(const fs::path& path);

std::optional<std::string> read_file(const fs::path& path);
bool write_file(const fs::path& path, std::string_view contents, fs::perms mode = fs::perms::unknown);
// Atomic write (temp file + fsync + rename + parent dir fsync). When backup_contents
// is non-empty, writes it to "<path>.bak" atomically first.
bool write_file_atomic(const fs::path& path, std::string_view contents,
                       fs::perms mode = fs::perms::owner_read | fs::perms::owner_write,
                       std::optional<std::string_view> backup_contents = std::nullopt);

} // namespace search_core
