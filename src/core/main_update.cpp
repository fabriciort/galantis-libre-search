// Keeps Search up to date. A timer of the user's session runs it without
// arguments; the preferences and the window of the news, with one:
//   --check    looks for a new version now
//   --install  installs the one that was downloaded
#include "config.h"
#include "identity.h"
#include "ipc.h"
#include "update.h"

#include <cstdlib>
#include <ctime>
#include <string>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

using namespace search_core;

namespace {

constexpr int64_t kBusyAgain = 45 * 60; // another installation was running

Updater make_updater() { return Updater(kVersion, kReleases, kUpdateKey, fetch_https); }

UpdateState install(UpdateState state)
{
    const auto end = [&](const std::string& phase, const std::string& error) {
        state.phase = phase;
        state.error = error;
        state.save();
        return state;
    };
    // What was downloaded may have been changed since. The installer checks it
    // again, on a copy that this user cannot touch.
    if (!is_newer(state.version, kVersion) || !make_updater().downloaded(state.version))
        return end("failed", "untrusted");
    state.previous = kVersion;
    end("installing", "");
    const auto code = run_wait({"/usr/bin/pkexec", "--disable-internal-agent", std::string(kProgramFolder) + "/update-install",
                                update_folder(state.version).string()},
                               std::chrono::minutes(40));
    const std::string error = install_error(code.value_or(-1));
    if (error.empty())
        return end("installed", "");
    // It stays downloaded, to be tried again, unless this version is the problem.
    if (error == "restored")
        state.skipped = state.version;
    state.ask_after = std::time(nullptr) + (error == "busy" ? kBusyAgain : kAskAgain);
    return end(error == "restored" || error == "untrusted" ? "failed" : "ready", error);
}

void show_news() { spawn_detached({std::string(kProgramFolder) + "/update-window"}); }

// Nobody is using the panel, which closes when it is updated.
bool search_is_idle()
{
    const auto answer = send_ipc_message(ui_socket_path(), Json::object({{"op", "idle"}}), 1.0);
    return !answer || (*answer)["seconds"].toInt(kQuiet) >= kQuiet;
}

} // namespace

int main(int argc, char** argv)
{
    const std::string option = argc > 1 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && option != "--check" && option != "--install"))
        return 2;
    if (!updates_available())
        return 0;
    make_private_dir(data_dir());
    const int guard = ::open((data_dir() / "update.lock").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    // A person who asked to install waits for a check that is running.
    if (guard < 0 || ::flock(guard, option == "--install" ? LOCK_EX : LOCK_EX | LOCK_NB) != 0)
        return guard < 0 ? 1 : 0; // the other one goes on

    UpdateState state = UpdateState::load();
    if (state.settle(kVersion))
        state.save();
    if (option == "--install")
        return !state.version.empty() && install(state).phase == "installed" ? 0 : 1;
    if (option == "--check")
        return make_updater().check().phase == "failed" ? 1 : 0;

    const std::string mode = SearchConfig::load().updates;
    if (mode == "off")
        return 0;
    const int64_t now = std::time(nullptr);
    if (state.check_is_due(now))
        state = make_updater().check();
    // Without a screen to show the news, the next hour tries again.
    const char* screen = std::getenv("WAYLAND_DISPLAY");
    if (!state.may_offer(now) || !screen || !*screen)
        return 0;
    if (mode == "auto") {
        if (search_is_idle() && install(state).phase == "installed")
            show_news();
        return 0;
    }
    state.ask_after = now + kAskAgain;
    state.save();
    show_news();
    return 0;
}
