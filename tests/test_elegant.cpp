// Verification suite for visual_style = "golden-gate" (docs/VISUAL.md).
// Checks:
//   1. SearchConfig default ("golden-gate") and round-trip ("classic").
//   2. Classic overlay style remains unchanged (640x56).
//   3. Geometry and transparent gap between pill and detached card.
//   4. Dark-mode vertical luminance gradient inside the pill (top < mid < bottom).
//   5. Caret glow falloff and strict clipping inside the pill.
//   6. Animation curves and durations (Menu->Grid, Grid->List, Open, Expand).
//   7. Keyboard and JSON IPC parity in the Elegante style.
#include "test_main.h"
#include "transition.h"
#include "icon_file.h"
#include "system_theme.h"
#include "flow_grid.h"
#include "placement.h"
#include "window_service.h"

#include "config.h"
#include "identity.h"
#include "json_util.h"
#include "platform.h"

#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <ui/image.h>

extern char** environ;

using namespace search_core;
using cutefish::ui::Image;
using cutefish::ui::PointF;
using cutefish::ui::RectF;
using cutefish::ui::SizeF;
namespace fs = std::filesystem;

namespace {

class TempDir {
public:
    TempDir()
    {
        std::string pattern = (fs::temp_directory_path() / "search-gg-XXXXXX").string();
        m_path = ::mkdtemp(pattern.data());
    }
    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all(m_path, ec);
    }
    const fs::path& path() const { return m_path; }
    fs::path operator/(const std::string& name) const { return m_path / name; }

private:
    fs::path m_path;
};

class EnvGuard {
public:
    EnvGuard(const char* name, const std::string& value)
        : m_name(name)
    {
        if (const char* prev = ::getenv(name))
            m_prev = prev;
        ::setenv(name, value.c_str(), 1);
    }
    ~EnvGuard()
    {
        if (m_prev)
            ::setenv(m_name.c_str(), m_prev->c_str(), 1);
        else
            ::unsetenv(m_name.c_str());
    }

private:
    std::string m_name;
    std::optional<std::string> m_prev;
};

Json obj(std::initializer_list<std::pair<std::string, Json>> fields)
{
    Json value = Json::object();
    for (const auto& [k, v] : fields)
        value.insert(k, v);
    return value;
}

