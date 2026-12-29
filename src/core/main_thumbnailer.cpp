// The only program that reads untrusted files.
//
//   thumbnailer image [side]             < file > thumb.png
//   thumbnailer pdf <pdftoppm>           < file > thumb.png
//   thumbnailer pixels <width> <height>  < file > pixels (see preview_pixels.h)
//   thumbnailer text                     < file > first 4 KB
//   thumbnailer appimage                 < file > the shortcut inside it
//   thumbnailer appimage-icon <side>     < file > icon.png
//
// The caller opens both descriptors; this process never receives a path. It
// limits its own memory, time and output, gives up the file system and the
// network, and only then looks at the file.
#include "appimage.h"

#include <ui/bitmap.h>

#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#if defined(__SANITIZE_ADDRESS__)
// LeakSanitizer needs ptrace, which this process gives up.
extern "C" const char* __asan_default_options()
{
    return "detect_leaks=0";
}
#endif

namespace {

using cutefish::ui::Bitmap;

constexpr int kSize = 128;
constexpr rlim_t kMemory = 1024UL * 1024UL * 1024UL;
constexpr rlim_t kSeconds = 5;
constexpr int kMaxSide = 2048;
constexpr rlim_t kOutput = 4UL * kMaxSide * kMaxSide + 4096;
constexpr size_t kInput = 200UL * 1024UL * 1024UL;
constexpr size_t kText = 4096;

bool limit(int resource, rlim_t value)
{
    const rlimit limits {value, value};
    // __rlimit_resource_t is an enum in C++; setrlimit takes it by that type.
    return ::setrlimit(static_cast<__rlimit_resource_t>(resource), &limits) == 0;
}

bool limit_resources()
{
#if defined(__SANITIZE_ADDRESS__)
    const bool memory = true; // AddressSanitizer reserves terabytes of addresses
#else
    const bool memory = limit(RLIMIT_AS, kMemory);
#endif
    ::setpriority(PRIO_PROCESS, 0, 10);
    return memory && limit(RLIMIT_CPU, kSeconds) && limit(RLIMIT_FSIZE, kOutput)
        && limit(RLIMIT_NOFILE, 32) && limit(RLIMIT_CORE, 0);
}

// Landlock: no file access except reading the given system folders. An old
// kernel without it still has the other limits, so that is not an error.
bool restrict_files(bool system_folders)
{
    const long version = ::syscall(SYS_landlock_create_ruleset, nullptr, 0,
                                   LANDLOCK_CREATE_RULESET_VERSION);
    if (version < 1)
        return true;
    landlock_ruleset_attr rules {};
    rules.handled_access_fs = (LANDLOCK_ACCESS_FS_MAKE_SYM << 1) - 1;
    if (version >= 2)
        rules.handled_access_fs |= LANDLOCK_ACCESS_FS_REFER;
    if (version >= 3)
        rules.handled_access_fs |= LANDLOCK_ACCESS_FS_TRUNCATE;
    const int ruleset = static_cast<int>(
        ::syscall(SYS_landlock_create_ruleset, &rules, sizeof rules, 0));
    if (ruleset < 0)
        return false;
    bool ok = true;
    if (system_folders) {
        for (const char* folder : {"/usr", "/lib", "/lib64", "/etc", "/var/cache/fontconfig"}) {
            const int parent = ::open(folder, O_PATH | O_CLOEXEC);
            if (parent < 0)
                continue;
            landlock_path_beneath_attr rule {};
            rule.parent_fd = parent;
            rule.allowed_access = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR
                | LANDLOCK_ACCESS_FS_EXECUTE;
            ok = ::syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &rule, 0) == 0
                && ok;
            ::close(parent);
        }
        // The document itself, which pdftoppm opens through /proc/self/fd/0.
        landlock_path_beneath_attr rule {};
        rule.parent_fd = STDIN_FILENO;
        rule.allowed_access = LANDLOCK_ACCESS_FS_READ_FILE;
        ok = ::syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &rule, 0) == 0
            && ok;
    }
    ok = ok && ::syscall(SYS_landlock_restrict_self, ruleset, 0) == 0;
    ::close(ruleset);
    return ok;
}

