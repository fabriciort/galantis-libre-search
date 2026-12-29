// Opens AppImages that the user allowed. The permission is for the file as it
// was then: another file in the same place has to be allowed again.
#pragma once

#include "config.h"
#include "platform.h"

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace search_core {

// Tells whether the file is still the same one, without reading it: device,
// number, size and time of the change. Nullopt when it is not a regular file.
std::optional<std::string> appimage_identity(const fs::path& path);
// The site that the browser wrote down when it downloaded the file, or "".
std::string download_site(const fs::path& path);

enum class RunPermission {
    Granted, // it may run now
    Changed, // it is no longer the file with that identity
    Denied, // only its owner can give the permission
    Blocked, // the disk does not let programs run
};
// Lets the owner run the file, and nobody else, if it could not run yet.
RunPermission let_owner_run(const fs::path& path, const std::string& identity);

class AppImageLauncher
{
public:
    // `failed` gets the name of an application that ended with an error right
    // after it was opened. It is called from another thread.
    explicit AppImageLauncher(std::function<void(const std::string& name)> failed);
    ~AppImageLauncher();
    AppImageLauncher(const AppImageLauncher&) = delete;
    AppImageLauncher& operator=(const AppImageLauncher&) = delete;

    // False when it could not be started. Without FUSE the AppImage cannot
    // mount its contents, so it is asked to unpack them instead.
    bool launch(const fs::path& path, const std::string& name);
    // True until it is known whether what was opened stayed open.
    bool watching() const;

private:
    struct Watch;
    std::function<void(const std::string&)> m_failed;
    std::vector<std::unique_ptr<Watch>> m_watches;
};

// An AppImage about to be opened, as the window that asks about it gets it.
struct AppImageRequest {
    std::string id; // of the application in the search
    std::string path;
    std::string name;
    std::string icon;
    std::string site; // download_site(), read again by who asks
    std::string identity; // of the file that the question is about
    // Empty when it opens right away. "new" and "changed" ask for permission,
    // "choose" is the preference to always ask what to do.
    std::string question;

    // Without the site: it goes in the arguments of a program, which the other
    // users of the computer can see.
    Json to_json() const;
    static AppImageRequest from_json(const Json& value);
};

// Compares the file with what the user allowed.
AppImageRequest appimage_request(const std::string& id, const std::string& path, const std::string& name,
                                 const std::string& icon, const UsageStateStore& store, bool always_ask);
// Opens it, after the user agreed when there was a question, and remembers the
// permission. False with the reason, in the language in use.
std::pair<bool, std::string> open_appimage(const AppImageRequest& request, UsageStateStore& store,
                                           AppImageLauncher& launcher);

} // namespace search_core
