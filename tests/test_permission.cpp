// The window that asks whether an AppImage may open: keys, buttons and what
// happens to the file with each answer.
#include "permission_view.h"
#include "test_main.h"

#include <base/timer.h>
#include <ui/application.h>
#include <ui/test_input.h>

#include <cstdlib>
#include <fstream>
#include <sys/stat.h>
#include <thread>

using namespace cutefish::ui;
using namespace std::chrono_literals;
using permission::PermissionView;
using search_core::AppImageRequest;
using search_core::UsageStateStore;
namespace fs = std::filesystem;

namespace {

fs::path folder;

mode_t mode(const fs::path& path)
{
    struct stat info {};
    return ::stat(path.c_str(), &info) == 0 ? info.st_mode & 07777 : 0;
}

fs::path script(const std::string& name, const std::string& text)
{
    const fs::path path = folder / name;
    std::ofstream(path) << text;
    ::chmod(path.c_str(), 0600);
    return path;
}

bool appears(const fs::path& path)
{
    for (int i = 0; i < 500 && !fs::exists(path); ++i)
        std::this_thread::sleep_for(10ms);
    return fs::exists(path);
}

struct Asked {
    Window window;
    search_core::AppImageLauncher launcher{[](const std::string&) {}};
    PermissionView* view = nullptr;
    int done = 0;

    explicit Asked(const fs::path& path, bool still = true)
    {
        UsageStateStore store;
        auto owned = std::make_unique<PermissionView>(
            window, search_core::appimage_request("appimage:a", path.string(), "Star\u202e Map", "", store, true), launcher, still);
        view = owned.get();
        view->onDone = [this] { ++done; };
        window.setContentView(std::move(owned));
        view->resizeToContent();
        window.show();
        window.grab(100000000);
        TestInput::setKeyboardFocus(window, true);
        view->setFocus();
    }
    void click(const DialogButton& button)
    {
        const RectF place = button.geometry();
        TestInput::click(window, {place.x + place.width / 2, place.y + place.height / 2});
    }
};

void test_answers(Application& app)
{
    const fs::path ran = folder / "ran";
    const fs::path file = script("a.AppImage", "#!/bin/sh\n: > '" + ran.string() + "'\n");

    // Refusing, with the key or the button, changes nothing.
    {
        Asked asked(file);
        TestInput::typeKey(asked.window, key::Escape);
        CHECK_EQ(asked.done, 1);
    }
    {
        Asked asked(file);
        asked.click(asked.view->cancelButton());
        CHECK_EQ(asked.done, 1);
    }
    CHECK_EQ(mode(file), mode_t{0600});
    CHECK(UsageStateStore().allowed_appimages().empty());

    // The Enter that opened the window does not answer it.
    {
        Asked asked(file, false);
        TestInput::typeKey(asked.window, key::Return);
        asked.click(asked.view->openButton());
        CHECK_EQ(asked.done, 0);
        CHECK_EQ(mode(file), mode_t{0600});
        cutefish::base::Timer later;
        later.setSingleShot(true);
        later.onTimeout = [&] { app.quit(0); };
        later.start(permission::kTimeToRead + 200ms);
        app.run();
        TestInput::typeKey(asked.window, key::Return);
        TestInput::typeKey(asked.window, key::Return); // only once
        CHECK_EQ(asked.done, 1);
        CHECK(appears(ran));
    }
    CHECK_EQ(mode(file), mode_t{0700});
    CHECK_EQ(UsageStateStore().allowed_appimages().size(), size_t{1});
}

void test_other_ends()
{
    // The folder opens and the file stays as it was.
    const fs::path shown = folder / "shown";
    const fs::path opener = script("xdg-open", "#!/bin/sh\nprintf %s \"$1\" > '" + shown.string() + "'\n");
    ::chmod(opener.c_str(), 0700);
    const fs::path file = script("b.AppImage", "#!/bin/sh\nexit 0\n");
    {
        Asked asked(file);
        asked.click(asked.view->folderButton());
        CHECK_EQ(asked.done, 1);
        CHECK(appears(shown));
        CHECK_EQ(mode(file), mode_t{0600});
    }
    // Replaced while the window is open: it says so and stays.
    {
        Asked asked(file);
        fs::rename(script("other", "#!/bin/sh\nexit 0\n"), file);
        asked.click(asked.view->openButton());
        CHECK(asked.view->failed());
        CHECK_EQ(asked.done, 0);
        CHECK_EQ(mode(file), mode_t{0600});
        TestInput::typeKey(asked.window, key::Return);
        CHECK_EQ(asked.done, 1);
    }
    CHECK_EQ(UsageStateStore().allowed_appimages().size(), size_t{1});
    CHECK_EQ(permission::plain("Star\u202e Map\n"), std::string("Star Map"));
}

} // namespace

int main(int argc, char** argv)
{
    std::string pattern = (fs::temp_directory_path() / "search-permission-XXXXXX").string();
    folder = ::mkdtemp(pattern.data());
    // Nothing of the user is read, changed or opened.
    ::setenv("HOME", folder.c_str(), 1);
    for (const char* name : {"XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"})
        ::setenv(name, (folder / name).c_str(), 1);
    ::setenv("PATH", (folder.string() + ":/usr/bin:/bin").c_str(), 1);
    {
        Application app(argc, argv, Application::Platform::Headless);
        test_answers(app);
        test_other_ends();
    }
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    return search_test::report("test_permission");
}