// seccomp: no sockets (network, session bus, compositor) and no reaching into
// other processes. Landlock does not cover local sockets.
bool restrict_calls(bool may_execute)
{
#if defined(__x86_64__)
    constexpr uint32_t kDeny = SECCOMP_RET_ERRNO | EPERM;
    const auto deny = [](uint32_t call) {
        return std::array<sock_filter, 2>{
            sock_filter BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, call, 0, 1),
            sock_filter BPF_STMT(BPF_RET | BPF_K, kDeny)};
    };
    std::array<sock_filter, 64> program {};
    size_t count = 0;
    const auto add = [&](const sock_filter& step) { program[count++] = step; };
    add(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)));
    add(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0));
    add(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    add(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)));
    // The x32 numbers would go around the list below.
    add(BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000u, 0, 1));
    add(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    for (const uint32_t call : {SYS_socket, SYS_socketpair, SYS_connect, SYS_ptrace,
                                SYS_process_vm_readv, SYS_process_vm_writev, SYS_kill, SYS_tkill,
                                SYS_pidfd_open, SYS_pidfd_getfd, SYS_io_uring_setup, SYS_bpf,
                                SYS_perf_event_open, SYS_userfaultfd, SYS_keyctl, SYS_add_key,
                                SYS_request_key, SYS_unshare, SYS_setns, SYS_mount})
        for (const sock_filter& step : deny(call))
            add(step);
    if (!may_execute)
        for (const uint32_t call : {SYS_execve, SYS_execveat})
            for (const sock_filter& step : deny(call))
                add(step);
    add(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    const sock_fprog filter {static_cast<unsigned short>(count), program.data()};
    return ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
#else
    static_cast<void>(may_execute);
    return true;
#endif
}

bool read_all(std::string& data)
{
    struct stat info {};
    if (::fstat(STDIN_FILENO, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0
        || static_cast<size_t>(info.st_size) > kInput)
        return false;
    data.resize(static_cast<size_t>(info.st_size));
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t got = ::read(STDIN_FILENO, data.data() + done, data.size() - done);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            return false;
        done += static_cast<size_t>(got);
    }
    return true;
}

bool write_all(std::string_view data)
{
    while (!data.empty()) {
        const ssize_t sent = ::write(STDOUT_FILENO, data.data(), data.size());
        if (sent < 0 && errno == EINTR)
            continue;
        if (sent <= 0)
            return false;
        data.remove_prefix(static_cast<size_t>(sent));
    }
    return true;
}

int text_start()
{
    std::array<char, kText> data {};
    const ssize_t got = ::read(STDIN_FILENO, data.data(), data.size());
    if (got <= 0)
        return 1;
    const std::string_view text(data.data(), static_cast<size_t>(got));
    return text.find('\0') == std::string_view::npos && write_all(text) ? 0 : 1;
}

int picture_pixels(int width, int height)
{
    std::string data;
    if (!read_all(data))
        return 1;
    const Bitmap bitmap = Bitmap::decode(data, {width, height}, Bitmap::Scaling::Fit, true)
                              .converted(Bitmap::Format::Argb32Premultiplied);
    if (bitmap.isNull() || bitmap.width() > kMaxSide || bitmap.height() > kMaxSide)
        return 1;
    const std::array<uint32_t, 3> head = {0x31505343u, static_cast<uint32_t>(bitmap.width()),
                                          static_cast<uint32_t>(bitmap.height())};
    std::string out(reinterpret_cast<const char*>(head.data()), sizeof head);
    for (int y = 0; y < bitmap.height(); ++y)
        out.append(reinterpret_cast<const char*>(bitmap.constScanLine(y)), static_cast<size_t>(bitmap.width()) * 4);
    return write_all(out) ? 0 : 1;
}

int image_thumbnail(int side)
{
    std::string data;
    if (!read_all(data))
        return 1;
    const Bitmap bitmap = Bitmap::decode(data, {side, side}, Bitmap::Scaling::Fit, true);
    if (bitmap.isNull())
        return 1;
    const auto png = bitmap.encodePng();
    return png && write_all(*png) ? 0 : 1;
}

// An AppImage without a shortcut that can be read still gives a line, so that
// the caller tells it from a file that is no AppImage.
int appimage_entry()
{
    const search_core::AppImageReader reader(STDIN_FILENO);
    return reader.is_appimage() && write_all(reader.desktop_entry().value_or("[AppImage]\n")) ? 0 : 1;
}

int appimage_icon(int side)
{
    std::optional<std::string> png;
    const search_core::AppImageReader reader(STDIN_FILENO);
    reader.find_icon([&](std::string_view data) {
        const Bitmap bitmap = Bitmap::decode(std::string(data), {side, side}, Bitmap::Scaling::Fit, true);
        if (!bitmap.isNull())
            png = bitmap.encodePng();
        return png.has_value();
    });
    return png && write_all(*png) ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    const std::string_view mode = argc > 1 ? argv[1] : "";
    const bool image = mode == "image" && (argc == 2 || argc == 3);
    const bool pdf = mode == "pdf" && argc == 3;
    const bool text = mode == "text" && argc == 2;
    const bool pixels = mode == "pixels" && argc == 4;
    const int width = pixels ? std::atoi(argv[2]) : 1;
    const bool entry = mode == "appimage" && argc == 2;
    const bool icon = mode == "appimage-icon" && argc == 3;
    const int side = (image || icon) && argc == 3 ? std::atoi(argv[2]) : kSize;
    const int height = pixels ? std::atoi(argv[3]) : 1;
    if ((!image && !pdf && !text && !pixels && !entry && !icon) || width < 1 || height < 1 || side < 1
        || width > kMaxSide || height > kMaxSide || side > kMaxSide)
        return 2;
    if (!limit_resources() || ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 || !restrict_files(pdf)
        || !restrict_calls(pdf))
        return 3;
    if (image)
        return image_thumbnail(side);
    if (entry)
        return appimage_entry();
    if (icon)
        return appimage_icon(side);
    if (text)
        return text_start();
    if (pixels)
        return picture_pixels(width, height);

    std::string size = std::to_string(kSize);
    std::array<const char*, 11> arguments = {argv[2], "-png", "-f", "1", "-l", "1", "-scale-to",
                                             size.c_str(), "-singlefile", "/proc/self/fd/0", nullptr};
    ::execv(argv[2], const_cast<char* const*>(arguments.data()));
    return 127;
}