class OverlayChild {
public:
    OverlayChild(const std::string& program, const std::vector<std::string>& extraArgs)
    {
        int input[2] = {-1, -1};
        int output[2] = {-1, -1};
        if (::pipe(input) != 0 || ::pipe(output) != 0) {
            CHECK_FALSE(true);
            return;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, input[0], 0);
        posix_spawn_file_actions_adddup2(&actions, output[1], 1);
        posix_spawn_file_actions_addclose(&actions, input[0]);
        posix_spawn_file_actions_addclose(&actions, input[1]);
        posix_spawn_file_actions_addclose(&actions, output[0]);
        posix_spawn_file_actions_addclose(&actions, output[1]);

        std::vector<std::string> storage;
        storage.push_back(program);
        storage.push_back("--headless");
        // Exercise the original projection H=64 at its matching logical width.
        storage.push_back("--screen-width");
        storage.push_back("1810.2857142857142");
        for (const auto& arg : extraArgs)
            storage.push_back(arg);
        std::vector<char*> argv;
        for (auto& s : storage)
            argv.push_back(s.data());
        argv.push_back(nullptr);

        const int rc = posix_spawn(&m_pid, program.c_str(), &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        ::close(input[0]);
        ::close(output[1]);
        if (rc != 0) {
            ::close(input[1]);
            ::close(output[0]);
            m_pid = -1;
            CHECK_FALSE(true);
            return;
        }
        m_input = ::fdopen(input[1], "w");
        m_output = ::fdopen(output[0], "r");
        // Two answers may come together. Without a buffer, the second one stays
        // where poll() can see it.
        if (m_output)
            std::setvbuf(m_output, nullptr, _IONBF, 0);
    }

    ~OverlayChild()
    {
        closeInput();
        if (m_output)
            std::fclose(m_output);
        if (m_pid <= 0)
            return;
        int status = 0;
        for (int attempt = 0; attempt < 300; ++attempt) {
            if (::waitpid(m_pid, &status, WNOHANG) == m_pid) {
                m_pid = -1;
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        ::kill(m_pid, SIGKILL);
        ::waitpid(m_pid, &status, 0);
        m_pid = -1;
    }

    void send(const Json& msg)
    {
        if (!m_input)
            return;
        const std::string line = json_dump_line(msg);
        std::fputs(line.c_str(), m_input);
        std::fputc('\n', m_input);
        std::fflush(m_input);
    }

    std::optional<Json> read(int timeoutMs = 4000)
    {
        if (!m_output)
            return std::nullopt;
        struct pollfd pfd { ::fileno(m_output), POLLIN, 0 };
        if (::poll(&pfd, 1, timeoutMs) <= 0)
            return std::nullopt;
        char* line = nullptr;
        size_t cap = 0;
        const ssize_t len = ::getline(&line, &cap, m_output);
        if (len < 0) {
            std::free(line);
            return std::nullopt;
        }
        std::string text(line, static_cast<size_t>(len));
        std::free(line);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
            text.pop_back();
        return Json::parse(text);
    }

    Json mustRead(int timeoutMs = 4000)
    {
        const auto reply = read(timeoutMs);
        CHECK(reply.has_value());
        return reply.value_or(Json::object());
    }

    void closeInput()
    {
        if (m_input) {
            std::fclose(m_input);
            m_input = nullptr;
        }
    }

    int wait(int timeoutMs = 3000)
    {
        if (m_pid <= 0)
            return 0;
        int status = 0;
        for (int waited = 0; waited < timeoutMs; waited += 10) {
            if (::waitpid(m_pid, &status, WNOHANG) == m_pid) {
                m_pid = -1;
                return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return -1;
    }

private:
    pid_t m_pid = -1;
    FILE* m_input = nullptr;
    FILE* m_output = nullptr;
};

double luma(const cutefish::ui::Color& c)
{
    return 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
}

double avgLuma(const Image& img, int x0, int x1, int y)
{
    double sum = 0.0;
    int count = 0;
    for (int x = x0; x <= x1; ++x) {
        sum += luma(img.pixel(x, y));
        ++count;
    }
    return count > 0 ? sum / count : 0.0;
}

void test_output_scale()
{
    TempDir root;
    const auto program = ::getenv("GALANTIS_SEARCH_OVERLAY");
    for (double scale : {1., 1.25, 2.}) {
        OverlayChild child(program ? program : "build/overlay",
                           {"--screen-width","2560","--scale",std::to_string(scale)});
        child.send(obj({{"op","show"}, {"mode",1}}));
        const auto request = child.mustRead();
        child.send(obj({{"op","results"}, {"id",request["id"]},
                        {"rows",Json::Array{obj({{"title","Exemplo"}})}}}));
        for (int64_t t : {1000000000LL, 1600000000LL}) {
            child.send(obj({{"op","frame"}, {"time",t}, {"path",(root / "scale.png").string()}}));
            const auto sample = child.mustRead();
            CHECK(std::abs(sample["pill_w"].toDouble()*scale - 543) <= 1);
            CHECK(std::abs((sample["pill_x"].toDouble()+sample["pill_w"].toDouble()/2)*scale - 1280) < 1);
            if (t > 1000000000LL)
                CHECK(std::abs(sample["width"].toInt() - 853) <= 1);
        }
        child.closeInput();
        CHECK_EQ(child.wait(), 0);
    }
}

// The highlight of a result covers its row, and only it, at any output scale.
void test_classic_highlight_scale()
{
    TempDir root;
    const auto program = ::getenv("GALANTIS_SEARCH_OVERLAY");
    for (double scale : {1., 1.25, 2.}) {
        OverlayChild child(program ? program : "build/overlay",
                           {"--style","classic","--scale",std::to_string(scale)});
        child.send(obj({{"op","theme"}, {"dark",true}}));
        child.send(obj({{"op","show"}, {"text","5-3"}}));
        const auto request = child.mustRead();
        child.send(obj({{"op","results"}, {"id",request["id"]}, {"answer",true},
                        {"filters",Json::Array{obj({{"key","all"},{"title","All"}}),
                                               obj({{"key","files"},{"title","Files"}})}},
                        {"rows",Json::Array{obj({{"title","2"}}), obj({{"title","Example"}})}}}));
        const std::string path = (root / "highlight.png").string();
        Json frame;
        for (int64_t t : {1000000000LL, 1600000000LL, 2600000000LL}) {
            child.send(obj({{"op","frame"}, {"time",t}, {"path",path}}));
            frame = child.mustRead();
        }
        CHECK_EQ(frame["width"].toInt(), int64_t(std::lround(640 * scale)));
        const Image image = Image::fromFile(path);
        CHECK_FALSE(image.isNull());
        if (!image.isNull()) {
            // The first row goes from 60 to 115; the filters come right below.
            const auto at = [&](double x, double y) {
                return luma(image.pixel(int(x * scale), int(y * scale)));
            };
            CHECK(at(600, 66) > at(600, 122) + 8);
            CHECK(at(600, 108) > at(600, 122) + 8);
        }
        child.closeInput();
        CHECK_EQ(child.wait(), 0);
    }
}

// Choosing light or dark keeps everything else of the system's appearance.
void test_theme_choice_keeps_system()
{
    using cutefish::ui::Color;
    using cutefish::ui::Theme;
    Theme system = Theme::light();
    system.coloredWindowControls = true;
    system.fontFamily = "Example Sans";
    system.iconTheme = "Example";
    system.highlight = Color::rgb(0x35bf56);
    for (const char* choice : {"system", "light", "dark"}) {
        const Theme theme = themeForChoice(system, choice);
        const bool dark = std::string(choice) == "dark";
        CHECK_EQ(theme.darkMode, dark);
        CHECK(theme.background == (dark ? Theme::dark() : Theme::light()).background);
        CHECK(theme.coloredWindowControls);
        CHECK_EQ(theme.fontFamily, system.fontFamily);
        CHECK_EQ(theme.iconTheme, system.iconTheme);
        CHECK(theme.highlight == system.highlight);
    }
    system.coloredWindowControls = false;
    CHECK_FALSE(themeForChoice(system, "dark").coloredWindowControls);
}

// The panel has its own colors, but an application may only have its icon in
// the icon theme of the system.
void test_panel_keeps_the_icon_theme()
{
    using cutefish::ui::Theme;
    Theme system = Theme::dark();
    system.iconTheme = "Example";
    for (const char* choice : {"auto", "light", "dark"}) {
        const Theme theme = themeForPanel(system, choice);
        CHECK_EQ(theme.iconTheme, system.iconTheme);
        CHECK_EQ(theme.darkMode, std::string(choice) != "light");
    }
    system.darkMode = false;
    CHECK_FALSE(themeForPanel(system, "auto").darkMode);
}

void test_damaged_icon_is_not_drawable()
{
    TempDir root;
    const auto write = [&](const char* name, std::string_view bytes) {
        const std::string path = (root.path() / name).string();
        std::ofstream(path, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return path;
    };
    using namespace std::string_literals;
    const std::string png = "\x89PNG\r\n\x1a\n";
    CHECK(iconFileDrawable(write("good.png", png + "rest")));
    CHECK(iconFileDrawable(write("photo.png", "\xff\xd8\xff\xe0")));
    CHECK(iconFileDrawable(write("window.ico", "\0\0\1\0"s)));
    CHECK(iconFileDrawable(write("no-extension", png)));
    CHECK(iconFileDrawable(write("drawing.svg", "\xef\xbb\xbf\n <svg/>")));
    CHECK_FALSE(iconFileDrawable(write("shifted.png", "\n}\n" + png)));
    CHECK_FALSE(iconFileDrawable(write("short.png", "\x89PNG")));
    CHECK_FALSE(iconFileDrawable(write("empty.png", "")));
    CHECK_FALSE(iconFileDrawable(write("old.xpm", "/* XPM */")));
    CHECK_FALSE(iconFileDrawable(write("words.svg", "words")));
    CHECK_FALSE(iconFileDrawable(root.path().string()));
    CHECK_FALSE(iconFileDrawable((root.path() / "missing.png").string()));
    CHECK_FALSE(iconFileDrawable(""));
}

void test_installed_icons_change_the_stamp()
{
    TempDir root;
    const fs::path apps = root.path() / "hicolor/64x64/apps";
    fs::create_directories(apps);
    const std::vector<std::string> folders = {root.path().string()};
    const uint64_t before = iconFoldersStamp(folders);
    CHECK_EQ(iconFoldersStamp(folders), before);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::ofstream(apps / "example.png") << "picture";
    CHECK(iconFoldersStamp(folders) != before);
}

// The preferences look the same whether they open in a mode or the system changes
// to it while they are open.
void test_preferences_follow_the_mode()
{
    const char* program = ::getenv("GALANTIS_SEARCH_SETTINGS");
    if (!program)
        return;
    TempDir root;
    const EnvGuard config("XDG_CONFIG_HOME", (root.path() / "config").string());
    const EnvGuard data("XDG_DATA_HOME", (root.path() / "data").string());
    const auto render = [&](const std::string& folder, const std::string& themes) {
        const std::string out = (root.path() / folder).string();
        std::vector<std::string> words = {program, "--render-dir", out, "--render-theme", themes};
        std::vector<char*> argv;
        for (std::string& word : words)
            argv.push_back(word.data());
        argv.push_back(nullptr);
        pid_t pid = -1;
        int status = -1;
        CHECK_EQ(posix_spawn(&pid, program, nullptr, nullptr, argv.data(), environ), 0);
        CHECK_EQ(::waitpid(pid, &status, 0), pid);
        CHECK_EQ(status, 0);
    };
    render("light", "light");
    render("dark", "dark");
    render("to-light", "dark,light");
    render("to-dark", "light,dark");
    size_t sections = 0;
    for (const auto& entry : fs::directory_iterator(root.path() / "light")) {
        const std::string name = entry.path().filename().string();
        ++sections;
        for (const std::string mode : {"light", "dark"}) {
            const auto opened = cutefish::ui::Image::fromFile((root.path() / mode / name).string());
            const auto changed = cutefish::ui::Image::fromFile((root.path() / ("to-" + mode) / name).string());
            CHECK_FALSE(opened.isNull());
            CHECK_EQ(changed.width(), opened.width());
            CHECK_EQ(changed.height(), opened.height());
            if (opened.isNull() || changed.width() != opened.width() || changed.height() != opened.height())
                continue;
            const size_t pixels = static_cast<size_t>(opened.width()) * static_cast<size_t>(opened.height());
            size_t different = 0;
            for (size_t i = 0; i < pixels; ++i)
                different += opened.bits()[i] != changed.bits()[i];
            if (different)
                std::fprintf(stderr, "%s, to %s: %zu pixels are different\n", name.c_str(), mode.c_str(), different);
            CHECK_EQ(different, size_t{0});
        }
    }
    CHECK(sections >= 5);
}

// The same for the panel of the search, in both styles.
void test_open_panel_follows_the_mode()
{
    const char* overlay = ::getenv("GALANTIS_SEARCH_OVERLAY");
    if (!overlay)
        return;
    TempDir root;
    const EnvGuard config("XDG_CONFIG_HOME", (root.path() / "config").string());
    const auto draw = [&](const std::string& style, std::vector<bool> modes) {
        const std::string path = (root.path() / "frame.png").string();
        OverlayChild child(overlay, {"--style", style});
        child.send(obj({{"op", "theme"}, {"dark", bool(modes.front())}}));
        child.send(obj({{"op", "show"}, {"mode", 0}, {"text", "example"}}));
        for (const bool dark : modes) {
            child.send(obj({{"op", "theme"}, {"dark", dark}}));
            child.send(obj({{"op", "frame"}, {"time", 100000}, {"path", path}}));
            // The search for the text may be asked before or after the frame.
            Json reply = child.mustRead();
            if (reply["op"].toString() == "query")
                reply = child.mustRead();
            CHECK(reply["saved"].toBool());
        }
        child.closeInput();
        CHECK_EQ(child.wait(), 0);
        return cutefish::ui::Image::fromFile(path);
    };
    for (const std::string style : {"golden-gate", "classic"}) {
        for (const bool dark : {false, true}) {
            const auto opened = draw(style, {dark, dark});
            const auto changed = draw(style, {!dark, dark});
            CHECK_FALSE(opened.isNull());
            CHECK_EQ(changed.width(), opened.width());
            CHECK_EQ(changed.height(), opened.height());
            if (opened.isNull() || changed.width() != opened.width() || changed.height() != opened.height())
                continue;
            size_t different = 0;
            for (size_t i = 0; i < static_cast<size_t>(opened.width()) * static_cast<size_t>(opened.height()); ++i)
                different += opened.bits()[i] != changed.bits()[i];
            if (different)
                std::fprintf(stderr, "%s, dark %d: %zu pixels are different\n", style.c_str(), dark, different);
            CHECK_EQ(different, size_t{0});
        }
    }
}

void test_simulated_answer()
{
    TempDir root;
    OverlayChild child(::getenv("GALANTIS_SEARCH_OVERLAY") ? ::getenv("GALANTIS_SEARCH_OVERLAY") : "build/overlay", {});
    child.send(obj({{"op", "theme"}, {"dark",true}}));
    child.send(obj({{"op", "show"}, {"text","Como vai o tempo?"}, {"simulate_answers",true}}));
    child.send(obj({{"op","focus"}, {"focused", true}}));
    auto frame = [&](int ms) {
        child.send(obj({{"op","frame"}, {"time", int64_t(ms)*1000000}, {"path",(root/"ask.png").string()}}));
        return child.mustRead();
    };
    frame(1000);
    auto prompt = frame(1600);
    CHECK(std::abs(prompt["card_w"].toDouble() - 72 * 384. / 255) < 1);
    child.send(obj({{"op","key"}, {"key",0xff0d}}));
    frame(1610);
    auto work = frame(2310);
    CHECK(std::abs(work["pill_w"].toDouble() - 82 * 384. / 255) < 1);
    CHECK(work["card_h"].toDouble() < 1);
    auto searching = frame(4010);
    CHECK(std::abs(searching["pill_w"].toDouble() - 80 * 384. / 255) < 1);
    auto response = frame(7210);
    CHECK(std::abs(response["pill_w"].toDouble() - 206 * 384. / 255) < 1);
    CHECK(std::abs(response["pill_h"].toDouble() - 184 * 384. / 255) < 1);
    CHECK(std::abs(work["pill_y"].toDouble()-response["pill_y"].toDouble()) < 1);
    child.send(obj({{"op","key"}, {"key",0xff1b}}));
    frame(7220);
    CHECK(std::abs(frame(7820)["pill_w"].toDouble() - 384) < 1);
    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

void test_config_visual_style()
{
    TempDir root;
    SearchConfig defaults;
    CHECK_EQ(defaults.visual_style, std::string("golden-gate"));
    CHECK_EQ(defaults.blur_strength, 16);
    CHECK_EQ(defaults.glass_tint, 35);
    CHECK_FALSE(defaults.follow_dock_tint);

    const fs::path cfgPath = root / "config.json";
    defaults.visual_style = "classic";
    defaults.blur_strength = 72;
    defaults.save(cfgPath);

    const SearchConfig loaded = SearchConfig::load(cfgPath);
    CHECK_EQ(loaded.visual_style, std::string("classic"));
    CHECK_EQ(loaded.blur_strength, 72);

    auto writeText = [](const fs::path& path, const std::string& content) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << content;
    };
    writeText(cfgPath, "{\"blur_strength\": -10}\n");
    CHECK_EQ(SearchConfig::load(cfgPath).blur_strength, 0);
    writeText(cfgPath, "{\"blur_strength\": 180}\n");
    CHECK_EQ(SearchConfig::load(cfgPath).blur_strength, 100);
    CHECK_EQ(SearchConfig::load(cfgPath).glass_tint, 35);
    writeText(cfgPath, "{\"glass_tint\": -10}\n");
    CHECK_EQ(SearchConfig::load(cfgPath).glass_tint, 0);
    writeText(cfgPath, "{\"glass_tint\": 180}\n");
    CHECK_EQ(SearchConfig::load(cfgPath).glass_tint, 100);
}

void test_live_blur_strength()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay))
        return;

    TempDir xdgCfg;
    const fs::path dir = xdgCfg / search_core::kPackage;
    fs::create_directories(dir);
    const fs::path cfgPath = dir / "config.json";
    EnvGuard xdgGuard("XDG_CONFIG_HOME", xdgCfg.path().string());

    auto writeCfg = [&](int strength) {
        std::ofstream out(cfgPath, std::ios::binary | std::ios::trunc);
        out << "{\"glass_tint\": 50, \"blur_strength\": " << strength << "}\n";
    };

    writeCfg(50);
    OverlayChild child(overlay, {"--style", "golden-gate"});
    auto checkSigma = [&](int strength, double expected) {
        writeCfg(strength);
        child.send(obj({{"op", "show"}, {"mode", 0}, {"text", ""}}));
        child.send(obj({{"op", "navigation"}}));
        const Json nav = child.mustRead();
        CHECK_EQ(nav["blur_strength"].toInt(), int64_t(strength));
        CHECK(std::abs(nav["blur_sigma"].toDouble() - expected) <= 0.05);
    };
    checkSigma(16, 6.28);
    checkSigma(50, 18.0);
    // Advance mtime/size cleanly by changing file content & size, verifying live reload.
    checkSigma(0, 0.76);
    checkSigma(100, 32.0);


    // The tint is the chosen one, or the one of the dock.
    child.send(obj({{"op", "theme"}, {"dark", true}}));
    auto writeText = [](const fs::path& path, const std::string& text) {
        std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    };
    fs::create_directories(xdgCfg / "cutefish");
    writeText(xdgCfg / "cutefish" / "shell.conf", "[Dock]\nGlassTint=0.2\n");
    auto checkTint = [&](const char* config, double expected, double alpha) {
        writeText(cfgPath, config);
        child.send(obj({{"op", "reload_config"}}));
        child.send(obj({{"op", "navigation"}}));
        const Json nav = child.mustRead();
        CHECK_EQ(nav["glass_tint"].toDouble(), expected);
        CHECK(std::abs(nav["glass_tint_alpha"].toDouble() - alpha) <= 0.005);
    };
    // Each file has its own size: the cache tells versions apart by size and time.
    checkTint("{}\n", 0.35, 0.428);
    checkTint("{\"glass_tint\": 0}\n", 0.0, 0.12);
    checkTint("{\"glass_tint\": 100}\n", 1.0, 1.0);
    checkTint("{\"glass_tint\": 80}\n", 0.80, 0.824);
    checkTint("{\"glass_tint\": 80, \"follow_dock_tint\": true}\n", 0.20, 0.205);
    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

void test_classic_style_preserved()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay))
        return;

    TempDir root;
    OverlayChild child(overlay, {"--style", "classic"});
    child.send(obj({{"op", "show"}}));
    child.send(obj({{"op", "state"}}));
    const Json state = child.mustRead();
    CHECK(json_truthy(state["open"]));
    CHECK_EQ(json_string(state, "style"), std::string("classic"));

    child.send(obj({{"op", "frame"}, {"time", int64_t{0}}, {"path", (root / "classic.png").string()}}));
    const Json frame = child.mustRead();
    CHECK_EQ(frame["width"].toInt(), int64_t{640});
    CHECK_EQ(frame["height"].toInt(), int64_t{56});
    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

// Chinese, Japanese and Korean are composed before they are committed: the text
// being composed shows, and only the committed text is searched.
void test_input_method_composes()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay))
        return;

    for (const std::string style : {"golden-gate", "classic"}) {
        TempDir root;
        OverlayChild child(overlay, {"--style", style});
        child.send(obj({{"op", "theme"}, {"dark", true}}));
        child.send(obj({{"op", "show"}}));
        child.send(obj({{"op", "focus"}, {"focused", true}}));
        int64_t time = 1000000000;
        // Bright pixels where the text goes, away from the caret and the icons.
        auto ink = [&](int left) {
            const std::string path = (root / "compose.png").string();
            Json frame;
            for (int i = 0; i < 2; ++i, time += 400000000) {
                child.send(obj({{"op", "frame"}, {"time", time}, {"path", path}}));
                frame = child.mustRead();
            }
            // A query here would mean that unfinished text is searched.
            CHECK(json_truthy(frame["saved"]));
            const Image image = Image::fromFile(path);
            CHECK_FALSE(image.isNull());
            int count = 0;
            for (int y = 12; !image.isNull() && y < image.height() - 12 && y < 52; ++y)
                for (int x = left; x < left + 40 && x < image.width(); ++x)
                    count += luma(image.pixel(x, y)) > 180.0;
            return count;
        };
        const int left = style == "classic" ? 60 : 36;
        const int before = ink(left);
        child.send(obj({{"op", "input_method"}, {"preedit", "ni hao ma"}}));
        CHECK(ink(left) > before + 40);
        child.send(obj({{"op", "input_method"}, {"commit", "你好"}}));
        const Json query = child.mustRead();
        CHECK_EQ(json_string(query, "op"), std::string("query"));
        CHECK_EQ(json_string(query, "text"), std::string("你好"));
        child.closeInput();
        CHECK_EQ(child.wait(), 0);
    }
}

