// The Preferences: pages, history, what each control saves, and room for the
// texts. The window is never shown and nothing outside the test is touched.
#define main settings_main
#include "../src/settings.cpp"
#undef main

#include "test_main.h"

#include <ui/test_input.h>

#include <cstdlib>

namespace {

namespace fs = std::filesystem;

template<typename T>
void collect(View& root, std::vector<T*>& found)
{
    for (const auto& child : root.children()) {
        if (!child->isVisible())
            continue;
        if (auto* one = dynamic_cast<T*>(child.get()))
            found.push_back(one);
        collect(*child, found);
    }
}

struct Shown {
    Window window;
    SettingsAppView* view = nullptr;
    uint64_t time = 100000000;

    explicit Shown(const std::string& page, SizeF size = {920, 640})
    {
        auto owned = std::make_unique<SettingsAppView>(window, page, true);
        view = owned.get();
        window.setContentView(std::move(owned));
        window.resize(size);
        window.show();
        TestInput::setKeyboardFocus(window, true);
        draw();
    }
    void draw()
    {
        for (int i = 0; i < 3; ++i)
            window.grab(time += 1000000000);
    }
    template<typename T>
    std::vector<T*> all()
    {
        std::vector<T*> found;
        collect(*view, found);
        return found;
    }
    SettingRow* row(const std::string& title)
    {
        for (SettingRow* one : all<SettingRow>()) {
            if (one->title()->text() == title)
                return one;
        }
        search_test::fail(__FILE__, __LINE__, "no row " + title);
        std::exit(1);
    }
    template<typename T>
    T* in(const std::string& title)
    {
        std::vector<T*> found;
        collect(*row(title), found);
        if (!found.empty())
            return found.front();
        search_test::fail(__FILE__, __LINE__, "no control in " + title);
        std::exit(1);
    }
    // At a part of its width.
    void click(View* one, double part = 0.5)
    {
        const RectF at = one->geometry();
        const PointF place = one->mapToWindow({at.width * part, at.height * 0.5});
        TestInput::click(window, place);
        draw();
    }
    PillButton* button(const std::string& text)
    {
        for (PillButton* one : all<PillButton>()) {
            for (const auto& child : one->children()) {
                if (auto* label = dynamic_cast<Label*>(child.get()); label && label->text() == text)
                    return one;
            }
        }
        return nullptr;
    }
    bool says(const std::string& text)
    {
        return std::ranges::any_of(all<Label>(), [&](Label* one) { return one->text() == text; });
    }
    void key(uint32_t key, uint32_t modifiers = NoModifier)
    {
        TestInput::typeKey(window, key, modifiers);
        draw();
    }
    // Where the page is, by the title beside the arrows.
    std::string title()
    {
        for (Label* one : all<Label>()) {
            if (one->parent() == view && one->geometry().x > kSidebarWidth)
                return one->text();
        }
        return {};
    }
};

void test_history()
{
    Shown shown("aparencia");
    auto* arrows = shown.all<NavigationButtons>().front();
    CHECK_EQ(shown.title(), std::string("Appearance"));
    CHECK_FALSE(arrows->back()->isEnabled());
    CHECK_FALSE(arrows->forward()->isEnabled());
    shown.click(shown.all<NavItemView>()[kSearch]);
    CHECK_EQ(shown.title(), std::string("Search"));
    shown.click(shown.row("Allowed AppImages"));
    CHECK_EQ(shown.title(), std::string("Allowed AppImages"));
    shown.click(arrows->back());
    CHECK_EQ(shown.title(), std::string("Search"));
    CHECK(arrows->forward()->isEnabled());
    shown.key(key::Left, AltModifier);
    CHECK_EQ(shown.title(), std::string("Appearance"));
    shown.key(key::Right, AltModifier);
    shown.key(key::Right, AltModifier);
    CHECK_EQ(shown.title(), std::string("Allowed AppImages"));
    CHECK_FALSE(arrows->forward()->isEnabled());
    // A visit after going back forgets what was ahead.
    shown.click(arrows->back());
    shown.click(shown.all<NavItemView>()[kPrivacy]);
    CHECK_FALSE(arrows->forward()->isEnabled());
    // The section of a page inside another also leaves it.
    CHECK(shown.view->open("atalhos/teclas"));
    shown.draw();
    shown.click(shown.all<NavItemView>()[kShortcuts]);
    CHECK_EQ(shown.title(), std::string("Shortcuts"));
    CHECK_FALSE(shown.view->open("nothing"));
}

void test_scroll_is_kept()
{
    Shown shown("arquivos", {760, 520});
    auto* scroll = shown.all<ScrollView>().front();
    scroll->setScrollPosition({0, 120});
    shown.draw();
    shown.click(shown.in<Switch>("Include hidden files"));
    CHECK(SearchConfig::load().index_hidden_files);
    CHECK_EQ(scroll->scrollPosition().y, 120.0);
    shown.view->retranslate(); // makes the page again
    shown.draw();
    CHECK_EQ(scroll->scrollPosition().y, 120.0);
    shown.view->open("arquivos/ignorados");
    shown.draw();
    CHECK_EQ(scroll->scrollPosition().y, 0.0);
    shown.key(key::Left, AltModifier);
    CHECK_EQ(scroll->scrollPosition().y, 120.0);
}

void test_controls_save()
{
    Shown shown("busca");
    CHECK(shown.button("Undo") == nullptr);
    const int before = SearchConfig::load().max_results_per_category;
    shown.click(shown.in<Stepper>("Results per category"), 0.9);
    CHECK_EQ(SearchConfig::load().max_results_per_category, before + 1);
    CHECK_EQ(shown.in<ResetDotButton>("Results per category")->isVisible(), true);
    shown.click(shown.in<ResetDotButton>("Results per category"));
    CHECK_EQ(SearchConfig::load().max_results_per_category, before);
    shown.click(shown.in<SegmentedControl>("When you press Enter"), 0.75);
    CHECK_EQ(SearchConfig::load().appimage_action, std::string("ask"));
    shown.click(shown.button("Undo"));
    CHECK_EQ(SearchConfig::load().appimage_action, std::string("open"));
    CHECK_EQ(shown.in<SegmentedControl>("When you press Enter")->currentIndex(), 0);
    shown.click(shown.in<SegmentedControl>("Light of the opening"), 0.5);
    CHECK_EQ(SearchConfig::load().opening_light, std::string("white"));
    shown.click(shown.in<SegmentedControl>("Light of the opening"), 0.9);
    CHECK_EQ(SearchConfig::load().opening_light, std::string("none"));
    shown.click(shown.in<SegmentedControl>("Light of the opening"), 0.1);
    CHECK_EQ(SearchConfig::load().opening_light, std::string("wallpaper"));
    CHECK(SearchConfig::load().opening_sound);
    shown.click(shown.in<Switch>("Sound of the opening"));
    CHECK_FALSE(SearchConfig::load().opening_sound);
    shown.click(shown.in<Switch>("Sound of the opening"));

    // The page is made again by an undo, and the keys still work after it.
    shown.click(shown.in<Switch>("Reef applications"));
    shown.click(shown.in<Switch>("Extra system search"));
    shown.key('z', ControlModifier);
    shown.key('z', ControlModifier);
    CHECK(SearchConfig::load().enable_reef_apps);
    CHECK(SearchConfig::load().enable_plocate_fallback);

    // An address without the text to look for is refused and explained.
    const std::string address = SearchConfig::load().web_search_url;
    auto* field = shown.in<TextField>("Search engine address");
    field->setText("https://example.com/");
    field->onAccepted();
    shown.draw();
    CHECK(shown.says("Start with https:// or http:// and include {query}. The previous address was kept."));
    CHECK_EQ(SearchConfig::load().web_search_url, address);
    field->setText("https://example.com/?q={query}");
    field->onAccepted();
    shown.draw();
    CHECK(shown.says("Put {query} where the searched text goes."));
    CHECK_EQ(SearchConfig::load().web_search_url, std::string("https://example.com/?q={query}"));
}

void test_sliders_save_once()
{
    Shown shown("aparencia", {920, 1500});
    auto* slider = shown.in<Slider>("Background blur");
    const int before = SearchConfig::load().blur_strength;
    const auto at = [&](double part) {
        return slider->mapToWindow({slider->geometry().width * part, slider->geometry().height * 0.5});
    };
    TestInput::press(shown.window, at(0.4));
    TestInput::movePointer(shown.window, at(0.6));
    TestInput::movePointer(shown.window, at(0.8));
    CHECK_EQ(SearchConfig::load().blur_strength, before);
    TestInput::release(shown.window, at(0.8));
    shown.draw();
    CHECK(SearchConfig::load().blur_strength > 70);
    shown.key('z', ControlModifier); // one step back is the whole movement
    CHECK_EQ(SearchConfig::load().blur_strength, before);
    CHECK(shown.button("Undo") == nullptr);

    // The keyboard saves too.
    slider = shown.in<Slider>("Background blur");
    slider->setFocus();
    shown.key(key::Right);
    CHECK_EQ(SearchConfig::load().blur_strength, before + 1);

    // With the tint of the dock, the slider of the tint rests.
    shown.click(shown.in<Switch>("Same tint as the dock"));
    CHECK(SearchConfig::load().follow_dock_tint);
    CHECK_FALSE(shown.row("Glass tint")->isEnabled());
}

// Choosing the other mode here does not make the page again: what is on it
// has to follow by itself.
void test_theme_choice_repaints()
{
    Shown shown("aparencia");
    for (const double part : {0.5, 0.85}) { // light, dark
        shown.click(shown.in<PictureChoice>("Theme"), part);
        TestInput::leavePointer(shown.window);
        shown.draw();
        const auto followed = shown.window.grab(shown.time += 1000000000);
        shown.view->retranslate();
        shown.draw();
        TestInput::leavePointer(shown.window);
        const auto again = shown.window.grab(shown.time += 1000000000);
        size_t different = 0;
        for (size_t i = 0; i < static_cast<size_t>(followed.width()) * static_cast<size_t>(followed.height()); ++i)
            different += followed.bits()[i] != again.bits()[i];
        CHECK_EQ(different, size_t{0});
    }
    CHECK_EQ(SearchConfig::load().theme, std::string("dark"));
}

void test_picture_choices()
{
    Shown shown("aparencia");
    auto* style = shown.in<PictureChoice>("Style");
    CHECK_EQ(style->currentIndex(), 0);
    shown.click(style, 0.8);
    CHECK_EQ(SearchConfig::load().visual_style, std::string("classic"));
    CHECK(shown.in<ResetDotButton>("Style")->isVisible());
    // The keys stop at the ends.
    style->setFocus(FocusReason::Keyboard);
    shown.key(key::Right);
    CHECK_EQ(style->currentIndex(), 1);
    shown.key(key::Left);
    CHECK_EQ(SearchConfig::load().visual_style, std::string("golden-gate"));
    shown.key(key::Left);
    CHECK_EQ(style->currentIndex(), 0);
    shown.click(style, 0.8);
    shown.click(shown.in<ResetDotButton>("Style"));
    CHECK_EQ(style->currentIndex(), 0);
    CHECK_EQ(SearchConfig::load().visual_style, std::string("golden-gate"));
    // A press that leaves its picture chooses nothing.
    const auto at = [&](double part) {
        return style->mapToWindow({style->geometry().width * part, style->geometry().height * 0.4});
    };
    TestInput::press(shown.window, at(0.8));
    TestInput::movePointer(shown.window, at(0.2));
    TestInput::release(shown.window, at(0.2));
    shown.draw();
    CHECK_EQ(style->currentIndex(), 0);
}

// The bar in the picture is where the search opens.
void test_position()
{
    Shown shown("aparencia", {920, 1500});
    auto* picker = shown.all<PositionPicker>().front();
    auto* reset = shown.button("Reset Position");
    CHECK(picker->spot() == placement::Spot{});
    CHECK_FALSE(reset->isEnabled());
    const auto at = [&](double x, double y) {
        const RectF view = picker->geometry();
        return picker->mapToWindow({view.width * x, view.height * y});
    };
    const auto drag = [&](PointF from, PointF to) {
        TestInput::press(shown.window, from);
        for (int i = 1; i <= 4; ++i)
            TestInput::movePointer(shown.window, from + (to - from) * (i / 4.0));
        TestInput::release(shown.window, to);
        shown.draw();
    };
    const RectF bar = picker->bar();
    const PointF middle = picker->mapToWindow({bar.x + bar.width / 2, bar.y + bar.height / 2});
    drag(middle, at(0.36, 0.7));
    SearchConfig saved = SearchConfig::load();
    CHECK_EQ(saved.position_x, 0.25);
    CHECK_EQ(saved.position_y, 0.725);
    CHECK(reset->isEnabled());
    // The keys go from point to point, and one step back is one movement.
    picker->setFocus(FocusReason::Keyboard);
    shown.key(key::Down);
    CHECK_EQ(SearchConfig::load().position_y, 1.0);
    shown.key(key::Right);
    CHECK_EQ(SearchConfig::load().position_x, 0.5);
    shown.key('z', ControlModifier);
    CHECK_EQ(SearchConfig::load().position_x, 0.25);
    // The other pointer buttons and what is around the picture do nothing.
    picker = shown.all<PositionPicker>().front();
    TestInput::click(shown.window, picker->mapToWindow({4, 40}));
    CHECK_EQ(SearchConfig::load().position_x, 0.25);

    // Free: exactly there.
    shown.click(shown.in<SegmentedControl>("When you move it"), 0.8);
    CHECK_EQ(SearchConfig::load().position_mode, std::string("free"));
    TestInput::click(shown.window, at(0.53, 0.44));
    shown.draw();
    saved = SearchConfig::load();
    CHECK(saved.position_x > 0.5 && saved.position_x < 0.7 && saved.position_x != 0.5);
    CHECK(std::ranges::find(placement::kRows, saved.position_y) == placement::kRows.end());
    picker->setFocus(FocusReason::Keyboard);
    shown.key(key::Left);
    CHECK(std::abs(SearchConfig::load().position_x - saved.position_x + 0.02) < 1e-9);

    // The search was moved on the screen in the meantime: another option does not take it back.
    saved = SearchConfig::load();
    saved.position_x = 0.9;
    saved.position_screen = "DP-7";
    saved.save();
    shown.click(shown.in<Switch>("Remember where I leave it"));
    CHECK_FALSE(SearchConfig::load().position_remember);
    CHECK_EQ(SearchConfig::load().position_x, 0.9);
    shown.key('z', ControlModifier);
    CHECK(SearchConfig::load().position_remember);
    CHECK_EQ(SearchConfig::load().position_x, 0.9);
    CHECK_EQ(SearchConfig::load().position_screen, std::string("DP-7"));

    shown.click(shown.button("Reset Position"));
    saved = SearchConfig::load();
    CHECK(saved.position_x == placement::Spot{}.x && saved.position_y == placement::Spot{}.y && saved.position_screen.empty());
    CHECK_EQ(saved.position_mode, std::string("free"));
    CHECK_FALSE(shown.button("Reset Position")->isEnabled());
}

// The story of the preview ends by itself, and stops when nobody sees it.
void test_preview_rests()
{
    Shown shown("aparencia", {760, 520});
    auto* scene = shown.all<SearchScene>().front();
    const auto seconds = [&](double length) {
        for (int i = 0; i < static_cast<int>(length * 20); ++i)
            shown.window.grab(shown.time += 50000000);
    };
    const auto still = shown.window.grab(shown.time += 16666667);
    const auto same = [&] {
        const auto now = shown.window.grab(shown.time += 16666667);
        return std::equal(still.bits(), still.bits() + static_cast<size_t>(still.width()) * static_cast<size_t>(still.height()), now.bits());
    };
    CHECK_FALSE(scene->isPlaying());
    scene->setActive(true);
    CHECK(scene->isPlaying());
    seconds(5);
    CHECK_FALSE(same());
    seconds(15);
    CHECK_FALSE(scene->isPlaying());
    CHECK(same());
    // Coming back to the window does not start it again; another window in use stops it.
    scene->setActive(false);
    scene->setActive(true);
    CHECK_FALSE(scene->isPlaying());
    shown.click(shown.in<PictureChoice>("Style"), 0.8);
    CHECK(scene->isPlaying());
    seconds(1);
    scene->setActive(false);
    seconds(1);
    CHECK_FALSE(scene->isPlaying());
    // Out of sight it stops too, and a value being chosen shows the search open.
    scene->setActive(true);
    shown.click(shown.in<PictureChoice>("Style"), 0.2);
    CHECK(scene->isPlaying());
    shown.all<ScrollView>().front()->setScrollPosition({0, 300});
    seconds(0.2);
    CHECK_FALSE(scene->isPlaying());
    shown.all<ScrollView>().front()->setScrollPosition({0, 0});
    shown.click(shown.in<PictureChoice>("Style"), 0.8);
    auto* slider = shown.in<Slider>("Background blur");
    slider->setFocus();
    shown.key(key::Right);
    seconds(0.5);
    CHECK_FALSE(scene->isPlaying());
}

// Each part of the story begins as the one before it ends.
void test_preview_is_continuous()
{
    const auto near = [](const ScenePose& a, const ScenePose& b, double most) {
        // Without the search on the screen, the rest of it is not seen.
        const bool hidden = a.pill < 0.01 && b.pill < 0.01;
        for (double ScenePose::*value : {&ScenePose::pill, &ScenePose::app, &ScenePose::running, &ScenePose::bounce}) {
            if (std::abs(a.*value - b.*value) > most)
                return false;
        }
        for (double ScenePose::*value : {&ScenePose::typed, &ScenePose::found, &ScenePose::card, &ScenePose::rows,
                                         &ScenePose::select, &ScenePose::press}) {
            if (!hidden && std::abs(a.*value - b.*value) > most)
                return false;
        }
        return true;
    };
    CHECK(near(scene::opening(scene::kOpening), {}, 0.004));
    CHECK(near(scene::use(0), {}, 0.004));
    CHECK(near(scene::use(scene::kUsing), scene::opening(0), 0.004));
    for (double t = 0; t < scene::kOpening; t += 1 / 60.0)
        CHECK(near(scene::opening(t), scene::opening(t + 1 / 60.0), 0.3));
    for (double t = 0; t < scene::kUsing; t += 1 / 60.0)
        CHECK(near(scene::use(t), scene::use(t + 1 / 60.0), 0.55));
}

void test_ignored_lists()
{
    Shown shown("arquivos/ignorados");
    const auto fields = shown.all<TextField>();
    CHECK_EQ(fields.size(), size_t{3}); // one for each list and the one of the sidebar
    fields[0]->setText(" dist ");
    shown.click(shown.button("Add"));
    auto names = SearchConfig::load().excluded_dirs;
    CHECK(std::ranges::find(names, "dist") != names.end());
    CHECK(shown.says("dist"));
    shown.click(shown.in<PillButton>("dist"));
    CHECK(SearchConfig::load().excluded_dirs == SearchConfig().excluded_dirs);
    // A type gets its dot, and Enter adds it too.
    auto* type = shown.all<TextField>()[1];
    type->setText("BAK2");
    type->onAccepted();
    base::Timer soon; // the page is made again after the event
    soon.onTimeout = [] { base::EventLoop::current()->quit(); };
    soon.start(30ms);
    base::EventLoop::current()->run();
    soon.stop();
    shown.draw();
    const auto types = SearchConfig::load().excluded_extensions;
    CHECK(std::ranges::find(types, ".bak2") != types.end());
}

void test_limits_and_keys()
{
    {
        Shown shown("arquivos");
        const int before = SearchConfig::load().max_content_file_kb;
        auto* field = shown.in<TextField>("Largest text file read, in KB");
        field->setText("many");
        field->onAccepted();
        shown.draw();
        CHECK(shown.says("Use only numbers in the limits"));
        CHECK_EQ(SearchConfig::load().max_content_file_kb, before);
        field->setText("512");
        field->onAccepted();
        shown.draw();
        CHECK_EQ(SearchConfig::load().max_content_file_kb, 512);
    }
    Shown shown("atalhos/teclas");
    auto* field = shown.in<TextField>("Open Terminal");
    field->setText("term");
    field->onAccepted();
    CHECK_EQ(UsageStateStore().quick_keys().size(), size_t{1});
    shown.draw();
    shown.click(shown.in<ResetDotButton>("Open Terminal"));
    CHECK(UsageStateStore().quick_keys().empty());
}

void test_recording_a_shortcut()
{
    Shown shown("atalhos");
    CHECK(shown.all<ShortcutCaptureView>().empty());
    shown.click(shown.button("Record…"));
    CHECK_EQ(shown.all<ShortcutCaptureView>().size(), size_t{1});
    shown.key(key::Escape);
    CHECK(shown.all<ShortcutCaptureView>().empty());
    shown.click(shown.button("Record…"));
    shown.key('k', ControlModifier | AltModifier);
    CHECK(shown.all<ShortcutCaptureView>().empty());
    CHECK(shown.in<RowComboBox>("Open the search")->sizeHint().width > 60);
    CHECK(shown.says("Shortcut changed to " + search_core::format_shortcut_label('k', 6)));
}

void test_filter()
{
    Shown shown("aparencia");
    shown.key('f', ControlModifier);
    TestInput::typeText(shown.window, "appimage");
    shown.draw();
    CHECK_EQ(shown.all<NavItemView>().size(), size_t{1});
    CHECK_EQ(shown.title(), std::string("Search"));
    CHECK_FALSE(shown.all<NavigationButtons>().front()->back()->isEnabled()); // typing is not a visit
    TestInput::typeText(shown.window, "zzz");
    shown.draw();
    CHECK(shown.all<NavItemView>().empty());
    CHECK(shown.says("Nothing found"));
}

// In every language, in the smallest window: no row over another, nothing
// outside its group and no title cut.
void test_room_for_the_texts()
{
    for (const std::string language : {"en_US", "pt_BR"}) {
        search_core::use_language(language);
        std::vector<std::string> pages;
        for (const SectionInfo& info : kSections)
            pages.push_back(info.key);
        for (const SubInfo& info : kSubs)
            pages.push_back(info.key);
        for (const std::string& page : pages) {
            for (const SizeF size : {SizeF{kMinWidth, kMinHeight}, SizeF{1600, 900}}) {
                Shown shown(page, size);
                for (Group* group : shown.all<Group>()) {
                    double y = 0;
                    for (const auto& row : group->children()) {
                        CHECK_EQ(row->geometry().y, y);
                        y += row->geometry().height;
                    }
                    CHECK(std::abs(group->geometry().height - y) <= 1.0);
                }
                for (SettingRow* row : shown.all<SettingRow>()) {
                    std::vector<RectF> places;
                    for (const auto& child : row->children()) {
                        const RectF at = child->geometry();
                        if (!child->isVisible() || at.width <= 0 || at.height <= 0)
                            continue;
                        if (auto* label = dynamic_cast<Label*>(child.get()); label && label->text().empty())
                            continue;
                        const bool fits = at.x >= 0 && at.y >= 0 && at.y + at.height <= row->geometry().height + 0.5;
                        bool alone = true;
                        for (const RectF& other : places)
                            alone = alone && (at.x + at.width <= other.x + 0.5 || other.x + other.width <= at.x + 0.5
                                              || at.y + at.height <= other.y + 0.5 || other.y + other.height <= at.y + 0.5);
                        if (!fits || !alone)
                            search_test::fail(__FILE__, __LINE__, language + " " + page + ": " + row->title()->text());
                        ++search_test::checks;
                        places.push_back(at);
                    }
                    CHECK_FALSE(row->title()->isElided());
                }
                for (NavItemView* item : shown.all<NavItemView>())
                    CHECK_FALSE(static_cast<Label*>(item->children().front().get())->isElided());
            }
        }
    }
    search_core::use_language("en_US");
}

} // namespace

