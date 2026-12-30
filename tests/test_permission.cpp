// The window that asks whether an AppImage may open: keys, buttons and what
// happens to the file with each answer.
#include "chime.h"
#include "permission_view.h"
#include "test_main.h"

#include <base/timer.h>
#include <ui/application.h>
#include <ui/test_input.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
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
    Image first;

    explicit Asked(const fs::path& path, bool still = true)
    {
        UsageStateStore store;
        auto owned = std::make_unique<PermissionView>(
            window, search_core::appimage_request("appimage:a", path.string(), "Star\u202e Map", "", store, true), launcher, still);
        view = owned.get();
        view->onDone = [this] { ++done; };
        window.setBackgroundColor(Color{0, 0, 0, 0});
        window.setContentView(std::move(owned));
        view->resizeToContent();
        window.show();
        first = window.grab(100000000);
        TestInput::setKeyboardFocus(window, true);
        view->setFocus();
    }
    void click(const DialogButton& button)
    {
        const RectF place = button.geometry();
        TestInput::click(window, {place.x + place.width / 2, place.y + place.height / 2});
    }
};

bool samePixels(const Image& a, const Image& b)
{
    return !a.isNull() && a.width() == b.width() && a.height() == b.height()
        && std::equal(a.bits(), a.bits() + a.width() * a.height(), b.bits());
}

// The part of the window between two heights, in fractions, without the rim.
template <typename F>
void each_pixel(const Image& image, double top, double bottom, F&& visit)
{
    const int rim = image.width() / 20;
    for (int y = std::max(rim, int(top * image.height())); y < std::min(image.height() - rim, int(bottom * image.height())); ++y)
        for (int x = rim; x < image.width() - rim; ++x)
            visit(x, y);
}

// Nothing written: one colour from side to side.
bool empty(const Image& image, double top, double bottom)
{
    const int middle = image.height() / 2;
    const auto glass = image.pixel(image.width() / 16, middle);
    bool same = true;
    each_pixel(image, top, bottom, [&](int x, int y) { same &= image.pixel(x, y) == glass; });
    return same;
}

// The mean distance between two images, in levels of green.
double distance(const Image& a, const Image& b, double top, double bottom)
{
    double sum = 0;
    size_t count = 0;
    each_pixel(a, top, bottom, [&](int x, int y) {
        sum += std::abs(int(a.pixel(x, y).g) - int(b.pixel(x, y).g));
        ++count;
    });
    return count ? sum / double(count) : 0;
}

const permission::Light kColours{.across = {{{1, 0.4f, 0.4f}, {0.4f, 1, 0.4f}, {0.4f, 0.4f, 1}}}};

// How much of what will be there at the end is still missing: 0 is all there.
double missing(const Image& now, const Image& blank, const Image& settled, double top, double bottom)
{
    return distance(now, settled, top, bottom) / distance(blank, settled, top, bottom);
}

void test_opening(double scale)
{
    // Without light, to see what happens to the content.
    Asked asked(folder / "sample.AppImage", false);
    auto& window = asked.window;
    asked.view->setLight({.strength = 0});
    // The first frame is the glass alone: nothing flashes before the wave.
    CHECK(empty(asked.first, 0, 1));
    window.setScale(scale);
    // The clock starts after the first frame, however long that one took.
    const uint64_t start = 900000000;
    const auto at = [&](Asked& shown, double seconds) { return shown.window.grab(start + uint64_t(seconds * 1e9)); };
    const auto blank = at(asked, 0);
    CHECK(empty(blank, 0, 1));
    const auto early = at(asked, 0.12);
    const auto middle = at(asked, 0.22);
    const auto late = at(asked, permission::kTimeToRead.count() / 1000.0);
    const auto settled = at(asked, 1.1);

    // It comes with the window, from the top to the bottom.
    CHECK_FALSE(empty(early, 0, 0.30));
    CHECK(empty(early, 0.60, 1));
    // Halfway: coming to rest above, far from its place in the wave, and
    // still nothing below.
    if (distance(blank, settled, 0, 0.20) > 0) // the icon, where the system has one
        CHECK(missing(middle, blank, settled, 0, 0.20) < 0.7);
    CHECK(missing(middle, blank, settled, 0.30, 0.50) > 1.0);
    CHECK(distance(middle, blank, 0.85, 1) < 0.05);
    CHECK(distance(settled, blank, 0.85, 1) > 5.0);
    // The answer is accepted when the buttons can be read.
    const RectF b = asked.view->openButton().geometry();
    const double height = window.size().height;
    CHECK(distance(late, settled, b.y / height, b.bottom() / height) < 1.0);

    // The light is on the wave, has the colours it was given, and does not
    // change the shape of the window nor what stays at the end.
    Asked lit(folder / "sample.AppImage", false);
    lit.view->setLight(kColours);
    CHECK(empty(lit.first, 0, 1));
    lit.window.setScale(scale);
    at(lit, 0);
    const auto wave = at(lit, 0.22);
    CHECK(distance(wave, middle, 0.45, 0.70) > 5.0);
    int red = 0, blue = 0;
    each_pixel(wave, 0.50, 0.70, [&](int x, int y) {
        const auto pixel = wave.pixel(x, y);
        if (x < wave.width() / 5)
            red += pixel.r - pixel.b;
        if (x > wave.width() * 4 / 5)
            blue += pixel.b - pixel.r;
    });
    CHECK(red > 0);
    CHECK(blue > 0);
    CHECK(samePixels(settled, at(lit, 1.1)));
    for (const Image* image : {&early, &middle, &late, &wave})
        CHECK_EQ(image->pixel(0, 0).a, settled.pixel(0, 0).a);
}

