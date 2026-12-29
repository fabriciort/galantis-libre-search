#include "appimage_launch.h"

#include "i18n.h"

#include <algorithm>
#include "text.h"

#include <atomic>
#include <chrono>

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace search_core {
namespace {

constexpr std::chrono::seconds kEarly{5};
constexpr const char* kUnpack = "APPIMAGE_EXTRACT_AND_RUN=1";

std::optional<std::string> identity_of(const struct stat& info)
{
    if (!S_ISREG(info.st_mode))
        return std::nullopt;
    return std::to_string(info.st_dev) + ":" + std::to_string(info.st_ino) + ":" + std::to_string(info.st_size) + ":"
        + std::to_string(info.st_mtim.tv_sec) + "." + std::to_string(info.st_mtim.tv_nsec);
}

// What the runtime inside an AppImage may need to mount it.
bool fuse_available()
{
    if (::access("/dev/fuse", R_OK | W_OK) != 0 || (!which("fusermount") && !which("fusermount3")))
        return false;
    void* library = ::dlopen("libfuse.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (library)
        ::dlclose(library);
    return library != nullptr;
}

} // namespace

std::optional<std::string> appimage_identity(const fs::path& path)
{
    struct stat info {};
    if (::lstat(path.c_str(), &info) != 0)
        return std::nullopt;
    return identity_of(info);
}

std::string download_site(const fs::path& path)
{
    std::string address(2048, '\0');
    const ssize_t size = ::lgetxattr(path.c_str(), "user.xdg.origin.url", address.data(), address.size());
    if (size <= 0)
        return {};
    address.resize(static_cast<size_t>(size));
    const size_t scheme = address.starts_with("https://") ? 8 : address.starts_with("http://") ? 7 : 0;
    if (scheme == 0)
        return {};
    std::string site = lower(address.substr(scheme, address.find_first_of("/?#", scheme) - scheme));
    // Anything that is not a plain name could pass for another site.
    if (site.empty() || site.size() > 60
        || site.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos)
        return {};
    return site;
}

RunPermission let_owner_run(const fs::path& path, const std::string& identity)
{
    // The descriptor does not read the file. It keeps the check and the change
    // on the same one.
    const int file = ::open(path.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (file < 0)
        return RunPermission::Changed;
    const std::string same = "/proc/self/fd/" + std::to_string(file);
    struct stat info {};
    RunPermission result = RunPermission::Granted;
    if (::fstat(file, &info) != 0 || identity_of(info) != identity)
        result = RunPermission::Changed;
    else if (struct statvfs disk {}; ::statvfs(same.c_str(), &disk) == 0 && (disk.f_flag & ST_NOEXEC) != 0)
        result = RunPermission::Blocked;
    else if (::access(same.c_str(), X_OK) != 0
             && (info.st_uid != ::getuid() || ::chmod(same.c_str(), (info.st_mode & 07777) | S_IXUSR) != 0
                 || ::access(same.c_str(), X_OK) != 0))
        result = RunPermission::Denied;
    ::close(file);
    return result;
}

struct AppImageLauncher::Watch {
    std::atomic<bool> done{false};
    std::jthread thread; // last: it ends before the flag goes away
};

AppImageLauncher::AppImageLauncher(std::function<void(const std::string&)> failed) : m_failed(std::move(failed)) {}

AppImageLauncher::~AppImageLauncher() = default;

bool AppImageLauncher::launch(const fs::path& path, const std::string& name)
{
    std::erase_if(m_watches, [](const auto& watch) { return watch->done.load(); });
    const auto pid = spawn_child({path.string()}, {});
    if (!pid)
        return false;
    auto watch = std::make_unique<Watch>();
    Watch& state = *watch;
    m_watches.push_back(std::move(watch));
    state.thread = std::jthread([this, &state, path, name, child = *pid](const std::stop_token& stop) {
        auto code = wait_child(child, kEarly, stop);
        if (code && *code != 0 && !stop.stop_requested() && !fuse_available()) {
            const auto again = spawn_child({path.string()}, {kUnpack});
            code = again ? wait_child(*again, kEarly, stop) : std::optional(1);
        }
        if (code && *code != 0 && !stop.stop_requested())
            m_failed(name);
        state.done.store(true);
    });
    return true;
}

bool AppImageLauncher::watching() const
{
    return std::ranges::any_of(m_watches, [](const auto& watch) { return !watch->done.load(); });
}

Json AppImageRequest::to_json() const
{
    return Json::object({{"id", id}, {"path", path}, {"name", name}, {"icon", icon},
                         {"identity", identity}, {"question", question}});
}

AppImageRequest AppImageRequest::from_json(const Json& value)
{
    AppImageRequest request;
    if (!value.isObject())
        return request;
    request.id = json_string(value, "id");
    request.path = json_string(value, "path");
    request.name = json_string(value, "name");
    request.icon = json_string(value, "icon");
    request.identity = json_string(value, "identity");
    request.question = json_string(value, "question");
    return request;
}

AppImageRequest appimage_request(const std::string& id, const std::string& path, const std::string& name,
                                 const std::string& icon, const UsageStateStore& store, bool always_ask)
{
    AppImageRequest request{id, path, name, icon, download_site(path), appimage_identity(path).value_or(""), {}};
    const auto allowed = store.allowed_appimages();
    const auto known = allowed.find(path);
    if (known != allowed.end() && known->second != request.identity)
        request.question = "changed";
    else if (known == allowed.end() || !which(path)) // or someone took the permission away
        request.question = "new";
    else if (always_ask)
        request.question = "choose";
    return request;
}

std::pair<bool, std::string> open_appimage(const AppImageRequest& request, UsageStateStore& store,
                                           AppImageLauncher& launcher)
{
    switch (let_owner_run(request.path, request.identity)) {
    case RunPermission::Granted:
        break;
    case RunPermission::Changed:
        return {false, tr("The file changed or is no longer there. Search for it again.")};
    case RunPermission::Denied:
        return {false, tr("The file belongs to another user. Copy it to your folder and open the copy.")};
    case RunPermission::Blocked:
        return {false, tr("The disk where it is does not let programs run. Move it to your folder and open it there.")};
    }
    if (!launcher.launch(request.path, request.name))
        return {false, tr("The file is damaged or was made for another type of computer.")};
    if (request.question == "new" || request.question == "changed")
        store.allow_appimage(request.path, request.identity);
    store.record_use("app:" + request.id, "app");
    return {true, format(tr("Opening {name}…"), {{"name", request.name}})};
}

} // namespace search_core