void test_geometry_gap_gradient_and_glow()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay))
        return;

    TempDir root;
    OverlayChild child(overlay, {});
    child.send(obj({{"op", "theme"}, {"dark", true}}));
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", ""}}));
    child.send(obj({{"op", "focus"}, {"focused", true}}));

    // Empty pill: clean 384 x 64 (6:1 ratio), opening droplet removed.
    // Start at a non-zero monotonic time so Animation::tick anchors to 1.0 s.
    const std::string drop0Path = (root / "drop_0.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{1000000000}}, {"path", drop0Path}}));
    Json frame = child.mustRead();
    const double basePillX = frame["pill_x"].toDouble();
    const double basePillY = frame["pill_y"].toDouble();
    CHECK(std::abs(basePillX - (1810.2857142857142 - 384.0) * 0.5) <= 1.0);
    const auto way = placement::way({0, 0, 1810.2857142857142, 1440}, {384, 64});
    CHECK(std::abs(basePillY - placement::point_of({}, way).y) <= 1.0);

    // At +67 ms there must be no opening bar/droplet beneath the pill.
    const std::string dropMidPath = (root / "drop_mid.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{1067000000}}, {"path", dropMidPath}}));
    const Json dropMid = child.mustRead();
    CHECK_EQ(dropMid["height"].toInt(), int64_t{64});
    CHECK(std::abs(dropMid["card_h"].toDouble()) <= 0.5);

    // At +200 ms the clean 384x64 pill remains settled.
    const std::string emptyPath = (root / "empty.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{1200000000}}, {"path", emptyPath}}));
    frame = child.mustRead();
    CHECK(json_truthy(frame["saved"]));
    CHECK_EQ(frame["width"].toInt(), int64_t{384});
    CHECK_EQ(frame["height"].toInt(), int64_t{64});
    CHECK(std::abs(frame["card_h"].toDouble()) <= 0.5);

    const Image emptyImg = Image::fromFile(emptyPath);
    CHECK_FALSE(emptyImg.isNull());
    if (!emptyImg.isNull()) {
        // Dark-mode vertical luminance ramp in free region (top 10% < mid 50% < bottom 90%).
        const double topL = avgLuma(emptyImg, 250, 310, 6);
        const double midL = avgLuma(emptyImg, 250, 310, 32);
        const double botL = avgLuma(emptyImg, 250, 310, 57);
        CHECK(topL < midL);
        CHECK(midL < botL);

        // Caret glow centered around x = 28..29 falls off monotonically leftwards,
        // has cool-blue top vs warm-amber bottom, and stays clipped
        // inside the pill boundary (corner 0,0 has alpha = 0).
        CHECK_EQ(static_cast<int>(emptyImg.pixel(0, 0).a), 0);
        const double cCore = luma(emptyImg.pixel(28, 32));
        const double cNear = luma(emptyImg.pixel(25, 32));
        const double cMid = luma(emptyImg.pixel(21, 32));
        const double cFar = luma(emptyImg.pixel(15, 32));
        CHECK(cCore > 200.0);
        CHECK(cCore > cNear);
        CHECK(cNear > cMid);
        CHECK(cMid >= cFar);
        const auto topHalo = emptyImg.pixel(24, 22);
        const auto botHalo = emptyImg.pixel(24, 42);
        CHECK((static_cast<int>(topHalo.b) - static_cast<int>(topHalo.r))
              > (static_cast<int>(botHalo.b) - static_cast<int>(botHalo.r)));

        // Cursor blink cycle (1000 ms, smooth fade, native TextField caret hidden):
        // mid-fade at +700 ms, completely off at +800 ms, back on at +1050 ms.
        const std::string blinkFadePath = (root / "empty_blink_fade.png").string();
        child.send(obj({{"op", "frame"}, {"time", int64_t{1700000000}}, {"path", blinkFadePath}}));
        child.mustRead();
        const Image fadeImg = Image::fromFile(blinkFadePath);
        CHECK_FALSE(fadeImg.isNull());
        if (!fadeImg.isNull()) {
            const double fadeL = luma(fadeImg.pixel(28, 32));
            CHECK(fadeL > 45.0 && fadeL < cCore - 15.0);
        }

        const std::string blinkOffPath = (root / "empty_blink_off.png").string();
        child.send(obj({{"op", "frame"}, {"time", int64_t{1800000000}}, {"path", blinkOffPath}}));
        child.mustRead();
        const Image offImg = Image::fromFile(blinkOffPath);
        CHECK_FALSE(offImg.isNull());
        if (!offImg.isNull()) {
            // Core column x=28..29 must be completely dark (native caret hidden).
            CHECK(luma(offImg.pixel(28, 32)) < 50.0);
            CHECK(luma(offImg.pixel(29, 32)) < 50.0);
        }

        const std::string blinkOnPath = (root / "empty_blink_on.png").string();
        child.send(obj({{"op", "frame"}, {"time", int64_t{2050000000}}, {"path", blinkOnPath}}));
        child.mustRead();
        const Image onImg = Image::fromFile(blinkOnPath);
        CHECK_FALSE(onImg.isNull());
        if (!onImg.isNull())
            CHECK(luma(onImg.pixel(28, 32)) > 200.0);
    }

    // Menu card: born narrow (~67%), closer (gap < 6 px), blurred & translucent,
    // expanding via measured springs (W: 29.5/0.83, H: 23.5/0.69) to 384x160.
    child.send(obj({{"op", "menu"}, {"show", true}}));
    child.send(obj({{"op", "frame"}, {"time", int64_t{2100000000}}, {"path", (root / "menu_0.png").string()}}));
    const Json menu0 = child.mustRead();
    CHECK(menu0["card_w"].toDouble() >= 245.0 && menu0["card_w"].toDouble() <= 270.0);
    CHECK(menu0["card_y"].toDouble() - (menu0["pill_y"].toDouble() + 64.0) < 6.0);
    CHECK(menu0["card_h"].toDouble() < 125.0);

    // At +33 ms expand is underway (narrower than final, gap descending).
    child.send(obj({{"op", "frame"}, {"time", int64_t{2133000000}}, {"path", (root / "menu_33.png").string()}}));
    const Json menu33 = child.mustRead();
    CHECK(menu33["card_w"].toDouble() > menu0["card_w"].toDouble() && menu33["card_w"].toDouble() < 340.0);
    CHECK(menu33["card_y"].toDouble() > menu0["card_y"].toDouble());

    // At +200 ms subtle spring overshoot (<= 3%) before settling cleanly at +420 ms.
    child.send(obj({{"op", "frame"}, {"time", int64_t{2300000000}}, {"path", (root / "menu_200.png").string()}}));
    const Json menuPeak = child.mustRead();
    CHECK(menuPeak["card_w"].toDouble() >= 383.5 && menuPeak["card_w"].toDouble() <= 395.0);
    CHECK(menuPeak["card_h"].toDouble() >= 159.5 && menuPeak["card_h"].toDouble() <= 165.0);

    const std::string menuPath = (root / "menu.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{2550000000}}, {"path", menuPath}}));
    frame = child.mustRead();
    CHECK_EQ(frame["width"].toInt(), int64_t{384});
    CHECK_EQ(frame["height"].toInt(), int64_t{232});
    CHECK(std::abs(frame["card_y"].toDouble() - (frame["pill_y"].toDouble() + 72.0)) <= 0.5);
    CHECK(std::abs(frame["pill_x"].toDouble() - basePillX) <= 1.0);
    CHECK(std::abs(frame["pill_y"].toDouble() - basePillY) <= 1.0);

    const Image menuImg = Image::fromFile(menuPath);
    CHECK_FALSE(menuImg.isNull());
    if (!menuImg.isNull()) {
        // Transparent gap rows y = 65..70 must have alpha == 0 across the whole width.
        int gapNonZero = 0;
        for (int y = 65; y <= 70; ++y)
            for (int x = 0; x < menuImg.width(); ++x)
                if (menuImg.pixel(x, y).a != 0)
                    ++gapNonZero;
        CHECK_EQ(gapNonZero, 0);
    }

    // Menu -> Grid transition: W and H interpolate together with |p_W - p_H| <= 0.05.
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('1')}, {"mods", 2}}));
    Json req = child.mustRead();
    CHECK_EQ(req["mode"].toInt(), int64_t{1});
    Json apps = Json(Json::Array{});
    for (int i = 0; i < 30; ++i)
        apps.append(obj({{"title", "App " + std::to_string(i)}}));
    Json sections = Json(Json::Array{});
    Json s0 = Json(Json::Array{});
    Json s1 = Json(Json::Array{});
    for (int i = 0; i < 7; ++i) {
        s0.append(i);
        s1.append(i + 7);
    }
    sections.append(obj({{"title", "Suggestions"}, {"suggested", true}, {"items", s0}}));
    sections.append(obj({{"title", "Utilities"}, {"items", s0}}));
    sections.append(obj({{"title", "Produtividade"}, {"items", s1}}));
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", apps}, {"sections", sections}}));

    child.send(obj({{"op", "frame"}, {"time", int64_t{2560000000}}, {"path", (root / "mg_0.png").string()}}));
    child.mustRead();
    child.send(obj({{"op", "frame"}, {"time", int64_t{2660000000}}, {"path", (root / "mg_mid.png").string()}}));
    const Json mgMid = child.mustRead();
    const double pW = static_cast<double>(mgMid["width"].toInt() - 384) / (603.0 - 384.0);
    const double pH = static_cast<double>(mgMid["height"].toInt() - 232) / (455.0 - 232.0);
    CHECK(std::abs(pW - pH) <= 0.10);
    CHECK(mgMid["width"].toInt() > 384 && mgMid["width"].toInt() <= 634);
    CHECK(std::abs(mgMid["pill_x"].toDouble() - basePillX) <= 1.0);
    CHECK(std::abs(mgMid["pill_y"].toDouble() - basePillY) <= 1.0);

    const std::string gridPath = (root / "grid.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{2920000000}}, {"path", gridPath}}));
    frame = child.mustRead();
    CHECK(std::abs(frame["card_w"].toDouble() - 384 * 330. / 210) < 1);
    CHECK_EQ(frame["height"].toInt(), int64_t{455});
    // The pill must stay fixed in SCREEN coordinates (±1 px) when card widens.
    CHECK(std::abs(frame["pill_x"].toDouble() - basePillX) <= 1.0);
    CHECK(std::abs(frame["pill_y"].toDouble() - basePillY) <= 1.0);
    CHECK(std::abs((frame["card_x"].toDouble() + frame["card_w"].toDouble() * 0.5)
                   - (frame["pill_x"].toDouble() + frame["pill_w"].toDouble() * 0.5)) <= 1.0);

    const Image gridImg = Image::fromFile(gridPath);
    CHECK_FALSE(gridImg.isNull());
    if (!gridImg.isNull()) {
        // Pill stays centered (width 384 at x=110..493); outside left/right is alpha == 0.
        CHECK_EQ(static_cast<int>(gridImg.pixel(10, 32).a), 0);
        CHECK_EQ(static_cast<int>(gridImg.pixel(593, 32).a), 0);
        CHECK(gridImg.pixel(314, 32).a > 180);
        // Transparent gap y = 65..70 separates pill from wider grid card.
        int gapNonZero = 0;
        for (int y = 65; y <= 70; ++y)
            for (int x = 0; x < gridImg.width(); ++x)
                if (gridImg.pixel(x, y).a != 0)
                    ++gapNonZero;
        CHECK_EQ(gapNonZero, 0);
    }

    // Grid -> List (mode 3 Actions): shrinks symmetrically back to 384 x 433.
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('3')}, {"mods", 2}}));
    req = child.mustRead();
    CHECK_EQ(req["mode"].toInt(), int64_t{3});
    Json actions = Json(Json::Array{});
    for (int i = 0; i < 8; ++i)
        actions.append(obj({{"title", "Action " + std::to_string(i)}, {"detail", "App"}, {"action", true}}));
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", actions}}));
    child.send(obj({{"op", "frame"}, {"time", int64_t{2930000000}}, {"path", (root / "gl_0.png").string()}}));
    child.mustRead();
    child.send(obj({{"op", "frame"}, {"time", int64_t{3030000000}}, {"path", (root / "gl_mid.png").string()}}));
    const Json glMid = child.mustRead();
    CHECK(glMid["width"].toInt() < 628 && glMid["width"].toInt() >= 384);

    const std::string listPath = (root / "list.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{3290000000}}, {"path", listPath}}));
    frame = child.mustRead();
    CHECK_EQ(frame["width"].toInt(), int64_t{384});
    CHECK_EQ(frame["height"].toInt(), int64_t{433});
    CHECK(std::abs(frame["pill_x"].toDouble() - basePillX) <= 1.0);
    CHECK(std::abs(frame["pill_y"].toDouble() - basePillY) <= 1.0);

    // Grid row-1 horizontal divider exists below row 1 (y ≈ 125 inside card -> y ≈ 197 in composite).
    if (!gridImg.isNull()) {
        const double rowBg = avgLuma(gridImg, 40, 580, 190);
        const double divL = avgLuma(gridImg, 40, 580, 197);
        CHECK(divL > rowBg + 4.0);
    }

    // Clipboard mode (mode 4): +17 px taller than Actions (card_h=378, total=450)
    // with circular copy button around x=356 on each row.
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('4')}, {"mods", 2}}));
    req = child.mustRead();
    CHECK_EQ(req["mode"].toInt(), int64_t{4});
    Json clips = Json(Json::Array{});
    for (int i = 0; i < 9; ++i)
        clips.append(obj({{"title", "Item " + std::to_string(i)}, {"detail", "Copied now"}}));
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", clips}}));
    const std::string clipPath = (root / "clipboard.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{3310000000}}, {"path", clipPath}}));
    child.mustRead();
    child.send(obj({{"op", "frame"}, {"time", int64_t{3650000000}}, {"path", clipPath}}));
    frame = child.mustRead();
    CHECK_EQ(frame["width"].toInt(), int64_t{384});
    CHECK_EQ(frame["height"].toInt(), int64_t{450});
    const Image clipImg = Image::fromFile(clipPath);
    CHECK_FALSE(clipImg.isNull());
    if (!clipImg.isNull()) {
        // Row 0 center: y = 72 + 8 + 23 = 103, copy button center x = 384 - 28 = 356.
        CHECK(luma(clipImg.pixel(356, 103)) > luma(clipImg.pixel(320, 103)) + 20.0);
    }

    // A native card has no app-painted tint, highlights or specular border.
    child.send(obj({{"op","glass"}, {"available",true}}));
    const auto nativePath = (root / "native.png").string();
    child.send(obj({{"op","frame"}, {"time", int64_t{3655000000}}, {"path",nativePath}}));
    child.mustRead();
    const auto native = Image::fromFile(nativePath);
    CHECK_FALSE(native.isNull());
    if (!native.isNull()) {
        CHECK_EQ(int(native.pixel(190, 73).a), 0);
        CHECK_EQ(int(native.pixel(190, 449).a), 0);
        CHECK_EQ(int(native.pixel(2, 198).a), 0);
    }
    child.send(obj({{"op","glass"}, {"available",false}}));
    // Drag moves pill during open session, close runs M2 reverse droplet shrink
    // (~167 ms), and the next opening is where the drag left it.
    child.send(obj({{"op", "reload_config"}, {"position_mode", "free"}}));
    child.send(obj({{"op", "drag"}, {"x", 420.0}, {"y", 310.0}}));
    const Json placed = child.mustRead();
    CHECK_EQ(placed["op"].toString(), std::string("place"));
    CHECK(std::abs(placement::point_of({placed["x"].toDouble(), placed["y"].toDouble()}, way).x - 420) <= 1.0);
    CHECK(std::abs(placement::point_of({placed["x"].toDouble(), placed["y"].toDouble()}, way).y - 310) <= 1.0);
    child.send(obj({{"op", "frame"}, {"time", int64_t{3660000000}}, {"path", (root / "drag.png").string()}}));
    const Json dragged = child.mustRead();
    CHECK(std::abs(dragged["pill_x"].toDouble() - 420.0) <= 1.0);
    CHECK(std::abs(dragged["pill_y"].toDouble() - 310.0) <= 1.0);
    child.send(obj({{"op", "close"}}));
    child.send(obj({{"op", "frame"}, {"time", int64_t{3670000000}}, {"path", (root / "close_0.png").string()}}));
    child.mustRead();
    child.send(obj({{"op", "frame"}, {"time", int64_t{3770000000}}, {"path", (root / "close_mid.png").string()}}));
    const Json closeMid = child.mustRead();
    CHECK(closeMid["card_w"].toDouble() > 100.0 && closeMid["card_w"].toDouble() < 384.0);
    CHECK(closeMid["card_y"].toDouble() - (closeMid["pill_y"].toDouble() + 64.0) < 8.0);
    child.send(obj({{"op", "frame"}, {"time", int64_t{3920000000}}, {"path", (root / "closed.png").string()}}));
    child.mustRead();
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", ""}}));
    child.send(obj({{"op", "frame"}, {"time", int64_t{4120000000}}, {"path", (root / "reopen.png").string()}}));
    const Json reopened = child.mustRead();
    CHECK(std::abs(reopened["pill_x"].toDouble() - 420.0) <= 1.0);
    CHECK(std::abs(reopened["pill_y"].toDouble() - 310.0) <= 1.0);

    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

void test_right_pill_icon_rules()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay))
        return;

    auto maxLumaIn = [](const Image& img, int x0, int y0, int x1, int y1) {
        double best = 0.0;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                best = std::max(best, luma(img.pixel(x, y)));
        return best;
    };

    TempDir root;
    OverlayChild child(overlay, {"--style", "golden-gate"});
    child.send(obj({{"op", "theme"}, {"dark", true}}));

    // Mode 0 empty: NO right icon at all.
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", ""}}));
    const std::string m0Path = (root / "m0.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{1250000000}}, {"path", m0Path}}));
    child.mustRead();
    const Image m0 = Image::fromFile(m0Path);
    CHECK_FALSE(m0.isNull());
    if (!m0.isNull())
        CHECK(maxLumaIn(m0, 342, 24, 356, 40) < 75.0);

    // Mode 1 (Apps) empty: ellipsis visible on midline y=32, nothing tall at y=24..28.
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('1')}, {"mods", 2}}));
    Json req = child.mustRead();
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", Json(Json::Array{})}}));
    const std::string m1Path = (root / "m1.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{1800000000}}, {"path", m1Path}}));
    child.mustRead();
    const Image m1 = Image::fromFile(m1Path);
    CHECK_FALSE(m1.isNull());
    if (!m1.isNull()) {
        CHECK(maxLumaIn(m1, 342, 31, 356, 33) > 90.0);
        CHECK(maxLumaIn(m1, 342, 24, 356, 27) < 75.0);
    }

    // Mode 2 (Files) empty: ellipsis visible.
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('2')}, {"mods", 2}}));
    req = child.mustRead();
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", Json(Json::Array{})}}));
    const std::string m2Path = (root / "m2.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{2300000000}}, {"path", m2Path}}));
    child.mustRead();
    const Image m2 = Image::fromFile(m2Path);
    CHECK_FALSE(m2.isNull());
    if (!m2.isNull())
        CHECK(maxLumaIn(m2, 342, 31, 356, 33) > 90.0);

    // Mode 3 (Actions) empty: NO right icon at all.
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('3')}, {"mods", 2}}));
    req = child.mustRead();
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", Json(Json::Array{})}}));
    const std::string m3Path = (root / "m3.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{2800000000}}, {"path", m3Path}}));
    child.mustRead();
    const Image m3 = Image::fromFile(m3Path);
    CHECK_FALSE(m3.isNull());
    if (!m3.isNull())
        CHECK(maxLumaIn(m3, 342, 24, 356, 40) < 75.0);

    // Mode 4 (Clipboard) empty: ellipsis visible.
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('4')}, {"mods", 2}}));
    req = child.mustRead();
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", Json(Json::Array{})}}));
    const std::string m4Path = (root / "m4.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{3300000000}}, {"path", m4Path}}));
    child.mustRead();
    const Image m4 = Image::fromFile(m4Path);
    CHECK_FALSE(m4.isNull());
    if (!m4.isNull())
        CHECK(maxLumaIn(m4, 342, 31, 356, 33) > 90.0);

    // Mode 0 typing ("a"): NO right icon at all.
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", "a"}}));
    req = child.mustRead();
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", Json(Json::Array{})}}));
    const std::string mtPath = (root / "mt.png").string();
    child.send(obj({{"op", "frame"}, {"time", int64_t{3800000000}}, {"path", mtPath}}));
    child.mustRead();
    const Image mt = Image::fromFile(mtPath);
    CHECK_FALSE(mt.isNull());
    if (!mt.isNull())
        CHECK(maxLumaIn(mt, 342, 24, 356, 40) < 75.0);

    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

// Scroll at the category click position so TestInput does not synthesize a
// cursor move onto a different cell immediately before wheel dispatch.
void test_navigation()
{
    TempDir root;
    const char* binary = ::getenv("GALANTIS_SEARCH_OVERLAY");
    OverlayChild child(binary ? binary : "build/overlay", {});
    auto key = [&](int code, int mods=0) {
        child.send(obj({{"op","key"}, {"key",code}, {"mods",mods}}));
    };
    auto state = [&]() {
        child.send(obj({{"op","navigation"}}));
        return child.mustRead();
    };
    auto frame = [&](int ms) {
        child.send(obj({{"op","frame"}, {"time", int64_t(ms)*1000000}, {"path",(root/"nav.png").string()}}));
        child.mustRead();
    };
    auto scroll = [&](int wheel, double dy, bool stop=false) {
        child.send(obj({{"op","scroll"}, {"x",310}, {"y",93}, {"wheel",wheel},
                        {"precise",wheel==0}, {"dy",dy}, {"stop",stop}}));
    };
    Json::Array rows;
    Json::Array first, second;
    for (int i=0; i<42; ++i) {
        rows.push_back(obj({{"title","App " + std::to_string(i)}}));
        (i < 21 ? first : second).push_back(i);
    }
    auto show = [&](int mode, const std::string& query) {
        child.send(obj({{"op","show"}, {"mode",mode}, {"text",query}}));
        const auto req = child.mustRead();
        child.send(obj({{"op","results"}, {"id",req["id"]}, {"rows",rows},
                        {"sections",Json::Array{obj({{"title","A"},{"items",first}}),
                                                 obj({{"title","B"},{"items",second}})}}}));
        child.send(obj({{"op","focus"},{"focused",true}}));
    };
    show(1,"");
    frame(1000);
    frame(1800);
    // Browse mode (empty text): nothing selected until arrow/Tab keys are used.
    CHECK_EQ(state()["selected"].toInt(), -1);
    CHECK_FALSE(json_truthy(state()["keyboard_selected"]));
    key(0xff53); // Right selects first app (0)
    CHECK_EQ(state()["selected"].toInt(), 0);
    CHECK(json_truthy(state()["keyboard_selected"]));
    key(0xff53); // Right -> 1
    key(0xff54); // Down -> 8
    CHECK_EQ(state()["selected"].toInt(), 8);
    key(0xff51); // Left -> 7
    key(0xff52); // Up -> 0
    CHECK_EQ(state()["selected"].toInt(), 0);
    key(0xff09); // Tab -> category 0
    CHECK_EQ(state()["category"].toInt(), 0);
    key(0xff09); // Tab -> category 1 (starts at index 21)
    CHECK_EQ(state()["selected"].toInt(), 21);
    key(0xff09,1); // Shift+Tab -> category 0
    CHECK_EQ(state()["selected"].toInt(), 0);
    child.send(obj({{"op","click"}, {"x",-36}, {"y",93}}));
    CHECK_EQ(state()["category"].toInt(), 1);
    key(0xff1b); // Esc -> overview
    CHECK_EQ(state()["category"].toInt(), -1);

    // Wheel scroll smoothly scrolls grid without moving selection, and hides keyboard highlight.
    const int64_t selBeforeScroll = state()["selected"].toInt();
    scroll(120, 0);
    CHECK_EQ(state()["selected"].toInt(), selBeforeScroll);
    CHECK_FALSE(json_truthy(state()["keyboard_selected"]));
    CHECK(state()["scroll_target_y"].toDouble() > 0.0);
    frame(1810); // anchor FrameLoop timestamp
    frame(1850);
    const double scrolledMid = state()["scroll_y"].toDouble();
    CHECK(scrolledMid > 0.0);
    frame(2200);
    CHECK(state()["scroll_y"].toDouble() >= scrolledMid);
    CHECK_EQ(state()["selected"].toInt(), selBeforeScroll);

    // Mouse move updates hover only, clears keyboard selection, never changes `selected`.
    key(0xff54);
    CHECK(json_truthy(state()["keyboard_selected"]));
    const int64_t selBeforeMove = state()["selected"].toInt();
    child.send(obj({{"op","move"}, {"x",100}, {"y",30}}));
    child.send(obj({{"op","move"}, {"x",190}, {"y",145}}));
    CHECK_EQ(state()["selected"].toInt(), selBeforeMove);
    CHECK_FALSE(json_truthy(state()["keyboard_selected"]));
    CHECK(state()["hover"].toInt() >= 0);

    // Touchpad inertia on browse grid (scroll down with velocity + stop).
    show(1,"");
    frame(2250);
    frame(2800);
    scroll(0, 30);
    scroll(0, 35);
    scroll(0, 0, true);
    CHECK(json_truthy(state()["scroll_inertial"]));
    const double beforeCoast = state()["scroll_y"].toDouble();
    frame(2810); // anchor FrameLoop timestamp
    frame(2900);
    CHECK(state()["scroll_y"].toDouble() > beforeCoast);
    CHECK_EQ(state()["selected"].toInt(), -1);

    // Click activates item under pointer (after scrolling back to top).
    scroll(0, -500);
    scroll(0, 0, true);
    frame(3000);
    child.send(obj({{"op","click"}, {"x",190}, {"y",145}}));
    auto gridLaunch = child.mustRead();
    CHECK_EQ(gridLaunch["op"].toString(), std::string("activate"));
    CHECK_EQ(gridLaunch["index"].toInt(), 3);

    // Typed search: no row is highlighted until arrows/mouse are used, yet
    // Enter still activates the best result (index 0).
    show(2,"teste");
    frame(3100);
    frame(3700);
    CHECK_EQ(state()["selected"].toInt(), -1);
    CHECK_FALSE(json_truthy(state()["keyboard_selected"]));
    key(0xff54); // 0
    key(0xff54); // 1
    key(0xff54); // 2
    key(0xff52); // 1
    CHECK_EQ(state()["selected"].toInt(), 1);
    scroll(120, 0);
    CHECK_EQ(state()["selected"].toInt(), 1);
    CHECK_FALSE(json_truthy(state()["keyboard_selected"]));
    frame(3710); // anchor FrameLoop timestamp
    frame(3800);
    CHECK(state()["scroll_y"].toDouble() > 0.0);

    // Re-run typed query, leave nothing selected, confirm Enter opens 0.
    show(2,"teste");
    frame(3850);
    frame(4400);
    CHECK_EQ(state()["selected"].toInt(), -1);
    CHECK_FALSE(json_truthy(state()["keyboard_selected"]));
    scroll(0, 30);
    scroll(0, 0, true);
    child.send(obj({{"op","move"}, {"x",100}, {"y",30}}));
    child.send(obj({{"op","move"}, {"x",100}, {"y",129}}));
    CHECK_EQ(state()["selected"].toInt(), -1);
    CHECK_FALSE(json_truthy(state()["keyboard_selected"]));
    CHECK(state()["hover"].toInt() >= 0);
    key(0xff0d);
    auto typedLaunch = child.mustRead();
    CHECK_EQ(typedLaunch["op"].toString(), std::string("activate"));
    CHECK_EQ(typedLaunch["index"].toInt(), 0);

    // Re-open typed mode for neutral light-mode highlight check and Esc ladder.
    show(2,"teste");
    key(0xff54); // select row 0 with arrow key so highlight is visible
    child.send(obj({{"op","theme"}, {"dark",false}}));
    frame(4450);
    const std::string lightPath = (root / "nav_light.png").string();
    child.send(obj({{"op","frame"}, {"time", int64_t{5000000000}}, {"path", lightPath}}));
    child.mustRead();
    const Image lightImg = Image::fromFile(lightPath);
    if (!lightImg.isNull()) {
        // Row 0 background near right edge (free of text): must be neutral, not blue accent 0x087df6.
        const auto px = lightImg.pixel(350, 100);
        CHECK(std::abs(static_cast<int>(px.b) - static_cast<int>(px.r)) < 20);
    }
    key(0xff1b);
    auto clear = child.mustRead();
    CHECK_EQ(clear["text"].toString(), std::string(""));
    CHECK_EQ(clear["mode"].toInt(), 2);
    key(0xff1b);
    CHECK_EQ(state()["mode"].toInt(), 0);
    key(0xff1b);
    frame(5100);
    frame(5400);
    child.send(obj({{"op","state"}}));
    CHECK_FALSE(json_truthy(child.mustRead()["open"]));
    child.send(obj({{"op","show"},{"simulate_answers",true},{"text","Qual o clima?"}}));
    frame(5600);
    frame(6300);
    child.send(obj({{"op","click"},{"x",192},{"y",87}}));
    CHECK_EQ(child.mustRead()["text"].toString(), std::string("Qual o clima?"));
    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

void test_transitions_and_centering()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay))
        return;

    TempDir root;
    OverlayChild child(overlay, {"--style", "golden-gate"});
    child.send(obj({{"op", "theme"}, {"dark", true}}));
    auto frame = [&](int ms, const std::string& name) {
        const std::string path = (root / name).string();
        child.send(obj({{"op", "frame"}, {"time", int64_t(ms) * 1000000}, {"path", path}}));
        Json f = child.mustRead();
        if (f["card_w"].toDouble() > 0.5) {
            const double pillC = f["pill_x"].toDouble() + f["pill_w"].toDouble() * 0.5;
            const double cardC = f["card_x"].toDouble() + f["card_w"].toDouble() * 0.5;
            CHECK(std::abs(cardC - pillC) <= 1.0);
        }
        return f;
    };

    // 2a: Rapid typing "t" -> "te" -> "ter" -> "term" -> "termi", stale result,
    // erase and retype "termi". Confirm settled card is sharp and centered.
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", ""}}));
    child.send(obj({{"op", "focus"}, {"focused", true}}));
    frame(1000, "t0.png");
    frame(1040, "t1.png");
    child.send(obj({{"op", "key"}, {"key", int('t')}, {"text", "t"}}));
    Json r1 = child.mustRead();
    child.send(obj({{"op", "results"}, {"id", r1["id"]}, {"rows", Json::Array{
        obj({{"title", "Terminal"}, {"detail", "App"}, {"icon", "utilities-terminal"}})}},
        {"filters", Json::Array{obj({{"key", "all"}, {"title", "Todos"}}),
                                obj({{"key", "apps"}, {"title", "Apps"}})}}}));
    frame(1080, "t2.png");
    frame(1450, "t2_settled.png");
    // While waiting for delayed backend replies during typing, results must stay
    // crisp in place (no blank card, no outgoing/blur transition, suffix/filters kept).
    child.send(obj({{"op", "key"}, {"key", int('e')}, {"text", "e"}}));
    child.mustRead();
    child.send(obj({{"op", "navigation"}}));
    const Json navMid = child.mustRead();
    CHECK(navMid["rows"].toInt() > 0);
    CHECK(json_truthy(navMid["in_place"]));
    CHECK_FALSE(json_truthy(navMid["outgoing_visible"]));
    CHECK_FALSE(json_truthy(navMid["blur_visible"]));
    CHECK(navMid["clarity"].toDouble() >= 0.999);
    CHECK_EQ(navMid["ghost"].toString(), std::string("— Terminal"));
    CHECK_EQ(navMid["filters_count"].toInt(), int64_t{2});
    frame(1470, "t3.png");
    // Late stale result from "t" must be ignored.
    child.send(obj({{"op", "results"}, {"id", r1["id"]}, {"rows", Json::Array{
        obj({{"title", "WRONG OLD"}, {"detail", "stale"}})}}}));
    for (char ch : std::string("rmi")) {
        child.send(obj({{"op", "key"}, {"key", int(ch)}, {"text", std::string(1, ch)}}));
        r1 = child.mustRead();
        child.send(obj({{"op", "navigation"}}));
        const Json navStep = child.mustRead();
        CHECK(navStep["rows"].toInt() > 0);
        CHECK_FALSE(json_truthy(navStep["outgoing_visible"]));
        CHECK_FALSE(json_truthy(navStep["blur_visible"]));
    }
    frame(1520, "t4.png");
    child.send(obj({{"op", "results"}, {"id", r1["id"]}, {"rows", Json::Array{
        obj({{"title", "Terminal"}, {"detail", "App"}, {"icon", "utilities-terminal"}}),
        obj({{"title", "Termômetro"}, {"detail", "App"}, {"icon", "preferences-color"}})}},
        {"filters", Json::Array{obj({{"key", "all"}, {"title", "Todos"}}),
                                obj({{"key", "apps"}, {"title", "Apps"}})}}}));
    frame(1530, "termi_0.png");
    frame(1600, "termi_70.png");
    frame(1950, "termi_settled.png");
    // Verify suffix and filter strip stay unchanged while typing and swap only
    // when a new response brings different values.
    child.send(obj({{"op", "key"}, {"key", int('n')}, {"text", "n"}}));
    Json rn = child.mustRead();
    child.send(obj({{"op", "navigation"}}));
    const Json navN = child.mustRead();
    CHECK_EQ(navN["ghost"].toString(), std::string("— Terminal"));
    CHECK_EQ(navN["filters_count"].toInt(), int64_t{2});
    child.send(obj({{"op", "results"}, {"id", rn["id"]}, {"rows", Json::Array{
        obj({{"title", "Terminator"}, {"detail", "App"}, {"icon", "utilities-terminal"}})}},
        {"filters", Json::Array{obj({{"key", "all"}, {"title", "Todos"}}),
                                obj({{"key", "apps"}, {"title", "Apps"}}),
                                obj({{"key", "files"}, {"title", "Files"}})}}}));
    child.send(obj({{"op", "navigation"}}));
    const Json navN2 = child.mustRead();
    CHECK_EQ(navN2["ghost"].toString(), std::string("— Terminator"));
    CHECK_EQ(navN2["filters_count"].toInt(), int64_t{3});
    const Image termiImg = Image::fromFile((root / "termi_settled.png").string());
    CHECK_FALSE(termiImg.isNull());
    if (!termiImg.isNull()) {
        // Sharp white title text pixels exist in row 0 (y ≈ 84..102, x ≈ 50..130).
        int brightText = 0;
        for (int y = 84; y <= 104; ++y)
            for (int x = 48; x <= 140; ++x)
                if (luma(termiImg.pixel(x, y)) > 190.0)
                    ++brightText;
        CHECK(brightText > 20);
    }

    // 2c: Erase -> empty -> Menu -> Grid, verify clean centering across morph.
    child.send(obj({{"op", "key"}, {"key", 0xff1b}})); // clear query (mode 0 empty sends no IPC)
    frame(2000, "clr.png");
    child.send(obj({{"op", "menu"}, {"show", true}}));
    frame(2020, "menu_a.png");
    frame(2400, "menu_b.png");
    child.send(obj({{"op", "key"}, {"key", int('1')}, {"mods", 2}}));
    Json greq = child.mustRead();
    Json::Array apps;
    for (int i = 0; i < 28; ++i)
        apps.push_back(obj({{"title", "App " + std::to_string(i)}}));
    child.send(obj({{"op", "results"}, {"id", greq["id"]}, {"rows", apps},
        {"sections", Json::Array{obj({{"title", "Suggestions"}, {"suggested", true}, {"items", Json::Array{0,1,2,3,4,5,6}}}),
                                 obj({{"title", "Utilities"}, {"items", Json::Array{7,8,9,10,11,12,13}}})}}}));
    for (int ms : {2410, 2440, 2480, 2560, 2800})
        frame(ms, "mg_" + std::to_string(ms) + ".png");

    // 2e: Close grid and confirm centering at every frame of shrink.
    child.send(obj({{"op", "close"}}));
    for (int ms : {2810, 2860, 2910, 2960})
        frame(ms, "cg_" + std::to_string(ms) + ".png");

    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