// The sound comes with the window, and never while the device is waking up.
void test_sound()
{
    std::ifstream file(GALANTIS_SEARCH_SOUNDS "/appimage.wav", std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), {});
    const auto sound = chime::read_wav(bytes);
    CHECK(sound && sound->size() > 2 * chime::kRate / 2);
    CHECK(sound && std::ranges::any_of(*sound, [](float v) { return v > 0.05f; }));
    CHECK(sound && std::ranges::any_of(*sound, [](float v) { return v < -0.05f; }));
    CHECK(sound && std::ranges::all_of(*sound, [](float v) { return std::abs(v) <= 1.0f; }));
    CHECK_FALSE(chime::read_wav("").has_value());
    for (const size_t cut : {size_t(11), size_t(20), size_t(40), bytes.size() - 1})
        CHECK_FALSE(chime::read_wav(std::string_view(bytes).substr(0, cut)).has_value());
    std::string other = bytes;
    other[22] = 1; // one channel
    CHECK_FALSE(chime::read_wav(other).has_value());

    using Step = chime::Cue::Step;
    chime::Cue cue;
    CHECK(cue.at(5) == Step::Wait);
    cue.awake = 0; // awake for long, with no window yet
    CHECK(cue.at(5) == Step::Wait);
    cue.asked = 5;
    CHECK(cue.at(5) == Step::Begin);
    cue.awake = 4.9; // it has just woken up
    CHECK(cue.at(5) == Step::Wait);
    CHECK(cue.at(5.51) == Step::Begin);
    cue.awake.reset(); // it does not wake up
    CHECK(cue.at(6) == Step::Wait);
    CHECK(cue.at(6.6) == Step::GiveUp);

    // Those of the movements of the search.
    for (const char* name : {"expand", "collapse", "switch"}) {
        std::ifstream one(std::string(GALANTIS_SEARCH_SOUNDS "/") + name + ".wav", std::ios::binary);
        const auto samples = chime::read_wav(std::string((std::istreambuf_iterator<char>(one)), {}));
        CHECK(samples && samples->size() > chime::kRate / 2);
        CHECK(samples && std::ranges::any_of(*samples, [](float v) { return v > 0.02f; }));
    }
    CHECK_EQ(chime::movement({false, 0}, {true, 3}), chime::kExpand);
    CHECK_EQ(chime::movement({true, 3}, {true, 4}), chime::kSwitch);
    CHECK_EQ(chime::movement({true, 3}, {false, 0}), chime::kCollapse);
    CHECK_EQ(int(chime::movement({true, 3}, {true, 3})), 0);
    CHECK_EQ(int(chime::movement({false, 1}, {false, 2})), 0);

    // The one before fades away under the new one, and nothing is left after them.
    const std::vector<float> high(2 * 9600, 0.5f), low(2 * 9600, 0.25f);
    chime::Mixer mixer;
    CHECK(mixer.isIdle());
    std::vector<float> out(2 * 480, 0.0f);
    mixer.play(high);
    mixer.mix(out.data(), 480);
    CHECK(out.front() == 0.5f && out.back() == 0.5f);
    mixer.play(low);
    std::vector<float> next(2 * 4800, 0.0f);
    mixer.mix(next.data(), 4800);
    CHECK(next[0] == 0.75f);
    CHECK(std::ranges::is_sorted(next, std::greater<>()));
    CHECK(next[2 * chime::Mixer::kFade] == 0.25f);
    std::vector<float> rest(2 * 9600, 0.0f);
    mixer.mix(rest.data(), 9600);
    CHECK(rest[2 * 4799] == 0.25f && rest[2 * 4800] == 0.0f);
    CHECK(mixer.isIdle());
}

