// The window that presents a new version. The update program and the preferences
// start it; it shows the version that was downloaded, or the one just installed.
#include "core/config.h"
#include "core/i18n.h"
#include "core/update.h"
#include "glass.h"
#include "identity.h"
#include "system_theme.h"
#include "update_view.h"

#include <base/event_loop.h>
#include <base/timer.h>
#include <ui/application.h>
#include <ui/theme.h>
#include <ui/window.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include <fcntl.h>
#include <sys/file.h>

using namespace cutefish;
using namespace cutefish::ui;
using namespace std::chrono_literals;
using search_core::SearchConfig;
using search_core::tr;
using search_core::UpdateState;

int main(int argc, char** argv)
{
    std::string render; // a picture of the window, for the tests
    std::string theme;
    std::string language;
    std::string phase;
    std::string error;
    int page = 0;
    double scale = 1.0;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string_view option(argv[i]);
        const std::string value(argv[i + 1]);
        if (option == "--render")
            render = value;
        else if (option == "--theme")
            theme = value;
        else if (option == "--language")
            language = value;
        else if (option == "--phase")
            phase = value;
        else if (option == "--error")
            error = value;
        else if (option == "--page")
            page = std::atoi(value.c_str());
        else if (option == "--scale")
            scale = std::clamp(std::atof(value.c_str()), 1.0, 4.0);
    }
    const bool headless = !render.empty();
    if (!search_core::updates_available())
        return 2;
    // One window is enough.
    const int guard = ::open((search_core::data_dir() / "update-window.lock").c_str(),
                             O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (!headless && (guard < 0 || ::flock(guard, LOCK_EX | LOCK_NB) != 0))
        return 0;
    UpdateState state = UpdateState::load();
    if (!phase.empty())
        state.phase = phase;
    if (!error.empty())
        state.error = error;
    // Its signature and its files are checked again before anything is shown.
    const auto release = search_core::Updater(search_core::kVersion, search_core::kReleases, search_core::kUpdateKey,
                                              search_core::fetch_https)
                             .downloaded(state.version);
    if (!release) {
        std::fputs("There is no new version to show.\n", stderr);
        return 1;
    }

    Application app(argc, argv, headless ? Application::Platform::Headless : Application::Platform::Wayland);
    if (!headless && !app.hasConnection())
        return 1;
    app.setApplicationId(search_core::kPackage);
    const SearchConfig config = SearchConfig::load();
    search_core::use_language(language.empty() ? config.ui_language : language);
    Theme::setCurrent(themeForChoice(Theme::current(), theme.empty() ? config.theme : theme));

    auto owned_window = std::make_unique<Window>();
    Window& window = *owned_window;
    window.setTitle(tr("What’s New"));
    window.setBackgroundColor(Color{0, 0, 0, 0});
    window.setUserResizable(false);
    const auto glass = elegant::readGlassSettings();
    window.setBackgroundGlass(elegant::buildGlassMaterial(Theme::current().darkMode, glass.tintAmount(),
                                                          glass.followDock, glass.blur));
    auto owned = std::make_unique<news::UpdateView>(window, *release, state, headless);
    news::UpdateView* view = owned.get();
    window.setContentView(std::move(owned));
    view->resizeToContent();
    view->show(page);

    base::Timer drawing;
    if (headless) {
        window.setScale(scale);
        window.show();
        int tries = 0;
        drawing.onTimeout = [&] {
            if (!view->isLoaded() && ++tries < 100)
                return;
            window.grab(100000000);
            app.quit(window.grab(200000000).savePng(render) ? 0 : 1);
        };
        drawing.start(50ms);
        return app.run();
    }
    // On Wayland a window only leaves the screen when it is destroyed.
    view->onDone = [&] {
        app.loop().post([&] {
            owned_window.reset();
            app.quit(0);
        });
    };
    window.onCloseRequested = [&] { view->onDone(); };
    window.show();
    view->setFocus();
    return app.run();
}