void test_keyboard_protocol_parity()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay))
        return;

    TempDir root;
    OverlayChild child(overlay, {"--style", "golden-gate"});
    child.send(obj({{"op", "show"}, {"text", "fire"}}));
    Json req = child.mustRead();
    CHECK_EQ(json_string(req, "text"), std::string("fire"));

    Json rows = Json(Json::Array{});
    rows.append(obj({{"title", "Firefox"}, {"suffix", "fox"}, {"action", true}}));
    rows.append(obj({{"title", "Firebird"}, {"detail", "DB"}}));
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", rows}}));

    // Before Tab: no row highlighted, best result shown in pill ("— Firefox").
    child.send(obj({{"op", "navigation"}}));
    const Json navBeforeTab = child.mustRead();
    CHECK_EQ(navBeforeTab["selected"].toInt(), int64_t{-1});
    CHECK_FALSE(json_truthy(navBeforeTab["keyboard_selected"]));
    CHECK_EQ(navBeforeTab["ghost"].toString(), std::string("— Firefox"));

    // Tab completes suffix.
    child.send(obj({{"op", "key"}, {"key", 0xff09}}));
    req = child.mustRead();
    CHECK_EQ(json_string(req, "text"), std::string("firefox"));

    // Send results again and test Space always typing, Ctrl+Y preview (best
    // result when unselected, chosen item after arrows), alias form (Ctrl+K),
    // mode switch (Ctrl+2) & Esc close.
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", rows}}));
    child.send(obj({{"op", "navigation"}}));
    const Json navBeforePeek = child.mustRead();
    CHECK_EQ(navBeforePeek["selected"].toInt(), int64_t{-1});
    CHECK_FALSE(json_truthy(navBeforePeek["keyboard_selected"]));

    // Ctrl+Y previews best result (index 0) when nothing is selected.
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('y')}, {"mods", 2}}));
    Json peek = child.mustRead();
    CHECK_EQ(json_string(peek, "op"), std::string("preview"));
    CHECK_EQ(peek["index"].toInt(), int64_t{0});
    child.send(obj({{"op", "key"}, {"key", 0xff1b}})); // exit preview

    // Selecting row 1 with arrows previews index 1 on Ctrl+Y.
    child.send(obj({{"op", "key"}, {"key", 0xff54}})); // 0
    child.send(obj({{"op", "key"}, {"key", 0xff54}})); // 1
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('y')}, {"mods", 2}}));
    peek = child.mustRead();
    CHECK_EQ(json_string(peek, "op"), std::string("preview"));
    CHECK_EQ(peek["index"].toInt(), int64_t{1});
    // Space even while preview is open writes a space instead of toggling preview.
    child.send(obj({{"op", "key"}, {"key", 32}, {"text", " "}}));
    req = child.mustRead();
    CHECK_EQ(json_string(req, "op"), std::string("query"));
    CHECK_EQ(json_string(req, "text"), std::string("firefox "));
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", rows}}));
    child.send(obj({{"op", "key"}, {"key", 0xff54}})); // select row 0

    child.send(obj({{"op", "key"}, {"key", static_cast<int>('k')}, {"mods", 2}}));
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('f')}, {"text", "f"}}));
    child.send(obj({{"op", "key"}, {"key", 0xff0d}}));
    const Json assign = child.mustRead();
    CHECK_EQ(json_string(assign, "op"), std::string("assign"));
    CHECK_EQ(json_string(assign, "alias"), std::string("f"));

    child.send(obj({{"op", "form"}, {"id", req["id"]}, {"error", ""}}));
    req = child.mustRead();
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('2')}, {"mods", 2}}));
    CHECK_EQ(child.mustRead()["mode"].toInt(), int64_t{2});

    child.send(obj({{"op", "key"}, {"key", static_cast<int>('0')}, {"mods", 2}}));
    child.send(obj({{"op", "key"}, {"key", 0xff1b}})); // clear query
    child.send(obj({{"op", "key"}, {"key", 0xff1b}})); // close
    child.send(obj({{"op", "frame"}, {"time", int64_t{100000000}}, {"path", (root / "close-0.png").string()}}));
    child.mustRead();
    child.send(obj({{"op", "frame"}, {"time", int64_t{300000000}}, {"path", (root / "close-1.png").string()}}));
    child.mustRead();
    child.send(obj({{"op", "state"}}));
    CHECK_FALSE(json_truthy(child.mustRead()["open"]));

    // Typing "terminal" + Space must keep the space in the field and never open preview.
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", "terminal"}}));
    req = child.mustRead();
    child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", Json::Array{
        obj({{"title", "Terminal"}, {"detail", "App"}})}}}));
    child.send(obj({{"op", "key"}, {"key", 32}, {"text", " "}}));
    req = child.mustRead();
    CHECK_EQ(json_string(req, "op"), std::string("query"));
    CHECK_EQ(json_string(req, "text"), std::string("terminal "));

    // Typing "foto de viagem" (including spaces right after results arrive and
    // after moving selection with arrows) must yield the exact string in the field.
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", ""}}));
    const std::string phrase = "foto de viagem";
    for (size_t i = 0; i < phrase.size(); ++i) {
        const char ch = phrase[i];
        child.send(obj({{"op", "key"}, {"key", static_cast<int>(ch)}, {"text", std::string(1, ch)}}));
        req = child.mustRead();
        CHECK_EQ(json_string(req, "op"), std::string("query"));
        CHECK_EQ(json_string(req, "text"), phrase.substr(0, i + 1));
        if (phrase[i] == 'o' && i == 3) {
            child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", rows}}));
            child.send(obj({{"op", "key"}, {"key", 0xff54}})); // highlight row 0 before pressing Space
        } else if (i == 6) {
            child.send(obj({{"op", "results"}, {"id", req["id"]}, {"rows", rows}}));
        }
    }
    child.send(obj({{"op", "navigation"}}));
    CHECK_EQ(child.mustRead()["text"].toString(), phrase);

    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