// The corner of the Elegant style is rounder than that of the system.
void test_corner()
{
    Asked modern(folder / "sample.AppImage");
    Asked elegant(folder / "sample.AppImage");
    elegant.view->setCornerRadius(permission::kElegantCorner);
    const auto system = modern.window.grab(200000000);
    const auto menu = elegant.window.grab(200000000);
    const int right = menu.width() - 1, bottom = menu.height() - 1;
    // Between the two curves there is panel in one and nothing in the other.
    for (const auto& [x, y] : {std::pair{7, 7}, {right - 7, 7}, {7, bottom - 7}, {right - 7, bottom - 7}}) {
        CHECK(system.pixel(x, y).a > 0);
        CHECK_EQ(int(menu.pixel(x, y).a), 0);
    }
    CHECK_EQ(menu.pixel(14, 14).a, system.pixel(14, 14).a);

    // The wave does not go past it.
    Asked lit(folder / "sample.AppImage", false);
    lit.view->setCornerRadius(permission::kElegantCorner);
    lit.view->setLight(kColours);
    const uint64_t start = 900000000;
    lit.window.grab(start);
    for (const double seconds : {0.05, 0.22, 0.40}) {
        const auto wave = lit.window.grab(start + uint64_t(seconds * 1e9));
        for (const auto& [x, y] : {std::pair{7, 7}, {right - 7, 7}, {7, bottom - 7}, {right - 7, bottom - 7}})
            CHECK_EQ(int(wave.pixel(x, y).a), 0);
        // Nor does it fill the pixels that the curve only crosses.
        int worst = 0;
        for (int y = 0; y < 60; ++y)
            for (int x = 0; x < 60; ++x)
                worst = std::max(worst, wave.pixel(x, y).a - menu.pixel(x, y).a);
        CHECK(worst <= 2);
    }
}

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
        asked.view->setLight(kColours);
        TestInput::typeKey(asked.window, key::Return);
        asked.click(asked.view->openButton()); // and the pointer stays there
        CHECK_EQ(asked.done, 0);
        CHECK_EQ(mode(file), mode_t{0600});
        cutefish::base::Timer later;
        later.setSingleShot(true);
        later.onTimeout = [&] { app.quit(0); };
        later.start(permission::kTimeToRead + 200ms);
        app.run();

        auto& window = asked.window;
        // The loop above drew at the time of the clock, and the frames go on from there.
        uint64_t now = uint64_t(std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count());
        const auto frames = [&now](Window& shown, int count) {
            Image last;
            while (count-- > 0)
                last = shown.grab(now += 16666667);
            return last;
        };
        // The pointer was over the button before it was enabled.
        window.grab(now); // the first one of the opening
        now += 1100000000;
        const auto waiting = frames(window, 45);
        TestInput::leavePointer(window);
        const auto rest = frames(window, 45);
        CHECK_FALSE(samePixels(waiting, rest));

        // With the opening over, these are the pixels of a window without it.
        Asked plain(file);
        CHECK(samePixels(rest, frames(plain.window, 3)));

        // The light is only around the button, follows the pointer and goes.
        const auto b = asked.view->openButton().geometry();
        const int below = int(b.bottom()) + 2;
        const int left = int(b.x + b.width * 0.2), right = int(b.x + b.width * 0.8);
        const auto point = [&](int x) { TestInput::movePointer(window, {double(x), b.y + b.height / 2}); };
        point(left);
        const auto one = frames(window, 45);
        CHECK_FALSE(rest.pixel(left, below) == one.pixel(left, below));
        CHECK(rest.pixel(left, 48) == one.pixel(left, 48));
        point(right);
        const auto other = frames(window, 45);
        CHECK_FALSE(one.pixel(left, below) == other.pixel(left, below));
        CHECK_FALSE(one.pixel(right, below) == other.pixel(right, below));
        // Leaving and coming back in the middle turns around.
        TestInput::leavePointer(window);
        const auto leaving = frames(window, 3);
        CHECK_FALSE(samePixels(leaving, other));
        CHECK_FALSE(samePixels(leaving, rest));
        point(right);
        CHECK(distance(frames(window, 45), other, 0, 1) < 0.01);
        TestInput::leavePointer(window);
        CHECK(samePixels(rest, frames(window, 45)));
        CHECK_EQ(asked.done, 0);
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
        test_opening(1);
        test_opening(1.5);
        test_corner();
        test_sound();
        test_answers(app);
        test_other_ends();
    }
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    return search_test::report("test_permission");
}