int main(int argc, char** argv)
{
    std::string folder = (fs::temp_directory_path() / "preferences-test-XXXXXX").string();
    if (!::mkdtemp(folder.data()))
        return 1;
    ::setenv("HOME", folder.c_str(), 1);
    Application app(argc, argv, Application::Platform::Headless);
    search_core::use_language("en_US");
    TestInput::setVerifiesLayout(true);
    int number = 0;
    for (const auto test : {test_history, test_scroll_is_kept, test_controls_save, test_sliders_save_once, test_theme_choice_repaints, test_picture_choices, test_position,
        test_preview_rests, test_preview_is_continuous, test_ignored_lists,
                            test_limits_and_keys, test_recording_a_shortcut, test_filter, test_room_for_the_texts}) {
        // Each one starts from the defaults.
        const std::string root = folder + "/" + std::to_string(++number);
        for (const auto& [name, part] : {std::pair{"XDG_CONFIG_HOME", "/config"}, {"XDG_DATA_HOME", "/data"},
                                         {"XDG_CACHE_HOME", "/cache"}, {"XDG_RUNTIME_DIR", "/run"}}) {
            fs::create_directories(root + part);
            fs::permissions(root + part, fs::perms::owner_all);
            ::setenv(name, (root + part).c_str(), 1);
        }
        test();
    }
    CHECK_EQ(TestInput::layoutMismatches(), 0);
    std::error_code error;
    fs::remove_all(folder, error);
    return search_test::report("settings");
}
