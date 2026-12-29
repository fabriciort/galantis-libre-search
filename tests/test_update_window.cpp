// The window of the news: pages, answers and how it follows an installation.
// Nothing here is downloaded or installed.
#include "core/config.h"
#include "test_main.h"
#include "update_view.h"

#include <ui/application.h>
#include <ui/test_input.h>

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

namespace fs = std::filesystem;
using namespace cutefish::ui;
using search_core::Release;
using search_core::UpdateNote;
using search_core::UpdateState;

namespace {

Release release(int with_picture, int without)
{
    Release one;
    one.version = "9.0.0";
    auto& news = one.news["en_US"];
    news.title = "News";
    for (int i = 0; i < with_picture; ++i)
        news.notes.push_back(UpdateNote{"new", "Title", "Text", "missing.webp"});
    for (int i = 0; i < without; ++i)
        news.notes.push_back(UpdateNote{i % 2 ? "better" : "fixed", "Title", "Text", ""});
    return one;
}

UpdateState state(const std::string& phase, const std::string& error = {})
{
    UpdateState one;
    one.phase = phase;
    one.version = "9.0.0";
    one.error = error;
    one.save();
    return one;
}

struct Shown {
    Window window;
    news::UpdateView* view = nullptr;
    int closed = 0;

    Shown(const Release& release, const UpdateState& state)
    {
        auto owned = std::make_unique<news::UpdateView>(window, release, state, true);
        view = owned.get();
        window.setContentView(std::move(owned));
        view->onDone = [this] { ++closed; };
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

void test_pages()
{
    // One for each picture; the others share the last ones.
    CHECK_EQ(Shown(release(2, 3), state("ready")).view->pages(), 3);
    CHECK_EQ(Shown(release(0, 3), state("ready")).view->pages(), 1);
    CHECK_EQ(Shown(release(1, 0), state("ready")).view->pages(), 1);
    CHECK_EQ(Shown(release(0, 11), state("ready")).view->pages(), 3);

    Shown shown(release(2, 1), state("ready"));
    CHECK_EQ(shown.view->page(), 0);
    TestInput::typeKey(shown.window, key::Left);
    CHECK_EQ(shown.view->page(), 0);
    for (const int page : {1, 2, 2}) {
        TestInput::typeKey(shown.window, key::Right);
        CHECK_EQ(shown.view->page(), page);
    }
    shown.window.grab(200000000);
}

void test_answers()
{
    // It appears by itself: what is being typed does not answer it.
    Shown typed(release(1, 1), state("ready"));
    TestInput::typeKey(typed.window, key::Return);
    TestInput::typeKey(typed.window, key::Return);
    CHECK_EQ(typed.closed, 0);
    CHECK_EQ(UpdateState::load().phase, std::string("ready"));
    TestInput::typeKey(typed.window, key::Escape);
    CHECK_EQ(typed.closed, 1);
    CHECK(UpdateState::load().skipped.empty());

    Shown later(release(1, 1), state("ready"));
    later.click(later.view->laterButton());
    CHECK_EQ(later.closed, 1);
    CHECK(UpdateState::load().skipped.empty());

    Shown skip(release(1, 1), state("ready"));
    skip.click(skip.view->skipButton());
    CHECK_EQ(skip.closed, 1);
    CHECK_EQ(UpdateState::load().skipped, std::string("9.0.0"));
}

void test_installation()
{
    Shown shown(release(1, 1), state("ready"));
    CHECK(shown.view->nextButton().isVisible());
    CHECK(shown.view->skipButton().isVisible());

    shown.view->follow(state("installing"));
    CHECK_FALSE(shown.view->nextButton().isVisible());
    CHECK_FALSE(shown.view->laterButton().isVisible());
    CHECK_FALSE(shown.view->skipButton().isVisible());
    shown.window.grab(200000000);

    // The version did not open: there is nothing to try again.
    shown.view->follow(state("failed", "restored"));
    CHECK_FALSE(shown.view->nextButton().isVisible());
    CHECK(shown.view->laterButton().isVisible());

    shown.view->follow(state("installed"));
    CHECK(shown.view->nextButton().isVisible());
    CHECK_FALSE(shown.view->laterButton().isVisible());
    CHECK_FALSE(shown.view->skipButton().isVisible());
    shown.window.grab(300000000);
    TestInput::typeKey(shown.window, key::Return);
    CHECK_EQ(shown.closed, 1);
    shown.click(shown.view->nextButton());
    CHECK_EQ(shown.closed, 2);
}

} // namespace

int main(int argc, char** argv)
{
    std::string pattern = (fs::temp_directory_path() / "search-news-XXXXXX").string();
    const fs::path folder = ::mkdtemp(pattern.data());
    ::setenv("HOME", folder.c_str(), 1);
    for (const char* name : {"XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"})
        ::setenv(name, (folder / name).c_str(), 1);
    search_core::make_private_dir(search_core::data_dir());
    {
        Application app(argc, argv, Application::Platform::Headless);
        search_core::use_language("en_US");
        test_pages();
        test_answers();
        test_installation();
    }
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    return search_test::report("test_update_window");
}