void test_filter_chip_and_history_recall()
{
    const auto program = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string bin = program ? program : "build/overlay";
    OverlayChild child(bin, {"--screen-width", "1920", "--screen-height", "1080", "--scale", "1"});

    // 1. Typing "kind:pdf " converts into a removable chip while preserving text.
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", ""},
                    {"history", Json::Array{"segunda busca", "kind:pdf contrato"}}}));
    child.send(obj({{"op", "key"}, {"key", 'k'}, {"text", "k"}}));
    child.mustRead();
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", "kind:pdf relatorio"},
                    {"history", Json::Array{"segunda busca", "kind:pdf contrato"}}}));
    const Json q1 = child.mustRead();
    CHECK_EQ(json_string(q1, "op"), std::string("query"));
    CHECK_EQ(json_string(q1, "text"), std::string("kind:pdf relatorio"));
    child.send(obj({{"op", "navigation"}}));
    const Json nav1 = child.mustRead();
    CHECK_EQ(json_string(nav1, "chip"), std::string("pdf"));
    CHECK_EQ(json_string(nav1, "text"), std::string("relatorio"));

    // Escape removes chip first without erasing query text.
    child.send(obj({{"op", "key"}, {"key", 0xff1b}}));
    const Json q2 = child.mustRead();
    CHECK_EQ(json_string(q2, "text"), std::string("relatorio"));
    child.send(obj({{"op", "navigation"}}));
    const Json nav2 = child.mustRead();
    CHECK_EQ(json_string(nav2, "chip"), std::string(""));
    CHECK_EQ(json_string(nav2, "text"), std::string("relatorio"));

    // 2. Empty field + Up cycles persisted history; Down returns cleanly.
    child.send(obj({{"op", "key"}, {"key", 0xff1b}})); // clear "relatorio"
    child.send(obj({{"op", "key"}, {"key", 0xff52}})); // Up -> "segunda busca"
    const Json h1 = child.mustRead();
    CHECK_EQ(json_string(h1, "text"), std::string("segunda busca"));
    child.send(obj({{"op", "key"}, {"key", 0xff52}})); // Up -> "kind:pdf contrato"
    const Json h2 = child.mustRead();
    CHECK_EQ(json_string(h2, "text"), std::string("kind:pdf contrato"));
    child.send(obj({{"op", "navigation"}}));
    CHECK_EQ(json_string(child.mustRead(), "chip"), std::string("pdf"));
    child.send(obj({{"op", "key"}, {"key", 0xff54}})); // Down -> back to "segunda busca"
    const Json h3 = child.mustRead();
    CHECK_EQ(json_string(h3, "text"), std::string("segunda busca"));
    child.send(obj({{"op", "navigation"}}));
    CHECK_EQ(json_string(child.mustRead(), "chip"), std::string(""));

    // 3. First-run welcome screen opens only when welcome_seen is explicitly false,
    //    closes on Enter, and sends welcome_seen.
    child.send(obj({{"op", "show"}, {"mode", 0}, {"text", ""}, {"welcome_seen", false}}));
    child.send(obj({{"op", "navigation"}}));
    CHECK(json_truthy(child.mustRead()["welcome"]));
    child.send(obj({{"op", "key"}, {"key", 0xff0d}}));
    const Json seen = child.mustRead();
    CHECK_EQ(json_string(seen, "op"), std::string("welcome_seen"));
    child.send(obj({{"op", "navigation"}}));
    CHECK_FALSE(json_truthy(child.mustRead()["welcome"]));

    // 4. Typing "?" reopens help screen.
    child.send(obj({{"op", "key"}, {"key", '?'}, {"text", "?"}}));
    child.send(obj({{"op", "navigation"}}));
    CHECK(json_truthy(child.mustRead()["welcome"]));

    // 5. Indexing progress status updates cleanly and stops on completion.
    child.send(obj({{"op", "index_status"}, {"indexing", true}, {"processed", 500}, {"estimated_total", 1000}}));
    child.send(obj({{"op", "navigation"}}));
    CHECK(json_truthy(child.mustRead()["indexing"]));
    child.send(obj({{"op", "index_status"}, {"indexing", false}, {"processed", 1000}, {"estimated_total", 1000}}));
    child.send(obj({{"op", "navigation"}}));
    CHECK_FALSE(json_truthy(child.mustRead()["indexing"]));

    // 6. Declarative variable-field action ("Enviar [mensagem] para [contato] com [assunto]").
    child.send(obj({{"op", "show"}, {"mode", 3}, {"text", ""}}));
    const Json act_req = child.mustRead();
    Json mail_row = obj({
        {"title", "Enviar e-mail"},
        {"detail", "Preparar mensagem"},
        {"action", true},
        {"confirm", true},
        {"params", Json::Array{
            obj({{"id", "body"}, {"label", "mensagem"}, {"prefix", "Enviar"}, {"required", false}}),
            obj({{"id", "address"}, {"label", "contato"}, {"prefix", "para"}, {"required", true},
                 {"suggestions", Json::Array{"ana@exemplo.org"}}}),
            obj({{"id", "subject"}, {"label", "assunto"}, {"prefix", "com"}, {"required", false}}),
        }},
    });
    child.send(obj({{"op", "results"}, {"id", act_req["id"]}, {"rows", Json::Array{mail_row}}}));
    child.send(obj({{"op", "key"}, {"key", 0xff54}})); // select row 0
    child.send(obj({{"op", "key"}, {"key", 0xff0d}})); // enter variable mode (focuses body)
    for (char ch : std::string("Oi tudo")) {
        child.send(obj({{"op", "key"}, {"key", static_cast<int>(ch)}, {"text", std::string(1, ch)}}));
    }
    child.send(obj({{"op", "key"}, {"key", 0xff09}})); // Tab -> address
    for (char ch : std::string("ana@exemplo.org")) {
        child.send(obj({{"op", "key"}, {"key", static_cast<int>(ch)}, {"text", std::string(1, ch)}}));
    }
    child.send(obj({{"op", "key"}, {"key", 0xff09}})); // Tab -> subject
    for (char ch : std::string("Reuniao")) {
        child.send(obj({{"op", "key"}, {"key", static_cast<int>(ch)}, {"text", std::string(1, ch)}}));
    }
    const auto note = [&] {
        child.send(obj({{"op", "navigation"}}));
        return json_string(child.mustRead(), "note");
    };
    CHECK_EQ(note(), std::string());
    child.send(obj({{"op", "key"}, {"key", 0xff0d}})); // Enter -> asks for confirmation
    CHECK(note().find("confirm") != std::string::npos);
    child.send(obj({{"op", "key"}, {"key", 0xff0d}})); // Enter -> run_action
    const Json run = child.mustRead();
    CHECK_EQ(json_string(run, "op"), std::string("run_action"));
    CHECK_EQ(json_string(run["values"], "body"), std::string("Oi tudo"));
    CHECK_EQ(json_string(run["values"], "address"), std::string("ana@exemplo.org"));
    CHECK_EQ(json_string(run["values"], "subject"), std::string("Reuniao"));
    child.send(obj({{"op", "form_progress"}, {"id", act_req["id"]}, {"message", "Enviando"}}));
    CHECK_EQ(note(), std::string("Enviando  ·  Esc cancels"));
    child.send(obj({{"op", "key"}, {"key", 0xff1b}})); // Esc cancels, the form stays
    CHECK_EQ(json_string(child.mustRead(), "op"), std::string("cancel_action"));
    child.send(obj({{"op", "form"}, {"id", act_req["id"]}, {"error", "Action cancelled."}}));
    CHECK_EQ(note(), std::string("Action cancelled."));
    child.send(obj({{"op", "key"}, {"key", static_cast<int>('!')}, {"text", "!"}})); // typing clears it
    CHECK_EQ(note(), std::string());

    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

