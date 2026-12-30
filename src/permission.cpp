// The window that asks whether an AppImage may open. The search starts it with
// the request.
#include "core/actions.h"
#include "core/appimage_launch.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/platform.h"
#include "core/wallpaper.h"
#include "glass.h"
#include "identity.h"
#include "permission_view.h"
#include "system_theme.h"

#include <base/event_loop.h>
#include <base/timer.h>
#include <ui/application.h>
#include <ui/theme.h>
#include <ui/window.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <sys/socket.h>
#include <thread>

using namespace cutefish;
using namespace cutefish::ui;
using namespace std::chrono_literals;
using search_core::AppImageRequest;
using search_core::Json;
using search_core::SearchConfig;
using search_core::tr;

int main(int argc, char** argv)
{
    std::string request_text;
    std::string render; // a picture of the window, for the tests
    std::string theme;
    std::string language;
    std::string failure;
    std::string site;
    double scale = 1.0;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--render" && i + 1 < argc)
            render = argv[++i];
        else if (arg == "--theme" && i + 1 < argc)
            theme = argv[++i];
        else if (arg == "--language" && i + 1 < argc)
            language = argv[++i];
        else if (arg == "--failure" && i + 1 < argc)
            failure = argv[++i];
        else if (arg == "--scale" && i + 1 < argc)
            scale = std::clamp(std::atof(argv[++i]), 1.0, 4.0);
        else if (arg == "--site" && i + 1 < argc)
            site = argv[++i];
        else if (request_text.empty() && arg.size() < 65536)
            request_text = arg;
    }
    const auto parsed = Json::parse(request_text);
    AppImageRequest request = parsed ? AppImageRequest::from_json(*parsed) : AppImageRequest{};
    if (!search_core::is_absolute(request.path) || request.identity.empty() || request.name.empty()
        || request.question.empty()) {
        std::fputs("Search opens this window by itself.\n", stderr);
        return 2;
    }

    request.site = site.empty() ? search_core::download_site(request.path) : site;

    const bool headless = !render.empty();
    const SearchConfig config = SearchConfig::load();
    // Opened now, so that it is ready with the first frame. It ends by itself.
    std::optional<int> sound;
    if (!headless && config.opening_sound)
        sound = search_core::spawn_listening({search_core::program_path("chime")});
    Application app(argc, argv, headless ? Application::Platform::Headless : Application::Platform::Wayland);
    if (!headless && !app.hasConnection())
        return 1;
    app.setApplicationId(search_core::kPackage);
    search_core::use_language(language.empty() ? config.ui_language : language);
    const Theme system = Theme::current();
    Theme::setCurrent(themeForChoice(system, theme.empty() ? config.theme : theme));

    // It outlives the window: the program stays a little, with nothing on the
    // screen, to tell when the application closes right after it was opened.
    search_core::AppImageLauncher launcher([](const std::string& name) {
        search_core::notify_desktop(
            search_core::format(tr("{name} could not be opened"), {{"name", permission::plain(name)}}),
            tr("It closed as soon as it was opened. The file may be incomplete: download it again."));
    });
    auto owned_window = std::make_unique<Window>();
    Window& window = *owned_window;
    window.setTitle(tr("Permission to Open"));
    window.setBackgroundColor(Color{0, 0, 0, 0});
    window.setUserResizable(false);
    window.setSkipTaskbar(false);
    window.setLevel(WindowLevel::Floating); // it waits for an answer
    const auto glass = elegant::readGlassSettings();
    window.setBackgroundGlass(elegant::buildGlassMaterial(Theme::current().darkMode, glass.tintAmount(),
                                                          glass.followDock, glass.blur));
    auto owned = std::make_unique<permission::PermissionView>(window, request, launcher, headless);
    permission::PermissionView* view = owned.get();
    window.setContentView(std::move(owned));
    if (config.visual_style != "classic")
        view->setCornerRadius(permission::kElegantCorner);
    view->resizeToContent();
    if (!failure.empty())
        view->fail(failure);

    if (headless) {
        window.setScale(scale);
        window.show();
        window.grab(100000000);
        window.grab(200000000).savePng(render);
        return 0;
    }
    base::Timer waiting;
    waiting.onTimeout = [&] {
        if (!launcher.watching())
            app.quit(0);
    };
    // On Wayland a window only leaves the screen when it is destroyed.
    view->onDone = [&] {
        app.loop().post([&] {
            owned_window.reset();
            waiting.start(100ms);
        });
    };
    window.onCloseRequested = [&] { view->onDone(); };
    // The colours of the wallpaper are kept from the last time. When it is
    // another one, the wave starts white while a thread reads the picture.
    std::atomic<bool> leaving = false;
    std::jthread reader;
    if (config.opening_light == "none") {
        view->setLight({.strength = 0});
    } else if (config.opening_light == "wallpaper") {
        if (const auto known = search_core::known_wallpaper_light()) {
            view->setLight({.across = *known});
        } else {
            reader = std::jthread([&, loop = app.loop().handle()] {
                if (const auto light = search_core::read_wallpaper_light(&leaving))
                    loop.post([&, light] {
                        if (owned_window)
                            view->setLight({.across = *light});
                    });
            });
        }
    }
    view->onShown = [&] {
        if (sound)
            ::send(*sound, "1", 1, MSG_NOSIGNAL);
    };
    window.show();
    window.activate();
    view->setFocus();
    const int result = app.run();
    leaving = true;
    return result;
}
