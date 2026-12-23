#include "isolated.h"

#include "identity.h"
#include "text.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace search_core {
namespace {

// A descriptor closed at the end of the scope.
class Descriptor
{
public:
    explicit Descriptor(int fd) : m_fd(fd) {}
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

std::string thumbnailer_path()
{
    if (const auto override_path = env("GALANTIS_SEARCH_THUMBNAILER"); override_path && !override_path->empty())
        return *override_path;
    return std::string(kProgramFolder) + "/thumbnailer";
}

} // namespace

bool run_thumbnailer(const Argv& mode, const fs::path& source, const fs::path& output,
                     std::chrono::milliseconds timeout, const std::atomic<bool>* cancel)
{
    const Descriptor in(::open(source.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    if (in.get() < 0)
        return false;
    const Descriptor out(::open(output.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    if (out.get() < 0)
        return false;
    Argv argv = {thumbnailer_path()};
    argv.insert(argv.end(), mode.begin(), mode.end());
    struct stat info {};
    const bool ok = run_isolated(argv, in.get(), out.get(), timeout, cancel) == 0
        && ::fstat(out.get(), &info) == 0 && info.st_size > 0;
    if (!ok)
        ::unlink(output.c_str());
    return ok;
}

std::optional<std::string> isolated_text(const fs::path& source, const std::atomic<bool>* cancel)
{
    static std::atomic<unsigned> count{0};
    const fs::path output = xdg_runtime_dir()
        / (std::string(kPreviewPrefix) + "text-" + std::to_string(::getpid()) + "-" + std::to_string(++count));
    if (!run_thumbnailer({"text"}, source, output, std::chrono::milliseconds(2000), cancel))
        return std::nullopt;
    const auto data = read_file(output);
    std::error_code error;
    fs::remove(output, error);
    if (!data)
        return std::nullopt;
    return utf8_sanitize(*data, true);
}

} // namespace search_core