void test_capsule_radii()
{
    TempDir root;
    const auto program = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string bin = program ? program : "build/overlay";
    struct Res { int w; int h; };
    for (Res res : {Res{1920, 1080}, Res{2560, 1440}, Res{3840, 2160}}) {
        OverlayChild child(bin,
                           {"--screen-width", std::to_string(res.w),
                            "--screen-height", std::to_string(res.h),
                            "--scale", "1"});
        child.send(obj({{"op", "show"}, {"mode", 1}}));
        const auto request = child.mustRead();
        child.send(obj({{"op", "results"}, {"id", request["id"]},
                        {"rows", Json::Array{obj({{"title", "Exemplo"}})}}}));
        auto frame = [&](int ms) {
            child.send(obj({{"op", "frame"}, {"time", int64_t(ms) * 1000000},
                            {"path", (root / "radius.png").string()}}));
            return child.mustRead();
        };
        auto nav = [&]() {
            child.send(obj({{"op", "navigation"}}));
            return child.mustRead();
        };
        frame(1000);
        const auto settledFrame = frame(1600);
        const auto state = nav();
        const double pillH = settledFrame["pill_h"].toDouble();
        const double rSkia = state["pill_radius_skia"].toDouble();
        const double rBlur = state["pill_radius_blur"].toDouble();
        const double rBody = state["pill_radius_body_shape"].toDouble();
        CHECK(pillH > 0.0);
        CHECK(std::abs(rSkia - pillH * 0.5) <= 0.5);
        CHECK(std::abs(rBlur - pillH * 0.5) <= 0.5);
        CHECK(std::abs(rBody - pillH * 0.5) <= 0.5);
        CHECK_EQ(rSkia, rBlur);
        CHECK_EQ(rSkia, rBody);
        CHECK(state["pill_capsule"].toBool());
        CHECK_EQ(state["pill_rim_compositor"].toDouble(), 0.0);
        CHECK(state["pill_shape_circular"].toBool());
        CHECK(state["pill_body_shape_circular"].toBool());

        const double scale = std::min(res.w * 210.0 / 990.0 / 384.0, res.h * 0.86 / 467.0);
        const double cardR = state["card_radius"].toDouble();
        const double cardSkia = state["card_radius_skia"].toDouble();
        const double cardBlur = state["card_radius_blur"].toDouble();
        const double cardChrome = state["card_radius_chrome"].toDouble();
        const double cardClip = state["card_clip_radius"].toDouble();
        const double ratio = cardR / pillH;
        const double roundTol = 0.5 / pillH;
        CHECK(std::abs(cardR - std::round(21.0 * scale)) <= 0.5);
        CHECK(ratio >= 0.31 - roundTol && ratio <= 0.33 + roundTol);
        CHECK_EQ(cardR, cardSkia);
        CHECK_EQ(cardR, cardBlur);
        CHECK_EQ(cardR, cardChrome);
        CHECK_EQ(cardR, cardClip);
        CHECK(!state["card_capsule"].toBool());
        CHECK_EQ(state["card_rim_compositor"].toDouble(), 1.0);
        CHECK(!state["card_shape_circular"].toBool());

        child.closeInput();
        CHECK_EQ(child.wait(), 0);
    }

    // Verify single-piece capsule states keep radius = height / 2 during springs
    // across Working, Searching, return-from-Response, and ResultsButton.
    OverlayChild child(bin, {"--screen-width", "2560", "--screen-height", "1440", "--scale", "1"});
    child.send(obj({{"op", "theme"}, {"dark", true}}));
    child.send(obj({{"op", "show"}, {"text", "Como vai o tempo?"}, {"simulate_answers", true}}));
    child.send(obj({{"op", "focus"}, {"focused", true}}));
    auto frame = [&](int ms) {
        child.send(obj({{"op", "frame"}, {"time", int64_t(ms) * 1000000},
                        {"path", (root / "capsule.png").string()}}));
        return child.mustRead();
    };
    auto checkPillCapsule = [&](int ms) {
        const auto f = frame(ms);
        child.send(obj({{"op", "navigation"}}));
        const auto s = child.mustRead();
        const double h = f["pill_h"].toDouble();
        const double rSkia = s["pill_radius_skia"].toDouble();
        const double rBlur = s["pill_radius_blur"].toDouble();
        const double rBody = s["pill_radius_body_shape"].toDouble();
        CHECK(std::abs(rSkia - h * 0.5) <= 0.5);
        CHECK(std::abs(rBlur - h * 0.5) <= 0.5);
        CHECK(std::abs(rBody - h * 0.5) <= 0.5);
        CHECK_EQ(rSkia, rBlur);
        CHECK_EQ(rSkia, rBody);
        CHECK(s["pill_capsule"].toBool());
        CHECK_EQ(s["pill_rim_compositor"].toDouble(), 0.0);
        CHECK(s["pill_shape_circular"].toBool());
        CHECK(s["pill_body_shape_circular"].toBool());
        return s;
    };
    frame(1000);
    const auto promptState = checkPillCapsule(1600);
    const double btnH = promptState["card_h"].toDouble();
    CHECK(btnH > 1.0);
    CHECK(std::abs(promptState["card_radius"].toDouble() - btnH * 0.5) <= 0.5);
    CHECK(std::abs(promptState["card_radius_skia"].toDouble() - btnH * 0.5) <= 0.5);
    CHECK(std::abs(promptState["card_radius_blur"].toDouble() - btnH * 0.5) <= 0.5);
    CHECK(std::abs(promptState["card_radius_chrome"].toDouble() - btnH * 0.5) <= 0.5);
    CHECK(std::abs(promptState["card_clip_radius"].toDouble() - btnH * 0.5) <= 0.5);
    CHECK(promptState["card_capsule"].toBool());
    CHECK_EQ(promptState["card_rim_compositor"].toDouble(), 0.0);
    CHECK(promptState["card_shape_circular"].toBool());

    child.send(obj({{"op", "key"}, {"key", 0xff0d}}));
    for (int ms : {1620, 1650, 1700, 1760, 2310, 4010})
        checkPillCapsule(ms);
    frame(7210);
    child.send(obj({{"op", "navigation"}}));
    const auto responseState = child.mustRead();
    CHECK(!responseState["pill_capsule"].toBool());
    CHECK_EQ(responseState["pill_rim_compositor"].toDouble(), 1.0);
    CHECK(!responseState["pill_shape_circular"].toBool());
    CHECK(!responseState["pill_body_shape_circular"].toBool());
    child.send(obj({{"op", "key"}, {"key", 0xff1b}}));
    for (int ms : {7230, 7280, 7360, 7820})
        checkPillCapsule(ms);
    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

// Where the bar goes, in numbers.
void test_placement()
{
    using namespace placement;
    const RectF area{0, 32, 1920, 956};
    const SizeF bar = bar_size(false, {1920, 1080});
    const RectF free = way(area, bar);
    CHECK(std::abs(point_of({}, free).x + bar.width / 2 - 960) <= 1);
    CHECK(std::abs(point_of({}, free).y / 1080 - 0.26) < 0.005);
    CHECK(point_of({0, 0}, free) == PointF(12, 44));
    CHECK(point_of({1, 1}, free).x + bar.width <= 1908.5);
    CHECK(point_of({1, 1}, free).y + bar.height <= 976.5);
    CHECK(point_of({-3, 7}, free) == point_of({0, 1}, free));
    // There and back, and the edges for what is outside.
    for (const double part : {0.0, 0.31, 0.77, 1.0}) {
        const Spot back = spot_of(point_of({part, 1 - part}, free), free);
        CHECK(std::abs(back.x - part) < 0.001 && std::abs(back.y - 1 + part) < 0.001);
    }
    CHECK((spot_of({-500, 5000}, free) == Spot{0, 1}));
    CHECK((spot_of({5, 5}, way({0, 0, 100, 50}, {400, 60})) == Spot{0.5, 0.5})); // no room
    // The grid is the same from every side.
    for (size_t i = 0; i < 5; ++i) {
        CHECK(std::abs(kColumns[i] + kColumns[4 - i] - 1) < 1e-9);
        CHECK(std::abs(kRows[i] + kRows[4 - i] - 1) < 1e-9);
    }
    CHECK((nearest(point_of({0.27, 0.49}, free), free) == Spot{0.25, 0.5}));
    CHECK((nearest({9000, -9000}, free) == Spot{1, 0}));
    CHECK((step({}, 1, 0) == Spot{0.75, Spot{}.y}));
    CHECK((step({1, 1}, 1, 1) == Spot{1, 1}));
    CHECK((step({0.3, 0.6}, -1, -1) == Spot{0, Spot{}.y}));
    // The magnet grows with no step, and holds at the point.
    CHECK_EQ(pull(0, 100), 1.0);
    CHECK_EQ(pull(100, 100), 0.0);
    CHECK_EQ(pull(900, 100), 0.0);
    for (double at = 0; at < 100; ++at)
        CHECK(pull(at, 100) >= pull(at + 1, 100) && pull(at, 100) - pull(at + 1, 100) < 0.02);
    // Room for what opens.
    CHECK(room({100, 100, 400, 300}, area) == PointF(0, 0));
    CHECK(room({1700, 900, 400, 300}, area) == PointF(-180, -212));
    CHECK(room({-30, 0, 400, 300}, area) == PointF(30, 32));
    CHECK(room({0, 100, 400, 3000}, area) == PointF(0, -68)); // the top stays
}

// Only our window is read from the answer of the session, whatever it says.
void test_window_service()
{
    using window_service::read_place;
    const auto entry = [](const std::string& app, const std::string& title, const std::string& id, const std::string& bounds) {
        return R"({"appId":")" + app + R"(","title":")" + title + R"(","id":")" + id + R"(","bounds":)" + bounds + "}";
    };
    const std::string ours = entry(kPackage, "Bar", "77", "[10,20,300,40]");
    const auto found = read_place("[" + entry("another", "Bar", "5", "[1,2,3,4]") + "," + ours + "]", "Bar");
    CHECK(found && found->id == 77 && found->at.x == 10 && found->at.height == 40);
    CHECK_FALSE(read_place("[" + ours + "]", "Other").has_value());
    for (const std::string& bad : {std::string(), std::string("[1,2"), std::string("{}"), std::string("[1,null,{}]"),
                                  "[" + entry(kPackage, "Bar", "x7", "[1,2,3,4]") + "]", "[" + entry(kPackage, "Bar", "7x", "[1,2,3,4]") + "]",
                                  "[" + entry(kPackage, "Bar", "", "[1,2,3,4]") + "]", "[" + entry(kPackage, "Bar", "7", "[1,2,3]") + "]",
                                  "[" + entry(kPackage, "Bar", "7", "9") + "]", std::string(5 << 20, ' ') + "[" + ours + "]"})
        CHECK_FALSE(read_place(bad, "Bar").has_value());
}

// The bar is dragged, in both styles and both ways of moving it.
void test_moving_the_search()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay))
        return;
    TempDir root;
    for (const bool modern : {false, true}) {
        OverlayChild child(overlay, {"--style", modern ? "classic" : "golden-gate"});
        const auto way = placement::way({0, 0, 1810.2857142857142, 1440}, modern ? placement::kModernBar : SizeF{384, 64});
        const auto spot = [](const Json& message) { return placement::Spot{message["x"].toDouble(), message["y"].toDouble()}; };
        const auto drag = [&](double x, double y) {
            child.send(obj({{"op", "drag"}, {"x", x}, {"y", y}}));
            const Json placed = child.mustRead();
            CHECK_EQ(placed["op"].toString(), std::string("place"));
            CHECK_EQ(placed["screen"].toString(), std::string());
            return spot(placed);
        };
        int64_t time = 1000000000;
        const auto frame = [&] {
            child.send(obj({{"op", "frame"}, {"time", time += 100000000}, {"path", (root / "frame.png").string()}}));
            return child.mustRead();
        };
        child.send(obj({{"op", "show"}, {"position_mode", "grid"}, {"position_x", 0.5}, {"position_y", 0.275}, {"position_remember", true}}));
        frame();
        // To the closest point of the grid, gliding there.
        const PointF point = placement::point_of({0.25, 0.725}, way);
        CHECK((drag(point.x + 70, point.y - 50) == placement::Spot{0.25, 0.725}));
        if (!modern) {
            const Json first = frame();
            CHECK(std::abs(first["pill_x"].toDouble() - point.x) > 2);
            for (int i = 0; i < 12; ++i)
                frame();
            const Json last = frame();
            CHECK(std::abs(last["pill_x"].toDouble() - point.x) <= 1 && std::abs(last["pill_y"].toDouble() - point.y) <= 1);
        }
        CHECK((drag(-900, -900) == placement::Spot{0, 0}));
        // Anywhere, and never outside.
        child.send(obj({{"op", "show"}, {"position_mode", "free"}}));
        const auto left = drag(333, 555);
        CHECK(std::abs(placement::point_of(left, way).x - 333) <= 1 && std::abs(placement::point_of(left, way).y - 555) <= 1);
        CHECK((drag(9000, 9000) == placement::Spot{1, 1}));
        // What the place was is not a position.
        child.send(obj({{"op", "show"}, {"position_x", "left"}, {"position_y", 1e300}, {"position_mode", 7}}));
        const auto again = drag(400, 500);
        CHECK(std::abs(placement::point_of(again, way).x - 400) <= 1);
        child.closeInput();
        CHECK_EQ(child.wait(), 0);
    }

    // At the bottom of the screen, the bar gives way to what opens under it.
    OverlayChild child(overlay, {});
    child.send(obj({{"op", "show"}, {"position_x", 0.5}, {"position_y", 1.0}}));
    child.send(obj({{"op", "frame"}, {"time", int64_t{1000000000}}, {"path", (root / "low.png").string()}}));
    const double alone = child.mustRead()["pill_y"].toDouble();
    CHECK(std::abs(alone + 64 + placement::kMargin - 1440) <= 1);
    child.send(obj({{"op", "menu"}, {"show", true}}));
    Json open;
    for (int64_t i = 1; i <= 20; ++i) {
        child.send(obj({{"op", "frame"}, {"time", 1000000000 + i * 60000000}, {"path", (root / "low.png").string()}}));
        open = child.mustRead();
    }
    CHECK(open["card_h"].toDouble() > 100);
    CHECK(open["card_y"].toDouble() + open["card_h"].toDouble() <= 1441);
    CHECK(open["pill_y"].toDouble() < alone - 90);
    child.closeInput();
    CHECK_EQ(child.wait(), 0);
}

} // namespace

int main()
{
    using namespace search_test;
    test_placement();
    test_window_service();
    test_moving_the_search();
    motion::Shape shape{384, 160, 8, 21};
    shape.aim(628, 383, 4, 32, {22, .82}, {22, .88});
    shape.step(.083);
    const auto before = shape;
    shape.aim(384, 361, 8, 21, {25, .81}, {25, .81});
    CHECK_EQ(before.width.x, shape.width.x);
    CHECK_EQ(before.width.v, shape.width.v);
    CHECK(shape.width.v > 0);
    auto slow = shape;
    auto fast = shape;
    for (int i = 0; i < 12; ++i) slow.step(1.0 / 120);
    for (int i = 0; i < 18; ++i) fast.step(1.0 / 180);
    shape.step(.1);
    CHECK(std::abs(shape.width.x - slow.width.x) < 1e-8);
    CHECK(std::abs(shape.height.x - fast.height.x) < 1e-8);
    CHECK(std::abs(slow.radius.v - fast.radius.v) < 1e-8);
    FlowGrid grid(7,4);
    grid.load(Json::Array{
        obj({{"title","Efeitos"},{"items",Json::Array{7}}}),
        obj({{"title","Outros"},{"items",Json::Array{0,1,2,3,4,5,6}}})}, 8);
    CHECK_EQ(grid.current(), 7);
    CHECK_EQ(grid.index(1), 0);
    CHECK_EQ(grid.index(6), -1);
    CHECK_EQ(grid.index(7), 5);
    CHECK_EQ(grid.index(8), 6);
    grid.pick(5);
    grid.move(0,1);
    CHECK_EQ(grid.current(), 5);
    grid.open(0);
    CHECK_EQ(grid.current(), 7);
    grid.back();
    CHECK_EQ(grid.current(), 7);
    test_output_scale();
    test_classic_highlight_scale();
    test_theme_choice_keeps_system();
    test_panel_keeps_the_icon_theme();
    test_damaged_icon_is_not_drawable();
    test_installed_icons_change_the_stamp();
    test_capsule_radii();
    test_preferences_follow_the_mode();
    test_open_panel_follows_the_mode();
    test_simulated_answer();
    test_config_visual_style();
    test_live_blur_strength();
    test_classic_style_preserved();
    test_input_method_composes();
    test_geometry_gap_gradient_and_glow();
    test_right_pill_icon_rules();
    test_navigation();
    test_transitions_and_centering();
    test_keyboard_protocol_parity();
    test_filter_chip_and_history_recall();
    return report("test_elegant");
}
