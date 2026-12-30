// Tests of the search core.
#include "sample_appimage.h"
#include "test_main.h"

#include "action_service.h"
#include "app_icon.h"
#include "apps.h"
#include "calculator.h"
#include "clipboard_store.h"
#include "config.h"
#include "controller.h"
#include "daemon.h"
#include "dictionary.h"
#include "engine.h"
#include "file_meta.h"
#include "i18n.h"
#include "identity.h"
#include "indexer.h"
#include "ipc.h"
#include "isolated.h"
#include "migration.h"
#include "platform.h"
#include "preview.h"
#include "shortcuts.h"
#include "sqlite.h"
#include "text.h"
#include "thumbs.h"
#include "wallpaper.h"

#include <ui/bitmap.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

using namespace search_core;
namespace fs = std::filesystem;

namespace {

class TempDir
{
public:
    TempDir()
    {
        std::string pattern = (fs::temp_directory_path() / "search-test-XXXXXX").string();
        m_path = ::mkdtemp(pattern.data());
    }
    ~TempDir()
    {
        std::error_code error;
        fs::remove_all(m_path, error);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const fs::path& path() const { return m_path; }
    fs::path operator/(const std::string& name) const { return m_path / name; }

private:
    fs::path m_path;
};

class EnvGuard
{
public:
    EnvGuard(const char* name, const std::string& value)
        : m_name(name)
    {
        if (const char* previous = ::getenv(name))
            m_previous = previous;
        ::setenv(name, value.c_str(), 1);
    }
    ~EnvGuard()
    {
        if (m_previous)
            ::setenv(m_name.c_str(), m_previous->c_str(), 1);
        else
            ::unsetenv(m_name.c_str());
    }
    EnvGuard(const EnvGuard&) = delete;
    EnvGuard& operator=(const EnvGuard&) = delete;

private:
    std::string m_name;
    std::optional<std::string> m_previous;
};

void write_text(const fs::path& path, const std::string& contents)
{
    std::ofstream stream(path, std::ios::binary);
    stream << contents;
}

bool has_key(const Json& array, const std::string& key)
{
    for (const Json& item : array.toArray()) {
        if (json_string(item, "key") == key)
            return true;
    }
    return false;
}

std::vector<std::string> keys_of(const Json& array)
{
    std::vector<std::string> keys;
    for (const Json& item : array.toArray())
        keys.push_back(json_string(item, "key"));
    return keys;
}

std::vector<Json> app_payloads(const std::vector<SearchResult>& results)
{
    std::vector<Json> apps;
    for (const SearchResult& result : results)
        apps.push_back(result.payload["app"]);
    return apps;
}

double local_hour(int year, int month, int day, int hour)
{
    std::tm value {};
    value.tm_year = year - 1900;
    value.tm_mon = month - 1;
    value.tm_mday = day;
    value.tm_hour = hour;
    value.tm_isdst = -1;
    return static_cast<double>(std::mktime(&value));
}

void test_calculator_and_conversions()
{
    const auto math = evaluate_math("(250 * 2) + sqrt(144)");
    CHECK(math.has_value());
    if (math)
        CHECK_EQ(math->raw_value, std::string("512"));

    const auto percentage = evaluate_math("15% de 200");
    CHECK(percentage.has_value());
    if (percentage)
        CHECK_EQ(percentage->raw_value, std::string("30"));

    CHECK_FALSE(evaluate_math("__import__('os').system('id')").has_value());

    const auto distance = evaluate_conversion("100 km to miles");
    CHECK(distance.has_value());
    if (distance)
        CHECK(distance->formatted_value.find("62.137") != std::string::npos);

    const auto temperature = evaluate_conversion("30 c em f");
    CHECK(temperature.has_value());
    if (temperature)
        CHECK(temperature->formatted_value.find("86") != std::string::npos);

    const auto data = evaluate_conversion("2 gb para mb");
    CHECK(data.has_value());
    if (data)
        CHECK(data->formatted_value.find("2,048") != std::string::npos);
}

void test_indexer_and_search()
{
    TempDir tmp;
    const fs::path root = tmp / "docs";
    fs::create_directories(root);
    write_text(root / "relatorio_veleiro.md",
               "Arquitetura do Veleiro 1.0 sobre Debian 13 Trixie com Wayland e Reef.");
    write_text(root / "orcamento_2026.txt", "Total mensal: 4500 reais");
    const fs::path ignored = root / "node_modules";
    fs::create_directories(ignored);
    write_text(ignored / "secret.js", "should be ignored");

    SearchConfig config;
    config.indexed_dirs = {root.string()};
    config.enable_plocate_fallback = false;
    config.enable_web_search = false;

    FileIndexStore store(config, tmp / "index.db");
    CHECK_EQ(store.rebuild_index(), 2);

    const auto hits_name = store.search("relatorio");
    CHECK_EQ(hits_name.size(), size_t{1});
    if (!hits_name.empty())
        CHECK_EQ(hits_name[0].name, std::string("relatorio_veleiro.md"));

    const auto hits_content = store.search("Trixie");
    CHECK_EQ(hits_content.size(), size_t{1});
    if (!hits_content.empty())
        CHECK_EQ(hits_content[0].name, std::string("relatorio_veleiro.md"));

    CHECK_EQ(store.search("secret").size(), size_t{0});
}

void test_desktop_parsing_and_engine()
{
    TempDir tmp;
    const fs::path desktop = tmp / "firefox.desktop";
    write_text(desktop,
               "[Desktop Entry]\n"
               "Type=Application\n"
               "Name=Firefox Web Browser\n"
               "Comment=Navegador Web\n"
               "Exec=firefox %u\n"
               "Icon=firefox\n"
               "Categories=Network;WebBrowser;\n"
               "Keywords=browser;internet;web;\n");

    const auto app = parse_desktop_file(desktop, "xdg");
    CHECK(app.has_value());
    if (app) {
        CHECK_EQ(app->name, std::string("Firefox Web Browser"));
        CHECK_EQ(app->source, std::string("xdg"));
    }

    const std::string picture = (tmp / "example.png").string();
    write_text(picture, "picture");
    const std::string gone = (tmp / "old version/example.app.png").string();
    for (const auto& [written, icon] : std::vector<std::pair<std::string, std::string>> {
             {"firefox", "firefox"}, {"firefox.png", "firefox"}, {"Example.SVG", "Example"},
             {"org.example.App", "org.example.App"}, {picture, picture}, {gone, "example.app"}, {"", ""}}) {
        write_text(tmp / "icon.desktop", "[Desktop Entry]\nType=Application\nName=Example\nExec=example\nIcon=" + written + "\n");
        const auto entry = parse_desktop_file(tmp / "icon.desktop", "xdg");
        CHECK(entry.has_value());
        if (entry)
            CHECK_EQ(entry->icon, icon);
    }

    SearchConfig config;
    config.indexed_dirs = {tmp.path().string()};
    config.enable_plocate_fallback = false;
    FileIndexStore index(config, tmp / "idx.db");
    ClipboardStore clipboard(config, tmp / "clip.db");
    UsageStateStore usage(tmp / "state.db");
    clipboard.add_text("sudo apt install ./sample-editor_1.0.0_all.deb");

    SearchEngine engine(config, &index, &clipboard, &usage);
    if (app)
        engine.apps() = {*app};

    const auto calculation = engine.search("12 * 12", "all");
    CHECK(!calculation.empty());
    if (!calculation.empty()) {
        CHECK_EQ(calculation[0].kind, std::string("calc"));
        CHECK_EQ(calculation[0].category, std::string("Best Match"));
    }

    const auto apps_result = engine.search("fire", "apps");
    CHECK(!apps_result.empty());
    if (!apps_result.empty()) {
        CHECK_EQ(apps_result[0].title, std::string("Firefox Web Browser"));
        CHECK_EQ(json_string(row(apps_result[0], "fire"), "suffix"), std::string("fox Web Browser"));
    }

    const auto clip_result = engine.search("sample-editor", "clipboard");
    CHECK_EQ(clip_result.size(), size_t{1});

    const auto action_result = engine.search("bloquear", "actions");
    bool found_lock = false;
    for (const SearchResult& result : action_result)
        found_lock = found_lock || result.title.find("Lock") != std::string::npos;
    CHECK(found_lock);

    // Preserved quirk: an invalid percentage raises inside evaluate_math and the
    // whole query fails, which the controller turns into an empty result list.
    CHECK_THROWS(engine.search("1.2.3% of 5", "all"));

    ActionItem empty_action;
    empty_action.name = "Vazio";
    const auto empty_execution = execute_action(empty_action);
    CHECK_FALSE(empty_execution.first);
    CHECK_EQ(empty_execution.second, std::string("The action has no command."));
}

// An .icns with one 128 px PNG, as in the bundles of real applications.
std::string sample_icns()
{
    using cutefish::ui::Bitmap;
    Bitmap picture(128, 128, Bitmap::Format::Argb32Premultiplied);
    picture.fill(0xff3366ccu);
    const std::string png = picture.encodePng().value();
    const auto number = [](size_t value) {
        std::string bytes;
        for (int shift = 24; shift >= 0; shift -= 8)
            bytes += static_cast<char>((value >> shift) & 0xff);
        return bytes;
    };
    return "icns" + number(png.size() + 16) + "ic07" + number(png.size() + 8) + png;
}

std::string sample_png()
{
    using cutefish::ui::Bitmap;
    Bitmap picture(256, 256, Bitmap::Format::Argb32Premultiplied);
    picture.fill(0xff3366ccu);
    return picture.encodePng().value();
}

void write_bundle(const fs::path& bundle, const std::string& keys)
{
    fs::create_directories(bundle / "Contents" / "Resources");
    write_text(bundle / "Contents" / "Info.plist",
               "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>" + keys + "</dict></plist>\n");
}

void test_reef_bundles()
{
    TempDir tmp;
    const fs::path folder = tmp / "Applications";
    write_bundle(folder / "Sample.app",
                 "<key>CFBundleDisplayName</key><string>Sample</string>"
                 "<key>CFBundleIdentifier</key><string>org.example.sample</string>"
                 "<key>CFBundleShortVersionString</key><string>1.2</string>"
                 "<key>CFBundleIconFile</key><string>App Icon</string>"
                 "<key>LSApplicationCategoryType</key><string>public.app-category.developer-tools</string>"
                 "<key>MDItemKeywords</key><string>Terminal, Shell</string>");
    const fs::path picture = folder / "Sample.app" / "Contents" / "Resources" / "App Icon.icns";
    write_text(picture, sample_icns());
    // An icon outside the bundle, and one that is not a picture.
    write_text(folder / "outside.icns", sample_icns());
    write_bundle(folder / "Outside.app", "<key>CFBundleIconFile</key><string>../../../outside.icns</string>");
    write_bundle(folder / "Broken.app", "<key>CFBundleIconFile</key><string>Broken</string>");
    write_text(folder / "Broken.app" / "Contents" / "Resources" / "Broken.icns", "not a picture");

    std::vector<AppEntry> apps = discover_reef_bundles({folder});
    CHECK_EQ(apps.size(), size_t{3});
    std::ranges::sort(apps, {}, &AppEntry::name);
    if (apps.size() != 3)
        return;
    AppEntry& sample = apps[2];
    CHECK_EQ(sample.name, std::string("Sample"));
    CHECK_EQ(sample.comment, std::string("macOS application · Version 1.2"));
    CHECK_EQ(sample.icon_source, picture.string());
    CHECK(std::ranges::find(sample.categories, "Development") != sample.categories.end());
    CHECK(std::ranges::find(sample.keywords, "Shell") != sample.keywords.end());
    CHECK_EQ(apps[0].comment, std::string("macOS application"));
    CHECK(apps[1].icon_source.empty());

    const fs::path icons = tmp / "app-icons";
    AppIconCache cache(icons);
    const auto wait = [&] {
        for (int i = 0; i < 1000 && !cache.changed(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return cache.changed();
    };
    cache.apply(apps);
    CHECK_EQ(sample.icon, std::string("application-x-executable"));
    CHECK(wait());
    cache.apply(apps);
    const std::string first = sample.icon;
    CHECK(starts_with(first, icons.string()));
    CHECK(path_exists(first));
    // Each size has its file, and the interface takes the smallest that covers it.
    const auto side = [&](double pixels) {
        return cutefish::ui::Bitmap::decodeFile(app_icon_for(first, pixels)).width();
    };
    CHECK_EQ(side(26), 32);
    CHECK_EQ(side(32), 32);
    CHECK_EQ(side(33), 64);
    CHECK_EQ(side(128), 128);
    CHECK_EQ(side(300), 128);
    CHECK_EQ(app_icon_for("firefox", 26), std::string("firefox"));
    CHECK_EQ(app_icon_for("/usr/share/pixmaps/x-128.png", 26), std::string("/usr/share/pixmaps/x-128.png"));
    CHECK_EQ(apps[0].icon, std::string("application-x-executable"));
    CHECK_EQ(apps[1].icon, std::string("application-x-executable"));
    // The broken one is not tried again.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_FALSE(cache.changed());
    struct stat info {};
    CHECK_EQ(::stat(icons.c_str(), &info), 0);
    CHECK_EQ(static_cast<int>(info.st_mode & 0777), 0700);
    CHECK_EQ(::stat(first.c_str(), &info), 0);
    CHECK_EQ(static_cast<int>(info.st_mode & 0777), 0600);

    // An update of the application brings another file, and the old one goes.
    fs::last_write_time(picture, fs::last_write_time(picture) + std::chrono::seconds(5));
    cache.apply(apps);
    CHECK(wait());
    cache.apply(apps);
    CHECK(sample.icon != first);
    CHECK(path_exists(sample.icon));
    CHECK_FALSE(path_exists(first));
    CHECK_FALSE(path_exists(app_icon_for(first, 32)));
}

// The permission is given once, for one file, and only to its owner.
void test_opening_appimages()
{
    TempDir tmp;
    const auto mode = [](const fs::path& path) {
        struct stat info {};
        return ::stat(path.c_str(), &info) == 0 ? info.st_mode & 07777 : 0;
    };
    const fs::path script = tmp / "Script.AppImage";
    write_text(script, "#!/bin/sh\nexit 0\n");
    ::chmod(script.c_str(), 0640);
    const std::string identity = appimage_identity(script).value_or("");
    CHECK_FALSE(identity.empty());
    CHECK(let_owner_run(script, "another") == RunPermission::Changed);
    CHECK_EQ(mode(script), mode_t{0640});
    CHECK(let_owner_run(script, identity) == RunPermission::Granted);
    CHECK_EQ(mode(script), mode_t{0740});
    CHECK_EQ(appimage_identity(script).value_or(""), identity); // the permission is not a change
    CHECK(let_owner_run(tmp / "missing", identity) == RunPermission::Changed);
    fs::create_symlink(script, tmp / "link");
    CHECK_FALSE(appimage_identity(tmp / "link").has_value());
    CHECK(let_owner_run(tmp / "link", identity) == RunPermission::Changed);

    // Only a plain name of a site is shown.
    const auto site = [&](const std::string& address) {
        if (::setxattr(script.c_str(), "user.xdg.origin.url", address.data(), address.size(), 0) != 0)
            return std::string("unsupported");
        return download_site(script);
    };
    CHECK_EQ(download_site(script), std::string());
    if (site("https://Example.org/a/Script.AppImage?x=1") != "unsupported") {
        CHECK_EQ(download_site(script), std::string("example.org"));
        CHECK_EQ(site("https://example.org@example.net/"), std::string());
        CHECK_EQ(site("file:///tmp/a"), std::string());
        CHECK_EQ(site("https://" + std::string(3000, 'a')), std::string());
    }

    // An application that ends with an error right away is reported.
    std::atomic<int> failures{0};
    {
        AppImageLauncher launcher([&](const std::string& name) { failures += name == "Broken" ? 1 : 100; });
        const fs::path broken = tmp / "Broken.AppImage";
        write_text(broken, "#!/bin/sh\nexit 3\n");
        CHECK_FALSE(launcher.launch(broken, "Broken")); // it has no permission
        ::chmod(broken.c_str(), 0700);
        CHECK(launcher.launch(script, "Script"));
        CHECK(launcher.launch(broken, "Broken"));
        for (int i = 0; i < 500 && failures == 0; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK_EQ(failures.load(), 1);

    const fs::path folder = tmp / "Downloads";
    fs::create_directories(folder);
    const fs::path file = folder / "Sample.AppImage";
    write_text(file, search_test::SampleAppImage()
                         .file("a.desktop", "[Desktop Entry]\nType=Application\nName=Sample\nExec=a\n")
                         .build());
    ::chmod(file.c_str(), 0600);
    SearchConfig config;
    config.indexed_dirs = {folder.string()};
    config.enable_plocate_fallback = false;
    config.enable_reef_apps = false;
    FileIndexStore index(config, tmp / "idx.db");
    index.rebuild_index();
    ClipboardStore clipboard(config, tmp / "clip.db");
    UsageStateStore usage(tmp / "state.db");
    SearchEngine engine(config, &index, &clipboard, &usage);
    const auto find = [&] {
        for (int i = 0; i < 1000; ++i) {
            for (const SearchResult& result : engine.search("sample")) {
                if (result.item_id == "app:appimage:" + file.string())
                    return result;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return SearchResult{};
    };
    const auto question = [&](const SearchResult& result) {
        const auto request = engine.appimage_request(result);
        return request ? request->question : "none";
    };
    // What the window does after the user agrees.
    std::atomic<int> closed{0};
    AppImageLauncher launcher([&](const std::string&) { ++closed; });
    const auto agree = [&](const AppImageRequest& request) {
        const auto sent = Json::parse(json_dump_line(request.to_json()));
        return open_appimage(AppImageRequest::from_json(*sent), usage, launcher).first;
    };
    const std::string asked = "PERMISSION";
    SearchResult result = find();
    CHECK_EQ(question(result), std::string("new"));
    CHECK_EQ(engine.activate(result).second, asked); // nobody allowed it
    CHECK_EQ(mode(file), mode_t{0600});
    CHECK(engine.appimage_request(result)->to_json()["site"].isNull());
    CHECK_FALSE(engine.appimage_request(SearchResult{}).has_value());

    // The file that is allowed is the one that was shown.
    const fs::path ran = tmp / "ran";
    const auto replace = [&](const std::string& text) {
        const fs::path fresh = tmp / "fresh";
        write_text(fresh, text);
        ::chmod(fresh.c_str(), 0600);
        fs::rename(fresh, file);
    };
    const AppImageRequest before = *engine.appimage_request(result);
    replace("#!/bin/sh\n: > '" + ran.string() + "'\n");
    CHECK_FALSE(agree(before));
    CHECK_EQ(mode(file), mode_t{0600});
    CHECK(usage.allowed_appimages().empty());

    CHECK(agree(*engine.appimage_request(result)));
    CHECK_EQ(mode(file), mode_t{0700});
    for (int i = 0; i < 500 && !fs::exists(ran); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(fs::exists(ran));
    CHECK_EQ(usage.allowed_appimages().size(), size_t{1});

    // From now on Enter opens it, unless the preference is to ask.
    CHECK_EQ(question(result), std::string());
    CHECK(engine.activate(result).first);
    CHECK_FALSE(engine.activate(result).second == asked);
    config.appimage_action = "ask";
    engine.reload_config(config);
    CHECK_EQ(question(result), std::string("choose"));
    CHECK_EQ(engine.activate(result).second, asked);
    config.appimage_action = "open";
    engine.reload_config(config);

    // Without the permission, changed or forgotten, it asks again.
    ::chmod(file.c_str(), 0600);
    CHECK_EQ(question(result), std::string("new"));
    CHECK_EQ(engine.activate(result).second, asked);
    ::chmod(file.c_str(), 0700);
    CHECK_EQ(question(result), std::string());
    replace("#!/bin/sh\nexit 0\n");
    CHECK_EQ(question(result), std::string("changed"));
    CHECK_EQ(engine.activate(result).second, asked);
    CHECK(agree(*engine.appimage_request(result)));
    CHECK_EQ(question(result), std::string());
    // One is taken out without touching the others or the file.
    usage.allow_appimage("/tmp/other.AppImage", "1:2:3:4");
    usage.forget_appimage(file.string());
    CHECK_EQ(question(result), std::string("new"));
    CHECK_EQ(usage.allowed_appimages().size(), size_t{1});
    CHECK_EQ(mode(file), mode_t{0700});
    usage.forget_appimages();
    CHECK_EQ(question(result), std::string("new"));
    CHECK_EQ(usage.allowed_appimages().size(), size_t{0});
    CHECK_EQ(closed.load(), 0);

    // What the preferences show about one that nobody read, or that is gone.
    CHECK_EQ(known_appimage("/tmp/none/Plain_Tool-v2.10.1-x86_64.AppImage", tmp / "none").name, std::string("Plain Tool"));

    // A value that is not known opens, which is the default.
    CHECK_EQ(SearchConfig().appimage_action, std::string("open"));
}

void test_appimages()
{
    TempDir tmp;
    const fs::path folder = tmp / "Downloads";
    fs::create_directories(folder);
    const std::string icon = "usr/share/icons/hicolor/256x256/apps/sample-editor.png";
    search_test::SampleAppImage sample;
    sample.file("sample-editor.desktop",
                "[Desktop Entry]\nType=Application\nName=Sample Editor\nComment=Edits samples\n"
                "Exec=touch /tmp/never\nIcon=sample-editor\nCategories=Development;\nKeywords=waveform;\n"
                "MimeType=text/plain;\nX-AppImage-Version=1.2\n")
        .file(icon, sample_png())
        .link("sample-editor.png", icon)
        .link(".DirIcon", "sample-editor.png");
    const fs::path editor = folder / "sample_x86-64.AppImage";
    write_text(editor, sample.build());

    // The version and the name of the file, when the shortcut does not say them.
    const fs::path plain = folder / "Plain_Tool-v2.10.1-x86_64.AppImage";
    write_text(plain, search_test::SampleAppImage()
                          .link(".DirIcon", "../../pictures/./icon.png")
                          .file("pictures/icon.png", sample_png())
                          .build());
    // Links in a circle, no icon, and a comment instead of a version.
    const fs::path circle = folder / "circle.appimage";
    write_text(circle, search_test::SampleAppImage()
                           .file("a.desktop", "[Desktop Entry]\nType=Application\nName=Circle\nExec=circle\nComment=Goes round\n")
                           .link(".DirIcon", "other")
                           .link("other", ".DirIcon")
                           .build());
    // Type 1 is recognised, but its contents are not read.
    write_text(folder / "Older.AppImage", search_test::SampleAppImage().build(1));
    // Only the name says that these are AppImages.
    write_text(folder / "Fake.AppImage", "not a program");
    write_text(folder / "Program.AppImage", search_test::SampleAppImage().build(0));
    const fs::path known = folder / "Known.AppImage";
    write_text(known, sample.build());
    fs::create_symlink(known, tmp / "known");

    SearchConfig config;
    config.indexed_dirs = {folder.string()};
    config.enable_plocate_fallback = false;
    config.enable_reef_apps = false;
    FileIndexStore index(config, tmp / "idx.db");
    index.rebuild_index();
    std::vector<std::string> paths = index.appimage_paths();
    CHECK_EQ(paths.size(), size_t{7});
    CHECK_EQ(loose_appimages(tmp.path()).size(), size_t{0});
    CHECK_EQ(loose_appimages(folder).size(), size_t{7});

    AppEntry shortcut;
    shortcut.name = "Known";
    shortcut.exec_cmd = "env LANG=C " + (tmp / "known").string() + " %u";
    paths.push_back(paths.front()); // in the index and in a folder looked at apart
    const std::vector<AppEntry> found = appimage_entries(paths, {shortcut});
    CHECK_EQ(found.size(), size_t{6});

    AppIconCache cache(tmp / "app-icons");
    std::vector<AppEntry> apps = found;
    cache.apply(apps);
    CHECK(apps.empty()); // nothing to show before they are read
    for (int i = 0; i < 1000 && !cache.changed(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    apps = found;
    cache.apply(apps);
    sort_by_name(apps);
    CHECK_EQ(apps.size(), size_t{4});
    if (apps.size() != 4)
        return;
    CHECK_EQ(apps[0].name, std::string("Circle"));
    CHECK_EQ(apps[0].comment, std::string("AppImage · Goes round"));
    CHECK_EQ(apps[0].icon, std::string("application-vnd.appimage"));
    CHECK_EQ(apps[1].name, std::string("Older"));
    CHECK_EQ(apps[1].comment, std::string("AppImage"));
    CHECK_EQ(apps[2].name, std::string("Plain Tool"));
    CHECK_EQ(apps[2].comment, std::string("AppImage · Version 2.10.1"));
    CHECK(path_exists(apps[2].icon));
    CHECK_EQ(apps[3].name, std::string("Sample Editor"));
    CHECK_EQ(apps[3].comment, std::string("AppImage · Version 1.2"));
    CHECK_EQ(cutefish::ui::Bitmap::decodeFile(apps[3].icon).width(), 128);
    CHECK(std::ranges::find(apps[3].categories, "Development") != apps[3].categories.end());
    // What the file says about running it is not used.
    CHECK(apps[3].exec_cmd.empty());
    CHECK(apps[3].mime_types.empty());

    // One result for each AppImage, as an application, and the fake as a file.
    ClipboardStore clipboard(config, tmp / "clip.db");
    UsageStateStore usage(tmp / "state.db");
    SearchEngine engine(config, &index, &clipboard, &usage);
    const auto results = [&](std::string_view query, const fs::path& path) {
        std::string kinds;
        for (const SearchResult& result : engine.search(query)) {
            if (result.item_id == "app:appimage:" + path.string())
                kinds += "app ";
            if (result.item_id == "file:" + path.string())
                kinds += "file ";
        }
        return kinds;
    };
    for (int i = 0; i < 1000 && results("waveform", editor).empty(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK_EQ(results("waveform", editor), std::string("app "));
    CHECK_EQ(results("sample", editor), std::string("app "));
    CHECK_EQ(results("fake", folder / "Fake.AppImage"), std::string("file "));

    // Damaged files end in an error or in an answer, never in a crash.
    const std::string whole = sample.build();
    const fs::path damaged = tmp / "damaged";
    const fs::path output = tmp / "output";
    for (size_t at = 40; at < whole.size(); at += at < 170 ? 5 : whole.size() / 40) {
        for (const bool cut : {false, true}) {
            std::string data = cut ? whole.substr(0, at) : whole;
            if (!cut)
                data[at] = static_cast<char>(data[at] ^ 0xff);
            write_text(damaged, data);
            const int in = ::open(damaged.c_str(), O_RDONLY | O_CLOEXEC);
            const int out = ::open(output.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
            const std::optional<int> code = run_isolated({*env("GALANTIS_SEARCH_THUMBNAILER"), "appimage-icon", "64"}, in, out,
                                                        std::chrono::milliseconds(5000));
            ::close(in);
            ::close(out);
            CHECK(code && (*code == 0 || *code == 1));
        }
    }
}

void test_filter_before_limit_and_preview()
{
    TempDir tmp;
    SearchConfig config;
    config.indexed_dirs = {tmp.path().string()};
    config.enable_plocate_fallback = false;
    FileIndexStore index(config, tmp / "index.db");
    ClipboardStore clipboard(config, tmp / "clips.db");
    UsageStateStore usage(tmp / "usage.db");
    SearchEngine engine(config, &index, &clipboard, &usage);

    for (const char* name : {"reunião.pdf", "reunião.md", "reunião.png", "notas.txt"}) {
        const fs::path path = tmp / name;
        write_text(path, "reunião sobre o Veleiro");
        engine.index_store().upsert_path(path);
    }

    const auto suggestion = engine.search("/PDF");
    CHECK(!suggestion.empty());
    if (!suggestion.empty())
        CHECK_EQ(json_string(row(suggestion[0], ""), "prefix"), std::string("kind:pdf "));

    std::vector<std::string> pdf_titles;
    for (const SearchResult& result : engine.search("kind:pdf reunião"))
        pdf_titles.push_back(result.title);
    CHECK_EQ(pdf_titles.size(), size_t{1});
    if (!pdf_titles.empty())
        CHECK_EQ(pdf_titles[0], std::string("reunião.pdf"));

    std::vector<std::string> image_titles;
    for (const SearchResult& result : engine.search("tipo:imagens"))
        image_titles.push_back(result.title);
    CHECK_EQ(image_titles.size(), size_t{1});
    if (!image_titles.empty())
        CHECK_EQ(image_titles[0], std::string("reunião.png"));

    CHECK_EQ(engine.search("name:reunião").size(), size_t{3});

    const auto text_hits = engine.search("kind:text Veleiro");
    CHECK(!text_hits.empty());
    if (!text_hits.empty()) {
        const std::string body = json_string(preview(text_hits[0]), "body");
        CHECK(body.find("reunião") != std::string::npos);
        std::error_code error;
        fs::remove(json_string(text_hits[0].payload, "path"), error);
        CHECK(json_string(preview(text_hits[0]), "body").find("not available") != std::string::npos);
    }
}

void test_quick_key_and_draft()
{
    TempDir tmp;
    SearchConfig config;
    config.indexed_dirs = {tmp.path().string()};
    config.enable_plocate_fallback = false;
    FileIndexStore index(config, tmp / "index.db");
    ClipboardStore clipboard(config, tmp / "clips.db");
    UsageStateStore usage(tmp / "usage.db");
    SearchEngine engine(config, &index, &clipboard, &usage);

    usage.assign_key("action:lock", "BL");
    CHECK_THROWS(usage.assign_key("action:sleep", "bl"));
    engine.quick_keys() = usage.quick_keys();

    const auto hits = engine.search("bl");
    CHECK_EQ(hits.size(), size_t{1});
    if (!hits.empty()) {
        const Json hit = row(hits[0], "");
        CHECK_EQ(json_string(hit, "alias"), std::string("bl"));
        CHECK_FALSE(hit.contains("params"));
    }
    usage.assign_key("action:lock", "");
    CHECK(usage.quick_keys().empty());
}

// Stands in for galantis-libre-actions: speaks the protocol of docs/ARCHITECTURE.md and
// runs nothing.
class FakeActions
{
public:
    explicit FakeActions(const fs::path& socket)
        : m_server(socket, [this](const Json& request) { return answer(request); })
    {
        m_server.start();
    }

    void set_version(int version) { with([&] { m_version = version; }); }
    void set_name(const std::string& name) { with([&] { m_name = name; }); }
    void set_state(const std::string& state, const std::string& text = "")
    {
        with([&] { m_state = state; m_text = text; });
    }
    std::vector<Json> requests(const std::string& op)
    {
        std::vector<Json> found;
        with([&] {
            for (const Json& request : m_requests)
                if (json_string(request, "op") == op)
                    found.push_back(request);
        });
        return found;
    }

private:
    std::mutex m_mutex;
    std::vector<Json> m_requests;
    int m_version = kActionProtocol;
    std::string m_name = "Enviar e-mail";
    std::string m_state = "done";
    std::string m_text;
    UnixIpcServer m_server; // last: its thread uses the rest

    template <typename Function>
    void with(Function function)
    {
        const std::lock_guard<std::mutex> guard(m_mutex);
        function();
    }

    Json answer(const Json& request)
    {
        const std::lock_guard<std::mutex> guard(m_mutex);
        m_requests.push_back(request);
        Json reply = Json::object({{"v", m_version}, {"ok", true}});
        const std::string op = json_string(request, "op");
        if (op == "list") {
            const auto field = [](const char* id, const char* label, bool required, bool suggest) {
                return Json::object({{"id", id}, {"label", label}, {"prefix", ""},
                                     {"required", required}, {"suggest", suggest}});
            };
            const Json five = Json(Json::Array{field("a", "a", true, false), field("b", "b", true, false),
                                               field("c", "c", true, false), field("d", "d", true, false),
                                               field("e", "e", true, false)});
            reply.insert("actions", Json(Json::Array{
                Json::object({{"id", "action:mail"}, {"name", m_name}, {"icon", "mail-message-new"},
                              {"params", Json(Json::Array{field("body", "mensagem", false, false),
                                                          field("address", "contato", true, true)})}}),
                Json::object({{"id", "custom:1"}, {"name", "Abrir\nprojeto"}, {"icon", "/tmp/x.png"},
                              {"confirm", true}}),
                Json::object({{"id", "action:lock"}, {"name", "Outra tela"}}),
                Json::object({{"id", "Ruim /"}, {"name", "Sem identificador"}}),
                Json::object({{"id", "sem-nome"}}),
                Json::object({{"id", "muitos"}, {"name", "Campos demais"}, {"params", five}}),
                Json("texto solto"),
            }));
        } else if (op == "suggest") {
            reply.insert("items", Json(Json::Array{Json("ana@example.org"), Json(7), Json("  ")}));
        } else {
            if (op == "cancel")
                m_state = "cancelled";
            reply.insert("ok", m_state != "refused");
            reply.insert("state", m_state);
            reply.insert("message", m_text);
        }
        return reply;
    }
};

void test_action_catalog()
{
    TempDir tmp;
    const EnvGuard runtime("XDG_RUNTIME_DIR", tmp.path().string());
    const auto now = std::chrono::seconds(0);
    const auto later = std::chrono::hours(1);
    CHECK_EQ(action_socket_path(), tmp / "galantis-actions.sock");

    // Neither a missing socket nor something else with its name is a service.
    ActionCatalog catalog;
    CHECK_FALSE(catalog.refresh(now));
    write_text(action_socket_path(), "não é um socket");
    CHECK_FALSE(catalog.refresh(now));
    CHECK_FALSE(catalog.available());
    fs::remove(action_socket_path());

    SearchConfig config;
    config.indexed_dirs = {(tmp / "files").string()};
    config.enable_plocate_fallback = false;
    FileIndexStore index(config, tmp / "index.db");
    ClipboardStore clipboard(config, tmp / "clips.db");
    UsageStateStore usage(tmp / "usage.db");
    usage.assign_key("action:mail", "em");
    SearchEngine engine(config, &index, &clipboard, &usage);
    const auto offered = [&](const std::string& id) {
        const auto all = engine.search("", "actions");
        return std::count_if(all.begin(), all.end(), [&](const SearchResult& r) { return r.item_id == id; });
    };
    const auto is_mail = [](const std::vector<SearchResult>& found) {
        return !found.empty() && found[0].item_id == "action:mail";
    };

    // Without the service: only our actions, and the quick key waits, kept.
    CHECK_EQ(offered("action:lock"), 1);
    CHECK_EQ(offered("action:mail"), 0);
    CHECK_FALSE(is_mail(engine.search("em ana@example.org")));
    CHECK_EQ(engine.usage_store().quick_keys().at("action:mail"), std::string("em"));

    {
        FakeActions service(action_socket_path());
        CHECK(catalog.refresh(later)); // seen at once
        CHECK(catalog.available());
        const auto actions = catalog.actions();
        CHECK_EQ(actions.size(), size_t{3}); // the invalid ones are left out
        if (actions.size() == 3) {
            CHECK(actions[0].external);
            CHECK_EQ(actions[0].params.size(), size_t{2});
            CHECK_FALSE(actions[0].params[0].required);
            CHECK_EQ(actions[0].params[1].suggestions, std::vector<std::string>{"ana@example.org"});
            CHECK_EQ(actions[1].name, std::string("Abrir projeto"));
            CHECK_EQ(actions[1].icon, std::string("system-run"));
            CHECK(actions[1].confirm);
        }
        const size_t asked = service.requests("list").size();
        CHECK_FALSE(catalog.refresh(later));
        CHECK_EQ(service.requests("list").size(), asked); // known: does not ask again
        service.set_name("Escrever e-mail");
        CHECK(catalog.refresh(now));

        // The search shows them, with the quick key back. Ours are not replaced.
        const auto hits = engine.search("em ana@example.org");
        CHECK(is_mail(hits));
        if (is_mail(hits)) {
            const Json hit = row(hits[0], "");
            CHECK_EQ(json_string(hit, "argument"), std::string("ana@example.org"));
            CHECK_EQ(hit["params"].toArray().size(), size_t{2});
            CHECK_EQ(hit["params"].toArray()[1]["suggestions"].toArray().size(), size_t{1});
            CHECK_EQ(engine.activate(hits[0]).second, std::string("SERVICE"));
        }
        const auto custom = engine.search("abrir projeto", "actions");
        CHECK(!custom.empty() && json_truthy(row(custom[0], "")["confirm"]));
        CHECK_EQ(offered("action:lock"), 1);
        CHECK_EQ(offered("action:mail"), 1);

        service.set_version(kActionProtocol + 1);
        CHECK(catalog.refresh(now)); // another protocol: as if absent
        CHECK_FALSE(catalog.available());
    }

    // The service stopped: hidden again, on the next search.
    CHECK_FALSE(is_mail(engine.search("em ana@example.org")));
    CHECK_EQ(offered("action:mail"), 0);
}

void test_action_runner()
{
    TempDir tmp;
    const EnvGuard runtime("XDG_RUNTIME_DIR", tmp.path().string());
    using State = ActionUpdate::State;
    std::mutex lock;
    std::condition_variable wake;
    std::vector<ActionUpdate> updates;
    const auto report = [&](const ActionUpdate& update) {
        const std::lock_guard<std::mutex> guard(lock);
        updates.push_back(update);
        wake.notify_all();
    };
    const auto wait_for = [&](size_t count) {
        std::unique_lock<std::mutex> guard(lock);
        return wake.wait_for(guard, std::chrono::seconds(10), [&] { return updates.size() >= count; });
    };
    const Json values = Json::object({{"address", "ana@example.org"}, {"body", "$(id); `id`"}});

    {
        FakeActions service(action_socket_path());
        ActionRunner runner;
        service.set_state("done", "Rascunho aberto");
        const std::string first = runner.run("action:mail", values, report);
        CHECK(wait_for(1));
        CHECK(updates[0].state == State::Done);
        CHECK_EQ(updates[0].message, std::string("Rascunho aberto"));
        const auto runs = service.requests("run");
        CHECK_EQ(runs.size(), size_t{1});
        if (!runs.empty()) {
            CHECK_EQ(json_string(runs[0], "run"), first);
            CHECK_EQ(json_string(runs[0], "action"), std::string("action:mail"));
            CHECK(runs[0]["values"] == values); // passed on as data, untouched
        }

        service.set_state("refused", "Informe o contato.");
        runner.run("action:mail", values, report);
        CHECK(wait_for(2));
        CHECK(updates[1].state == State::Failed);
        CHECK_EQ(updates[1].message, std::string("Informe o contato."));

        // A slow action says so, and can be cancelled.
        service.set_state("running", "Enviando");
        const std::string slow = runner.run("action:mail", values, report);
        CHECK(wait_for(3));
        CHECK(updates[2].state == State::Running);
        CHECK_EQ(updates[2].message, std::string("Enviando"));
        runner.cancel(slow);
        CHECK(wait_for(4));
        CHECK(updates[3].state == State::Cancelled);
        CHECK_EQ(service.requests("cancel").size(), size_t{1});
        CHECK_EQ(service.requests("run").size(), size_t{3}); // never sent twice

        // Closing the search does not wait for the action, nor cancels it.
        service.set_state("running");
        runner.run("action:mail", values, report);
    }
    CHECK_EQ(updates.size(), size_t{4});

    // The service went away.
    ActionRunner runner;
    runner.run("action:mail", values, report);
    CHECK(wait_for(5));
    CHECK(updates[4].state == State::Failed);
    CHECK(updates[4].message.find("actions service") != std::string::npos);
}

void test_grouping_ranking_and_settings()
{
    TempDir tmp;
    SearchConfig config;
    config.indexed_dirs = {tmp.path().string()};
    config.enable_plocate_fallback = false;
    FileIndexStore index(config, tmp / "index.db");
    ClipboardStore clipboard(config, tmp / "clips.db");
    UsageStateStore usage(tmp / "usage.db");
    SearchEngine engine(config, &index, &clipboard, &usage);

    std::vector<AppEntry> apps;
    for (int i = 0; i < 7; ++i) {
        AppEntry app;
        app.app_id = std::to_string(i);
        app.name = "Editor " + std::to_string(i);
        app.desktop_path = "/" + std::to_string(i) + ".desktop";
        app.categories = i < 6 ? std::vector<std::string>{"Office"}
                               : std::vector<std::string>{"Settings"};
        app.is_settings = i == 6;
        apps.push_back(std::move(app));
    }
    engine.apps() = apps;

    usage.record_use("app:4", "Aplicativos");
    const auto catalog = engine.search("", "apps");
    const auto groups = browse_sections(app_payloads(catalog));
    CHECK(!groups.empty());
    if (!groups.empty()) {
        CHECK(!groups[0].items.empty());
        if (!groups[0].items.empty())
            CHECK_EQ(catalog[groups[0].items[0]].title, std::string("Editor 4"));
    }
    CHECK(groups.size() >= 2);
    if (groups.size() >= 2)
        CHECK_EQ(groups[1].title, std::string("Productivity"));

    std::vector<size_t> grouped;
    for (size_t g = 1; g < groups.size(); ++g) {
        for (const size_t item : groups[g].items)
            grouped.push_back(item);
    }
    std::sort(grouped.begin(), grouped.end());
    CHECK_EQ(grouped.size(), size_t{7});
    if (grouped.size() == 7) {
        for (size_t i = 0; i < grouped.size(); ++i)
            CHECK_EQ(grouped[i], i);
    }

    const auto settings = engine.search("editor", "settings");
    CHECK_EQ(settings.size(), size_t{1});
    if (!settings.empty())
        CHECK_EQ(settings[0].title, std::string("Editor 6"));
    engine.remember_choice("editor", settings[0]);

    const auto preferred = engine.search("EDITOR", "apps");
    CHECK(!preferred.empty());
    if (!preferred.empty())
        CHECK_EQ(preferred[0].title, std::string("Editor 6"));

    CHECK_EQ(keys_of(contextual_filters(settings)),
             (std::vector<std::string>{"all", "settings", "apps"}));
}

void test_file_context()
{
    TempDir tmp;
    SearchConfig config;
    config.indexed_dirs = {tmp.path().string()};
    config.enable_plocate_fallback = false;
    FileIndexStore index(config, tmp / "index.db");
    ClipboardStore clipboard(config, tmp / "clips.db");
    UsageStateStore usage(tmp / "usage.db");
    SearchEngine engine(config, &index, &clipboard, &usage);

    for (const char* name : {"relatorio.pdf", "relatorio.png"}) {
        const fs::path path = tmp / name;
        write_text(path, "");
        engine.index_store().upsert_path(path);
    }
    const auto hits = engine.search("relatorio", "files");
    const Json filters = contextual_filters(hits);
    CHECK(has_key(filters, "all"));
    CHECK(has_key(filters, "files"));
    CHECK(has_key(filters, "images"));
    CHECK(has_key(filters, "pdf"));
    CHECK_EQ(filters.toArray().size(), size_t{4});

    std::vector<std::string> image_titles;
    for (const SearchResult& result : engine.search("relatorio", "images"))
        image_titles.push_back(result.title);
    CHECK_EQ(image_titles.size(), size_t{1});
    if (!image_titles.empty())
        CHECK_EQ(image_titles[0], std::string("relatorio.png"));

    AppEntry agenda;
    agenda.app_id = "a";
    agenda.name = "Agenda";
    AppEntry preview_app;
    preview_app.app_id = "p";
    preview_app.name = "Prévia";
    preview_app.mime_types = {"application/pdf"};
    engine.apps() = {agenda, preview_app};

    const auto empty = engine.search("", "apps");
    CHECK(!empty.empty());
    if (!empty.empty())
        CHECK_EQ(empty[0].title, std::string("Agenda"));

    for (const SearchResult& result : hits) {
        if (ends_with(result.title, ".pdf")) {
            engine.remember_choice("relatorio", result);
            break;
        }
    }
    const auto after = engine.search("", "apps");
    CHECK(!after.empty());
    if (!after.empty())
        CHECK_EQ(after[0].title, std::string("Prévia"));
}

void test_suggestions_follow_usage_period()
{
    TempDir tmp;
    UsageStateStore usage(tmp / "usage.db");
    const double morning = local_hour(2026, 2, 10, 8);
    const double evening = local_hour(2026, 2, 10, 19);
    usage.record_use("app:morning", "Aplicativos", morning);
    usage.record_use("app:evening", "Aplicativos", evening);

    const auto night = usage.get_frecency_scores(true, evening);
    CHECK(night.at("app:evening") > night.at("app:morning"));
    const auto day = usage.get_frecency_scores(true, morning);
    CHECK(day.at("app:morning") > day.at("app:evening"));
}

void test_uri_and_helpers()
{
    CHECK_EQ(parse_search_uri("other://search?q=notas&mode=files").second, std::string("files"));
    const auto [query, mode] = parse_search_uri(std::string(kPackage) + "://search?q=notas&mode=files");
    CHECK_EQ(query, std::string("notas"));
    CHECK_EQ(mode, std::string("files"));

    const auto word = parse_define_query("define kernel");
    CHECK(word.has_value());
    if (word)
        CHECK_EQ(*word, std::string("kernel"));

    const auto url = is_direct_url("debian.org");
    CHECK(url.has_value());
    if (url)
        CHECK_EQ(*url, std::string("https://debian.org"));

    CHECK(fuzzy_score("spot", "Spotify") > 80.0);
}

void test_default_indexed_dirs_and_recent_files()
{
    TempDir tmp;
    const fs::path xdg_cfg = tmp / "cfg";
    const fs::path xdg_data = tmp / "data";
    const fs::path fake_home = tmp / "home";
    const fs::path docs = fake_home / "Documentos";
    const fs::path dl = fake_home / "Downloads";
    fs::create_directories(xdg_cfg);
    fs::create_directories(xdg_data);
    fs::create_directories(docs);
    fs::create_directories(dl);

    const char* prev_cfg = std::getenv("XDG_CONFIG_HOME");
    const char* prev_data = std::getenv("XDG_DATA_HOME");
    const char* prev_home = std::getenv("HOME");
    const std::string saved_cfg = prev_cfg ? prev_cfg : "";
    const std::string saved_data = prev_data ? prev_data : "";
    const std::string saved_home = prev_home ? prev_home : "";
    auto restore = [&] {
        if (prev_cfg) ::setenv("XDG_CONFIG_HOME", saved_cfg.c_str(), 1); else ::unsetenv("XDG_CONFIG_HOME");
        if (prev_data) ::setenv("XDG_DATA_HOME", saved_data.c_str(), 1); else ::unsetenv("XDG_DATA_HOME");
        if (prev_home) ::setenv("HOME", saved_home.c_str(), 1); else ::unsetenv("HOME");
    };

    ::setenv("XDG_CONFIG_HOME", xdg_cfg.c_str(), 1);
    ::setenv("XDG_DATA_HOME", xdg_data.c_str(), 1); // no recently-used.xbel here
    // home_directory() caches HOME once per process, so use absolute paths for
    // the temporary dirs and "$HOME" for the disabled entry.
    write_text(xdg_cfg / "user-dirs.dirs",
               "XDG_DOCUMENTS_DIR=\"" + docs.string() + "\"\n"
               "XDG_DOWNLOAD_DIR=\"" + dl.string() + "\"\n"
               "XDG_MUSIC_DIR=\"$HOME\"\n");

    const fs::path cfg_empty = tmp / "config_empty.json";
    write_text(cfg_empty, "{\"indexed_dirs\": []}\n");
    const SearchConfig loaded_empty = SearchConfig::load(cfg_empty);
    CHECK_EQ(loaded_empty.indexed_dirs, (std::vector<std::string>{docs.string(), dl.string()}));

    const fs::path cfg_missing = tmp / "config_missing.json";
    write_text(cfg_missing, "{}\n");
    const SearchConfig loaded_missing = SearchConfig::load(cfg_missing);
    CHECK_EQ(loaded_missing.indexed_dirs, (std::vector<std::string>{docs.string(), dl.string()}));

    // Populate index from default XDG dirs and verify Files mode without query
    // returns indexed files newest-first even when recently-used.xbel is absent.
    const fs::path old_file = docs / "antigo.txt";
    const fs::path new_file = dl / "recente.txt";
    write_text(old_file, "um");
    write_text(new_file, "dois");
    const auto now = fs::file_time_type::clock::now();
    fs::last_write_time(old_file, now - std::chrono::hours(2));
    fs::last_write_time(new_file, now);

    SearchConfig cfg = loaded_empty;
    cfg.enable_plocate_fallback = false;
    FileIndexStore index(cfg, tmp / "recent_index.db");
    index.rebuild_index();
    ClipboardStore clipboard(cfg, tmp / "recent_clip.db");
    UsageStateStore usage(tmp / "recent_usage.db");
    SearchEngine engine(cfg, &index, &clipboard, &usage);

    const auto recent = engine.search("", "files");
    CHECK_EQ(recent.size(), size_t{2});
    if (recent.size() == 2) {
        CHECK_EQ(recent[0].title, std::string("recente.txt"));
        CHECK_EQ(recent[1].title, std::string("antigo.txt"));
    }

    restore();
}

void test_prefix_search_returns_most_recent()
{
    TempDir tmp;
    const fs::path docs = tmp / "docs";
    fs::create_directories(docs);
    const auto now = fs::file_time_type::clock::now();
    for (int i = 0; i < 500; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "ta_%03d.txt", i);
        const fs::path p = docs / name;
        write_text(p, "old");
        fs::last_write_time(p, now - std::chrono::hours(2) + std::chrono::seconds(i));
    }
    const fs::path newest = docs / "tzzz_recente.txt";
    write_text(newest, "new");
    fs::last_write_time(newest, now);

    SearchConfig cfg;
    cfg.indexed_dirs = {docs.string()};
    cfg.enable_plocate_fallback = false;
    cfg.index_file_contents = false;
    FileIndexStore store(cfg, tmp / "prefix_index.db");
    store.rebuild_index();

    const auto hits = store.search("t", 10);
    CHECK_EQ(hits.size(), size_t{10});
    if (!hits.empty()) {
        CHECK_EQ(hits[0].name, std::string("tzzz_recente.txt"));
        for (size_t i = 1; i < hits.size(); ++i)
            CHECK(hits[i - 1].mtime >= hits[i].mtime);
    }

    const auto name_hits = store.search("t", 10, false, {}, true);
    CHECK_EQ(name_hits.size(), size_t{10});
    if (!name_hits.empty())
        CHECK_EQ(name_hits[0].name, std::string("tzzz_recente.txt"));
}

void test_unix_ipc_roundtrip()
{
    TempDir tmp;
    const fs::path path = tmp / "test.sock";
    UnixIpcServer server(path, [](const Json& request) {
        Json reply = Json::object();
        reply.insert("ok", true);
        reply.insert("echo", request.contains("cmd") ? request["cmd"] : Json());
        return reply;
    });
    server.start();
    const auto reply = send_ipc_message(path, Json::object({{"cmd", "toggle"}}), 2.0);
    server.stop();

    CHECK(reply.has_value());
    if (reply) {
        CHECK(json_truthy((*reply)["ok"]));
        CHECK_EQ(json_string(*reply, "echo"), std::string("toggle"));
    }
}

void test_ipc_limits_and_permissions()
{
    TempDir tmp;
    const fs::path path = tmp / "limits.sock";
    std::atomic<int> handled{0};
    UnixIpcServer server(path, [&](const Json& request) {
        ++handled;
        Json reply = Json::object();
        reply.insert("size", static_cast<double>(json_string(request, "text").size()));
        return reply;
    });
    server.start();

    struct stat info {};
    CHECK(::stat(path.c_str(), &info) == 0);
    CHECK_EQ(static_cast<int>(info.st_mode & 0777), 0600);

    const auto large = send_ipc_message(path, Json::object({{"text", std::string(500000, 'a')}}), 2.0);
    CHECK(large.has_value());
    CHECK_EQ(handled.load(), 1);

    // Above the limit: dropped without reaching the handler, and the server
    // keeps answering.
    const auto refused = send_ipc_message(
        path, Json::object({{"text", std::string(kMaxIpcRequest + 1, 'a')}}), 2.0);
    CHECK(!refused || !refused->contains("size"));
    CHECK_EQ(handled.load(), 1);
    CHECK(send_ipc_message(path, Json::object({{"text", "ok"}}), 2.0).has_value());
    server.stop();
}

void test_private_storage()
{
    TempDir tmp;
    const fs::path directory = tmp / "own";
    fs::create_directories(directory);
    ::chmod(directory.c_str(), 0755);
    CHECK(make_private_dir(directory));
    struct stat info {};
    CHECK(::stat(directory.c_str(), &info) == 0);
    CHECK_EQ(static_cast<int>(info.st_mode & 0777), 0700);

    const fs::path file = directory / "old.db";
    std::ofstream(file) << "";
    ::chmod(file.c_str(), 0644);
    make_file_private(file);
    CHECK(::stat(file.c_str(), &info) == 0);
    CHECK_EQ(static_cast<int>(info.st_mode & 0777), 0600);

    // A link is left alone: it could point at a file that is not ours.
    const fs::path target = tmp / "target";
    std::ofstream(target) << "x";
    ::chmod(target.c_str(), 0644);
    fs::create_symlink(target, directory / "link");
    make_file_private(directory / "link");
    CHECK(::stat(target.c_str(), &info) == 0);
    CHECK_EQ(static_cast<int>(info.st_mode & 0777), 0644);

    const mode_t previous = ::umask(0);
    {
        ClipboardStore store(SearchConfig{}, directory / "clipboard.db");
        store.add_text("texto");
        for (const auto& entry : fs::directory_iterator(directory)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind("clipboard.db", 0) != 0)
                continue;
            CHECK(::stat(entry.path().c_str(), &info) == 0);
            CHECK_EQ(static_cast<int>(info.st_mode & 0777), 0600);
        }
    }
    ::umask(previous);
}

void test_history_skips_passwords()
{
    TempDir tmp;
    const std::string plain(64, 'a');
    const std::string secret(64, 'b');
    write_text(tmp / "index.json",
               "[{\"kind\":0,\"key\":\"" + plain + "\",\"text\":\"um\"},"
               "{\"kind\":0,\"key\":\"" + secret + "\",\"text\":\"dois\"}]");
    write_text(tmp / plain, "text/plain\n2\num");
    write_text(tmp / secret, "text/plain\n4\ndoisx-kde-passwordManagerHint\n6\nsecret");
    const auto entries = system_clipboard_history("", 10, tmp.path());
    CHECK_EQ(entries.size(), size_t{1});
    if (!entries.empty())
        CHECK_EQ(entries.front().content, std::string("um"));
}

// Where the search opens, from a file that may say anything.
void test_position_settings()
{
    TempDir tmp;
    const fs::path file = tmp / "config.json";
    SearchConfig config;
    CHECK_EQ(config.position_mode, std::string("grid"));
    CHECK(config.position_remember && config.morph_sounds);
    config.position_mode = "free";
    config.position_x = 0.3125;
    config.position_y = 1;
    config.position_screen = "HDMI-A-1";
    config.position_remember = false;
    config.morph_sounds = false;
    config.save(file);
    const SearchConfig read = SearchConfig::load(file);
    CHECK_EQ(read.position_mode, std::string("free"));
    CHECK_EQ(read.position_x, 0.3125);
    CHECK_EQ(read.position_y, 1.0);
    CHECK_EQ(read.position_screen, std::string("HDMI-A-1"));
    CHECK_FALSE(read.position_remember);
    CHECK_FALSE(read.morph_sounds);
    write_text(file, R"({"position_mode":"moon","position_x":-4,"position_y":"low","position_remember":3,"position_screen":")"
                         + std::string(300, 'a') + "\"}");
    const SearchConfig odd = SearchConfig::load(file);
    CHECK_EQ(odd.position_mode, std::string("grid"));
    CHECK_EQ(odd.position_x, 0.0);
    CHECK_EQ(odd.position_y, SearchConfig::kDefaultPositionY);
    CHECK(odd.position_screen.empty() && odd.position_remember);
}

void test_wallpaper_light()
{
    // The settings of the system, with what they escape.
    CHECK_EQ(parse_wallpaper("").path, std::string("/usr/share/backgrounds/cutefishos/default.jpg"));
    CHECK_EQ(parse_wallpaper("[Appearance]\nWallpaper=/a/Praia ver\\xe3o.jpg\n").path, std::string("/a/Praia verão.jpg"));
    CHECK_EQ(parse_wallpaper("[Appearance]\nWallpaper=file:///a/b%20c.png\n").path, std::string("/a/b c.png"));
    CHECK_EQ(parse_wallpaper("[Appearance]\nWallpaper=../b.png\n").path, std::string("/usr/share/backgrounds/cutefishos/default.jpg"));
    const Wallpaper plain = parse_wallpaper("[Appearance]\nBackgroundType=1\nBackgroundColor=#ff102030\n");
    CHECK(plain.path.empty());
    CHECK_EQ(int(plain.colour[2]), 0x30);

    // What the service of the system says.
    CHECK_EQ(wallpaper_of("/a/b c.png", 0, "#000000").path, std::string("/a/b c.png"));
    CHECK_EQ(wallpaper_of("file:///a/b%20c.png", 0, "").path, std::string("/a/b c.png"));
    CHECK_EQ(wallpaper_of("b.png", 0, "").path, std::string("/usr/share/backgrounds/cutefishos/default.jpg"));
    CHECK_EQ(wallpaper_of("/" + std::string(5000, 'a'), 0, "").path, std::string("/usr/share/backgrounds/cutefishos/default.jpg"));
    CHECK(wallpaper_of("/a.png", 1, "#102030") == plain);
    CHECK_EQ(int(wallpaper_of("/a.png", 1, "red").colour[0]), 0);

    // Each side has its colour, at full brightness. Without colour, white.
    std::vector<uint32_t> pixels(90 * 60);
    for (size_t i = 0; i < pixels.size(); ++i)
        pixels[i] = i % 90 < 36 ? 0xff602020 : i % 90 < 63 ? 0xff202020 : 0xff202060;
    const WallpaperLight light = light_of(pixels.data(), 90, 60);
    CHECK(light[0][0] > 0.99f && light[0][2] < 0.6f);
    CHECK(light[1][0] > 0.99f && light[1][1] > 0.99f && light[1][2] > 0.99f);
    CHECK(light[2][2] > 0.99f && light[2][0] < 0.6f);
    const uint32_t black = 0xff000000;
    CHECK(light_of(&black, 1, 1)[0][1] > 0.99f);

    // The picture is read by the thumbnailer, once.
    const fs::path picture = config_dir().parent_path() / "wall.png";
    const Wallpaper wall{picture.string()};
    CHECK_FALSE(known_wallpaper_light(wall).has_value());
    CHECK_FALSE(read_wallpaper_light(wall).has_value());
    write_file(picture, "not a picture");
    CHECK_FALSE(read_wallpaper_light(wall).has_value());
    cutefish::ui::Bitmap painted(64, 64, cutefish::ui::Bitmap::Format::Argb32Premultiplied);
    painted.fill(0xffc02020);
    write_file(picture, *painted.encodePng());
    const auto read = read_wallpaper_light(wall);
    CHECK(read.has_value());
    CHECK(read && (*read)[1][0] > 0.99f && (*read)[1][1] < 0.6f);
    CHECK(known_wallpaper_light(wall).has_value());
    CHECK_EQ(int(fs::status(cache_dir() / "wallpaper-light.json").permissions()), 0600);
    // Another picture, and something else in the cache.
    write_file(picture, *painted.encodePng() + " ");
    CHECK_FALSE(known_wallpaper_light(wall).has_value());
    write_file(cache_dir() / "wallpaper-light.json", "[1,2");
    CHECK_FALSE(known_wallpaper_light(wall).has_value());
    fs::remove(picture);
}

void test_thumbnailer_refuses_bad_files()
{
    TempDir tmp;
    SearchConfig cfg;
    cfg.indexed_dirs = {tmp.path().string()};
    cfg.excluded_paths.clear();
    write_text(tmp / "broken.png", "isto não é uma imagem");
    write_text(tmp / "broken.pdf", "%PDF-1.7 isto não é um documento");
    const fs::path cache = tmp / "thumbs";
    CHECK(!generate_thumbnail((tmp / "broken.png").string(), cfg, cache).has_value());
    CHECK(!generate_thumbnail((tmp / "broken.pdf").string(), cfg, cache).has_value());
    CHECK(fs::is_empty(cache)); // no partial file is left behind
}

void test_preview_worker()
{
    TempDir tmp;
    const EnvGuard runtime("XDG_RUNTIME_DIR", tmp.path().string());
    // 3x2 BMP, red.
    std::string bmp("BM\x4e\0\0\0\0\0\0\0\x36\0\0\0\x28\0\0\0\3\0\0\0\2\0\0\0\1\0\x18\0", 30);
    bmp.resize(54, '\0');
    for (int row = 0; row < 2; ++row)
        bmp += std::string("\0\0\xff\0\0\xff\0\0\xff\0\0\0", 12);
    write_text(tmp / "ok.bmp", bmp);
    write_text(tmp / "broken.bmp", "BM");
    write_text(tmp / "nota.txt", "linha um\nlinha dois");
    write_text(tmp / "binario.txt", std::string("a\0b", 3));

    std::mutex lock;
    std::condition_variable wake;
    std::vector<Json> replies;
    const auto wait_for = [&](size_t count) {
        std::unique_lock<std::mutex> guard(lock);
        return wake.wait_for(guard, std::chrono::seconds(10), [&] { return replies.size() >= count; });
    };
    const auto file = [&](const char* name, const char* mime) {
        SearchResult result;
        result.kind = "file";
        result.payload = Json::object({{"path", (tmp / name).string()}, {"mime", mime}});
        return result;
    };
    const auto request = [](int index) {
        return Json::object({{"id", 7}, {"index", index}, {"width", 592}, {"height", 244}});
    };
    {
        PreviewWorker worker([&](const Json& reply) {
            const std::lock_guard<std::mutex> guard(lock);
            replies.push_back(reply);
            wake.notify_one();
        });
        worker.show(file("nota.txt", "text/plain"), request(0));
        CHECK(wait_for(1));
        CHECK_EQ(json_string(replies[0], "body"), std::string("linha um\nlinha dois"));

        worker.show(file("ok.bmp", "image/bmp"), request(1));
        CHECK(wait_for(3));
        CHECK(json_truthy(replies[1]["image"]));
        CHECK_EQ(json_string(replies[2], "op"), std::string("preview_pixels"));
        CHECK_EQ(replies[2]["index"].toInt(), int64_t{1});
        const auto pixels = read_file(json_string(replies[2], "file"));
        CHECK(pixels.has_value());
        CHECK(starts_with(*pixels, "CSP1"));

        worker.show(file("broken.bmp", "image/bmp"), request(2));
        CHECK(wait_for(5));
        CHECK(json_string(replies[4], "body").find("This image could not be shown") == 0);

        worker.show(file("binario.txt", "text/plain"), request(3));
        CHECK(wait_for(6));
        CHECK(json_string(replies[5], "body").find("text/plain") == 0);

        // Fast arrow keys: the last request always gets its answer.
        for (int i = 10; i < 30; ++i)
            worker.show(file("ok.bmp", "image/bmp"), request(i));
        std::unique_lock<std::mutex> guard(lock);
        CHECK(wake.wait_for(guard, std::chrono::seconds(10), [&] {
            return replies.back()["index"].toInt() == 29 && json_string(replies.back(), "op") == "preview_pixels";
        }));
    }
    for (const auto& entry : fs::directory_iterator(tmp.path())) // nothing is left behind
        CHECK(!starts_with(entry.path().filename().string(), kPreviewPrefix));
}

void test_daemon_stops_during_reindex()
{
    TempDir tmp;
    const EnvGuard config_env("XDG_CONFIG_HOME", (tmp / "config").string());
    const EnvGuard data_env("XDG_DATA_HOME", (tmp / "data").string());
    const EnvGuard cache_env("XDG_CACHE_HOME", (tmp / "cache").string());
    const EnvGuard runtime("XDG_RUNTIME_DIR", tmp.path().string());
    const fs::path docs = tmp / "docs";
    fs::create_directories(docs);
    for (int i = 0; i < 400; ++i)
        write_text(docs / ("nota" + std::to_string(i) + ".txt"), "texto");
    SearchConfig config;
    config.indexed_dirs = {docs.string()};
    config.save();
    CHECK(starts_with(index_db_file().string(), tmp.path().string()));

    for (int round = 0; round < 3; ++round) {
        SearchDaemon daemon;
        std::thread runner([&] { daemon.run(); });
        const Json request = Json::object({{"cmd", "reindex"}});
        for (int attempt = 0; attempt < 200; ++attempt) {
            if (send_ipc_message(daemon_socket_path(), request, 2.0))
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(send_ipc_message(daemon_socket_path(), request, 2.0).has_value());
        daemon.stop();
        runner.join();
    }
    CHECK(!path_exists(daemon_socket_path()));
}

void test_run_capture_output_limit()
{
    const auto start = std::chrono::steady_clock::now();
    const auto output = run_capture({"yes"}, std::chrono::milliseconds(10000), {}, 1u << 20);
    CHECK(!output.has_value());
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
}

void test_config_validation_backup_and_actions()
{
    TempDir tmp;
    const fs::path docs = tmp / "docs";
    fs::create_directories(docs);
    const fs::path cfg_path = tmp / "config.json";

    // Legacy keys are ignored cleanly and invalid numbers/URLs are clamped/reset.
    write_text(cfg_path,
               "{\n"
               "  \"surface_effect\": \"solid\",\n"
               "  \"language\": \"en\",\n"
               "  \"show_preview_pane\": true,\n"
               "  \"window_width\": 999,\n"
               "  \"window_height\": 99,\n"
               "  \"max_results_per_category\": -5,\n"
               "  \"max_content_file_kb\": 99999,\n"
               "  \"max_indexed_files\": -10,\n"
               "  \"max_clipboard_items\": 2,\n"
               "  \"web_search_url\": \"javascript:alert(1)\",\n"
               "  \"theme\": \"neon\",\n"
               "  \"apps_view_mode\": \"cards\",\n"
               "  \"indexed_dirs\": [\"" + docs.string() + "\"]\n"
               "}\n");
    const SearchConfig loaded = SearchConfig::load(cfg_path);
    CHECK_EQ(loaded.max_results_per_category, SearchConfig::kMinResultsPerCategory);
    CHECK_EQ(loaded.max_content_file_kb, SearchConfig::kMaxContentFileKb);
    CHECK_EQ(loaded.max_indexed_files, SearchConfig::kMinIndexedFiles);
    CHECK_EQ(loaded.max_clipboard_items, SearchConfig::kMinClipboardItems);
    CHECK_EQ(loaded.web_search_url, std::string(SearchConfig::kDefaultWebSearchUrl));
    CHECK_EQ(loaded.theme, std::string("auto"));
    CHECK_EQ(loaded.apps_view_mode, std::string("grid"));

    // Invalid config refuses to save and keeps existing file intact.
    SearchConfig bad = loaded;
    bad.web_search_url = "ftp://example.com/search?q={query}";
    CHECK(!bad.validate().empty());
    CHECK_THROWS(bad.save(cfg_path));
    bad.web_search_url = "https://example.com/search";
    CHECK(!bad.validate().empty());
    bad.web_search_url = SearchConfig::kDefaultWebSearchUrl;
    bad.max_results_per_category = -1;
    CHECK(!bad.validate().empty());
    bad.max_results_per_category = 8;
    bad.excluded_extensions = {"log"};
    CHECK(!bad.validate().empty());
    bad.excluded_extensions = {".log"};
    CHECK(bad.validate().empty());

    // Atomic save creates `.bak` containing the previous valid JSON and sets 0600.
    bad.save(cfg_path);
    const fs::path bak_path = tmp / "config.json.bak";
    CHECK(SearchConfig::has_valid_backup(cfg_path));
    const auto saved_text = read_file(cfg_path);
    CHECK(saved_text.has_value());
    if (saved_text)
        CHECK(saved_text->find("surface_effect") == std::string::npos);
    const auto perms = static_cast<unsigned>(fs::status(cfg_path).permissions() & fs::perms::mask);
    CHECK_EQ(perms, static_cast<unsigned>(fs::perms::owner_read | fs::perms::owner_write));

    // Corrupt detection and recovery from `.bak`.
    write_text(cfg_path, "{invalid json");
    CHECK(SearchConfig::is_corrupt_json(cfg_path));
    CHECK(SearchConfig::restore_backup(cfg_path));
    CHECK(!SearchConfig::is_corrupt_json(cfg_path));
}

void test_native_clipboard_prune_and_state_clear()
{
    TempDir tmp;
    const fs::path clip_dir = tmp / "clip";
    fs::create_directories(clip_dir);
    const std::string k1(64, 'a');
    const std::string k2(64, 'b');
    const std::string k3(64, 'c');
    write_text(clip_dir / k1, "text/plain\n3\nold");
    write_text(clip_dir / k2, "text/plain\n3\nmid");
    write_text(clip_dir / k3, "text/plain\n3\nnew");
    Json index = Json(Json::Array{
        Json::object({{"key", k1}, {"kind", 0}, {"copied", 100}, {"text", "old"}}),
        Json::object({{"key", k3}, {"kind", 0}, {"copied", 300}, {"text", "new"}}),
        Json::object({{"key", k2}, {"kind", 0}, {"copied", 200}, {"text", "mid"}}),
    });
    write_text(clip_dir / "index.json", json_dump_line(index));

    CHECK(native_history_active(clip_dir));
    CHECK_EQ(native_history_count(clip_dir), size_t{3});
    const size_t removed = prune_native_history(2, clip_dir);
    CHECK_EQ(removed, size_t{1});
    CHECK_EQ(native_history_count(clip_dir), size_t{2});
    CHECK(!path_exists(clip_dir / k1));
    CHECK(path_exists(clip_dir / k2));
    CHECK(path_exists(clip_dir / k3));
    const auto remaining = system_clipboard_history("", 10, clip_dir);
    CHECK_EQ(remaining.size(), size_t{2});
    if (remaining.size() == 2) {
        CHECK_EQ(remaining[0].content, std::string("new"));
        CHECK_EQ(remaining[1].content, std::string("mid"));
    }

    // clear_frecency and clear_search_history preserve quick_keys.
    UsageStateStore usage(tmp / "state.db");
    usage.assign_key("action:mail", "em");
    usage.record_use("app:test", "Aplicativos");
    usage.record_query("relatorio 2026");
    CHECK(!usage.get_frecency_scores(true).empty());
    CHECK_EQ(usage.get_recent_queries(5).size(), size_t{1});

    usage.clear_search_history();
    CHECK(usage.get_recent_queries(5).empty());
    CHECK(!usage.get_frecency_scores(true).empty());

    usage.clear_frecency();
    CHECK(usage.get_frecency_scores(true).empty());
    CHECK_EQ(usage.quick_keys().at("action:mail"), std::string("em"));
}

// Removing the package undoes only the shortcuts the search created.
void test_created_shortcuts()
{
    const auto entry = [](const char* slot, std::string command, const char* title) {
        return Json::object({{"name", slot}, {"custom", Json::object({{"command", std::move(command)}, {"name", title}})}});
    };
    const Json actions(Json::Array{
        entry("custom-0", kShortcutCommand, kProductName),
        entry("custom-1", kShortcutCommand, "My key"),
        entry("custom-2", std::string(kProgram) + " --settings", kProductName),
        entry("custom-3", "/usr/bin/other", kProductName),
        Json::object({{"name", "lock-screen"}, {"accelerators", Json(Json::Array{})}}),
        Json("invalid"),
    });
    CHECK(created_shortcut_slots(actions) == (std::vector<std::string>{"custom-0"}));
    CHECK(created_shortcut_slots(Json::object()).empty());
}

// The keys of the previous name, from the compositor or from the saved copy.
void test_legacy_shortcut()
{
    const auto parse = [](const char* text) { return find_legacy_shortcut(Json::parse(text).value_or(Json())); };
    const auto found = parse(R"([
        {"name": "custom-0", "custom": {"command": "/usr/bin/other", "name": "x"}, "accelerators": [{"keysym": 97, "modifiers": 8}]},
        {"name": "custom-1", "custom": {"command": "/usr/bin/cutefish-search --toggle", "name": "Busca"},
         "accelerators": [{"keycode": 33, "keysym": 102, "modifiers": 10}, {"keycode": -1, "keysym": 0, "modifiers": 99}]}
    ])");
    CHECK(found.has_value());
    if (found) {
        CHECK_EQ(found->title, std::string(kProductName));
        CHECK_EQ(found->keys.size(), size_t{1});
        CHECK_EQ(found->keys.front().keycode, 33);
        CHECK_EQ(found->keys.front().keysym, uint32_t{102});
        CHECK_EQ(found->keys.front().modifiers, 10);
    }
    const auto named = parse(R"([{"custom": {"command": "/usr/bin/cutefish-search --toggle", "name": "My key"},
        "accelerators": [{"keycode": 57, "keysym": 32, "modifiers": 4}]}])");
    CHECK(named && named->title == "My key");
    CHECK_FALSE(parse(R"([{"custom": {"command": "/usr/bin/cutefish-search --toggle"}, "accelerators": []}])").has_value());
    CHECK_FALSE(parse(R"([{"custom": "x"}, 3, null])").has_value());
    CHECK_FALSE(parse("{}").has_value());
}

void test_indexer_progress_vacuum_and_shortcut_labels()
{
    TempDir tmp;
    const fs::path docs = tmp / "docs";
    fs::create_directories(docs);
    write_text(docs / "a.txt", "conteudo de teste");
    write_text(docs / "b.txt", "outro arquivo");

    SearchConfig cfg;
    cfg.indexed_dirs = {docs.string()};
    cfg.enable_plocate_fallback = false;
    FileIndexStore store(cfg, tmp / "stats.db");
    store.rebuild_index();

    const Json stats = store.get_stats();
    CHECK_EQ(stats["total_files"].toInt(), int64_t{2});
    CHECK_EQ(stats["processed"].toInt(), int64_t{2});
    CHECK_EQ(stats["estimated_total"].toInt(), int64_t{2});
    CHECK_EQ(json_string(stats, "phase"), std::string("ready"));
    CHECK(stats["db_size_bytes"].toInt() > 0);
    CHECK(store.vacuum());

    CHECK_EQ(format_shortcut_label(32, 8, "space"), std::string("Super+Space"));
    CHECK_EQ(format_shortcut_label(32, 4, "space"), std::string("Alt+Space"));
    CHECK_EQ(format_shortcut_label(107, 6, "k"), std::string("Ctrl+Alt+K"));
    CHECK_EQ(format_shortcut_label(65289, 9, "Tab"), std::string("Super+Shift+Tab"));
}

void test_file_meta_and_image_dimensions()
{
    TempDir tmp;
    // Minimal PNG header (2500 x 1440)
    const fs::path png_path = tmp / "sample.png";
    {
        const unsigned char png[] = {
            0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a,
            0x00, 0x00, 0x00, 0x0d, 'I', 'H', 'D', 'R',
            0x00, 0x00, 0x09, 0xc4, // 2500
            0x00, 0x00, 0x05, 0xa0, // 1440
        };
        std::ofstream out(png_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(png), sizeof png);
    }
    const auto png_dims = read_image_dimensions(png_path.string(), "image/png");
    CHECK(png_dims.has_value());
    CHECK_EQ(png_dims->width, 2500);
    CHECK_EQ(png_dims->height, 1440);

    // Minimal GIF89a header (640 x 480)
    const fs::path gif_path = tmp / "anim.gif";
    {
        const unsigned char gif[] = {'G', 'I', 'F', '8', '9', 'a', 0x80, 0x02, 0xe0, 0x01};
        std::ofstream out(gif_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(gif), sizeof gif);
    }
    const auto gif_dims = read_image_dimensions(gif_path.string(), "image/gif");
    CHECK(gif_dims.has_value());
    CHECK_EQ(gif_dims->width, 640);
    CHECK_EQ(gif_dims->height, 480);

    // Minimal JPEG SOF0 header (1920 x 1080)
    const fs::path jpg_path = tmp / "photo.jpg";
    {
        const unsigned char jpg[] = {
            0xff, 0xd8,
            0xff, 0xc0, 0x00, 0x11, 0x08,
            0x04, 0x38, // 1080
            0x07, 0x80, // 1920
            0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01,
        };
        std::ofstream out(jpg_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(jpg), sizeof jpg);
    }
    const auto jpg_dims = read_image_dimensions(jpg_path.string(), "image/jpeg");
    CHECK(jpg_dims.has_value());
    CHECK_EQ(jpg_dims->width, 1920);
    CHECK_EQ(jpg_dims->height, 1080);

    CHECK_EQ(friendly_file_type("image/png", png_path.string(), false), std::string("PNG image"));
    CHECK_EQ(friendly_file_type("application/pdf", "/tmp/a.pdf", false), std::string("PDF document"));
    CHECK_EQ(friendly_file_type("inode/directory", "/tmp/pasta", true), std::string("Folder"));
    CHECK_EQ(format_size(842), std::string("842 B"));
    CHECK_EQ(format_size(1024 * 976), std::string("976 KB"));
    CHECK_EQ(format_size(static_cast<int64_t>(1.7 * 1024 * 1024)), std::string("1.7 MB"));

    const std::time_t now = 1766246400; // fixed noon-ish epoch
    const std::string detail_today = format_file_detail_line(
        png_path.string(), false, static_cast<int64_t>(1.7 * 1024 * 1024),
        static_cast<double>(now), "image/png", "", png_dims, now);
    CHECK(detail_today.find("PNG image · 2500 × 1440 px · 1.7 MB · Today, ") == 0);

    const std::string detail_yest = format_moment(now - 86400, now);
    CHECK(detail_yest.find("Yesterday, ") == 0);
}

void test_thumbs_md5_owner_cache_and_prune()
{
    CHECK_EQ(md5_hex(""), std::string("d41d8cd98f00b204e9800998ecf8427e"));
    CHECK_EQ(md5_hex("abc"), std::string("900150983cd24fb0d6963f7d28e17f72"));

    TempDir tmp;
    // MimeOwnerCache: user mimeapps.list overrides app mime fallback.
    const fs::path mimeapps = tmp / "mimeapps.list";
    write_text(mimeapps, "[Default Applications]\nimage/png=viewer.desktop;\n");
    AppEntry fallback_app;
    fallback_app.app_id = "other.desktop";
    fallback_app.name = "Outro";
    fallback_app.icon = "other-icon";
    fallback_app.mime_types = {"image/png", "text/plain"};
    AppEntry viewer_app;
    viewer_app.app_id = "viewer.desktop";
    viewer_app.name = "Visualizador";
    viewer_app.icon = "image-viewer";
    viewer_app.mime_types = {"image/png"};
    MimeOwnerCache owners;
    owners.rebuild({fallback_app, viewer_app}, {mimeapps});
    const auto png_owner = owners.lookup("image/png");
    CHECK(png_owner.has_value());
    CHECK_EQ(png_owner->icon, std::string("image-viewer"));
    const auto txt_owner = owners.lookup("text/plain");
    CHECK(txt_owner.has_value());
    CHECK_EQ(txt_owner->icon, std::string("other-icon"));

    // Thumbnail generation (1x1 valid BMP), cache hit, symlink escape rejection, LRU prune.
    const fs::path root = tmp / "allowed";
    const fs::path outside = tmp / "outside";
    const fs::path cache = tmp / "thumbs";
    fs::create_directories(root);
    fs::create_directories(outside);
    const unsigned char bmp[] = {
        'B', 'M', 58, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0,
        40, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 24, 0,
        0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
        0x20, 0x80, 0xff, 0x00,
    };
    const fs::path img = root / "tiny.bmp";
    const fs::path ext_img = outside / "secret.bmp";
    {
        std::ofstream o1(img, std::ios::binary);
        o1.write(reinterpret_cast<const char*>(bmp), sizeof bmp);
        std::ofstream o2(ext_img, std::ios::binary);
        o2.write(reinterpret_cast<const char*>(bmp), sizeof bmp);
    }
    const fs::path escape_link = root / "link.bmp";
    fs::create_symlink(ext_img, escape_link);

    SearchConfig cfg;
    cfg.indexed_dirs = {root.string()};
    cfg.excluded_paths.clear();

    const auto generated = generate_thumbnail(img.string(), cfg, cache, false);
    CHECK(generated.has_value());
    CHECK(fs::exists(*generated));
    // Cache hit returns identical path.
    const auto hit = find_cached_thumbnail(img.string(), cache, tmp / "empty_xdg");
    CHECK(hit.has_value());
    CHECK_EQ(*hit, *generated);
    // Symlink escaping allowed root must be refused.
    CHECK(!generate_thumbnail(escape_link.string(), cfg, cache, false).has_value());

    // Prune enforces byte cap (keep only newest).
    const fs::path old_png = cache / "00000000000000000000000000000001.png";
    const fs::path new_png = cache / "00000000000000000000000000000002.png";
    write_text(old_png, std::string(1024, 'a'));
    write_text(new_png, std::string(1024, 'b'));
    std::error_code ec;
    fs::last_write_time(old_png, fs::file_time_type::clock::now() - std::chrono::hours(2), ec);
    fs::last_write_time(new_png, fs::file_time_type::clock::now(), ec);
    const uint64_t remaining = prune_thumbnail_cache(cache, 1500);
    CHECK(remaining <= 1500);
    CHECK(!fs::exists(old_png));
    CHECK(fs::exists(new_png));

    // The fields of an action round-trip cleanly.
    ActionItem mail;
    mail.action_id = "action:mail";
    mail.name = "Enviar e-mail";
    mail.external = mail.confirm = true;
    mail.params = {{"body", "mensagem", "Enviar", false, {}},
                   {"address", "contato", "para", true, {"ana@example.org"}}};
    const ActionItem decoded = ActionItem::from_json(mail.to_json());
    CHECK(decoded.external && decoded.confirm);
    CHECK_EQ(decoded.params.size(), size_t{2});
    CHECK_EQ(decoded.params[0].id, std::string("body"));
    CHECK(decoded.params[1].required);
    CHECK_EQ(decoded.params[1].suggestions, mail.params[1].suggestions);

    // The search only runs programs by argument list, without fields nor shell.
    for (const ActionItem& action : get_actions()) {
        CHECK(action.params.empty() && !action.external);
        CHECK(action.command.empty() != action.internal.empty());
        CHECK(action.command.empty() || (action.command[0] != "sh" && action.command[0] != "bash"));
    }
}

void test_filter_chips_strict_mime_isolation()
{
    TempDir tmp;
    const fs::path docs = tmp / "mixed";
    fs::create_directories(docs / "subpasta_img");
    write_text(docs / "foto.png", "png");
    write_text(docs / "relatorio_foto.pdf", "pdf");
    write_text(docs / "clipe_foto.mp4", "mp4");
    write_text(docs / "audio_foto.ogg", "ogg");
    write_text(docs / "notas_foto.txt", "txt");

    SearchConfig cfg;
    cfg.indexed_dirs = {docs.string()};
    cfg.enable_plocate_fallback = false;
    FileIndexStore idx(cfg, tmp / "filter.db");
    idx.rebuild_index();
    UsageStateStore usage(tmp / "state.db");
    ClipboardStore clip(cfg, tmp / "clip.db");
    SearchEngine engine(cfg, &idx, &clip, &usage);

    auto check_only = [&](std::string_view q, std::string_view expected_mime_prefix, bool expect_dir) {
        const auto res = engine.search(q, "all");
        CHECK(!res.empty());
        for (const auto& r : res) {
            if (expect_dir) {
                CHECK_EQ(r.kind, std::string("folder"));
            } else {
                CHECK_EQ(r.kind, std::string("file"));
                const std::string mime = json_string(r.payload, "mime");
                CHECK(expected_mime_prefix.back() == '/'
                          ? starts_with(mime, expected_mime_prefix)
                          : mime == expected_mime_prefix);
            }
        }
    };

    check_only("kind:images ", "image/", false);
    check_only("kind:images foto", "image/", false);
    check_only("tipo:imagens ", "image/", false);
    CHECK(engine.search("kind:images pdf", "all").empty());
    check_only("kind:pdf ", "application/pdf", false);
    check_only("kind:pdf foto", "application/pdf", false);
    check_only("kind:folders ", "inode/directory", true);
    check_only("kind:movies ", "video/", false);
    check_only("kind:audio ", "audio/", false);
    check_only("kind:text ", "text/", false);
    CHECK(engine.search("kind:pdf png", "all").empty());
}

void test_suggested_file_apps_and_mime_filter()
{
    TempDir tmp;
    const fs::path docs = tmp / "files";
    fs::create_directories(docs);
    write_text(docs / "foto.png", "png");
    write_text(docs / "manual.pdf", "pdf");
    write_text(docs / "notas.txt", "txt");

    SearchConfig cfg;
    cfg.indexed_dirs = {docs.string()};
    cfg.enable_plocate_fallback = false;
    FileIndexStore idx(cfg, tmp / "sfa.db");
    idx.rebuild_index();
    UsageStateStore usage(tmp / "state.db");
    ClipboardStore clip(cfg, tmp / "clip.db");
    SearchEngine engine(cfg, &idx, &clip, &usage);

    AppEntry img_app;
    img_app.app_id = "viewer.desktop";
    img_app.name = "Visualizador";
    img_app.icon = "image-viewer";
    img_app.mime_types = {"image/png", "image/jpeg"};
    AppEntry pdf_app;
    pdf_app.app_id = "pdf.desktop";
    pdf_app.name = "Leitor PDF";
    pdf_app.icon = "application-pdf";
    pdf_app.mime_types = {"application/pdf"};
    engine.apps() = {img_app, pdf_app};
    // Rebuild mime owners using our injected apps.
    const auto by_img = engine.search_files_by_mimes("", {"image/png", "image/jpeg"}, 20);
    CHECK_EQ(by_img.size(), size_t{1});
    if (!by_img.empty())
        CHECK_EQ(json_string(by_img[0].payload, "mime"), std::string("image/png"));
    const auto by_pdf = engine.search_files_by_mimes("", {"application/pdf"}, 20);
    CHECK_EQ(by_pdf.size(), size_t{1});
    if (!by_pdf.empty())
        CHECK_EQ(json_string(by_pdf[0].payload, "mime"), std::string("application/pdf"));
    const auto by_prefix = engine.search_files_by_mimes("", {"image/"}, 20);
    CHECK_EQ(by_prefix.size(), size_t{1});
    const auto by_none = engine.search_files_by_mimes("", {"video/mp4"}, 20);
    CHECK(by_none.empty());

    // suggested_file_apps returns at most 5 distinct apps with non-empty mimes.
    const auto suggested = engine.suggested_file_apps(5);
    CHECK(!suggested.empty());
    CHECK(suggested.size() <= size_t{5});
    for (const auto& s : suggested)
        CHECK(!s.mimes.empty());
}

} // namespace

void make_legacy_database(const fs::path& path, int rows)
{
    Database database = Database::open(path.string(), 1.0);
    database.exec("PRAGMA journal_mode=WAL; CREATE TABLE items(id INTEGER PRIMARY KEY, value TEXT);");
    for (int i = 0; i < rows; ++i)
        database.exec("INSERT INTO items(value) VALUES ('linha')");
}

int64_t count_items(const fs::path& path)
{
    Database database = Database::open(path.string(), 1.0);
    Statement count = database.prepare("SELECT count(*) FROM items");
    return count.step() ? count.column_int(0) : -1;
}

int mode_of(const fs::path& path)
{
    return static_cast<int>(fs::status(path).permissions() & fs::perms::mask);
}

void test_migration_from_old_name()
{
    TempDir tmp;
    const EnvGuard config_env("XDG_CONFIG_HOME", (tmp / "config").string());
    const EnvGuard data_env("XDG_DATA_HOME", (tmp / "data").string());
    const EnvGuard cache_env("XDG_CACHE_HOME", (tmp / "cache").string());

    // A new user has nothing to migrate and gets no marker.
    CHECK_FALSE(legacy_data_pending());
    CHECK(migrate_legacy_data().status == MigrationStatus::NotNeeded);
    CHECK_FALSE(path_exists(data_dir()));

    const fs::path old_config = tmp / "config" / "cutefish-search";
    const fs::path old_data = tmp / "data" / "cutefish-search";
    const fs::path old_thumbs = tmp / "cache" / "cutefish-search" / "thumbs";
    for (const fs::path& directory : {old_config, old_data, old_thumbs})
        fs::create_directories(directory);
    write_text(old_config / "config.json", "{\"visual_style\": \"classic\", \"blur_strength\": 50, \"theme\": \"dark\"}");
    write_text(old_config / "config.json.bak", "{\"blur_strength\": 72}");
    const std::string actions = "[ {\"id\": \"custom:1\",\n  \"name\": \"Projeto\", \"extra\": 1} ]\n\n";
    write_text(old_config / "actions.json", actions);
    write_text(old_config / "actions.json.bak", "[]");
    write_text(old_thumbs / "abc.png", "png");
    make_legacy_database(old_data / "state.db", 3);
    make_legacy_database(old_data / "index.db", 5);
    write_text(old_data / "clipboard.db", "isto não é um banco de dados");

    // The old program still has the database open, with rows only in the log.
    std::optional<Database> writer(Database::open((old_data / "state.db").string(), 1.0));
    writer->exec("PRAGMA wal_autocheckpoint=0; INSERT INTO items(value) VALUES ('no log')");

    // Leftovers of an interrupted run: a partial file, one finished file, no marker.
    fs::create_directories(data_dir());
    fs::create_directories(config_dir());
    write_text(data_dir() / "index.db.migrating", "metade");
    write_text(config_dir() / "actions.json.bak", "novo");

    CHECK(legacy_data_pending());
    const MigrationReport report = migrate_legacy_data();
    CHECK(report.status == MigrationStatus::Completed);
    CHECK_EQ(report.kept, std::vector<std::string>{"actions.json.bak"});
    CHECK_EQ(read_file(config_dir() / "actions.json").value_or(""), actions);
    CHECK_EQ(read_file(old_config / "actions.json").value_or(""), actions);
    CHECK_EQ(read_file(config_dir() / "actions.json.bak").value_or(""), std::string("novo"));
    CHECK_EQ(report.skipped, std::vector<std::string>{"clipboard.db"});
    CHECK_EQ(count_items(data_dir() / "state.db"), int64_t{4});
    CHECK_EQ(count_items(data_dir() / "index.db"), int64_t{5});
    CHECK_FALSE(path_exists(data_dir() / "index.db.migrating"));
    CHECK_FALSE(path_exists(data_dir() / "clipboard.db"));
    CHECK_EQ(SearchConfig::load().visual_style, std::string("classic"));
    // The old default blur becomes the current one; a chosen value is kept.
    CHECK_EQ(SearchConfig::load().blur_strength, 16);
    CHECK_EQ(SearchConfig::load().theme, std::string("dark"));
    CHECK_EQ(SearchConfig::load(old_config / "config.json").blur_strength, 50);
    CHECK_EQ(SearchConfig::load(config_dir() / "config.json.bak").blur_strength, 72);
    CHECK(path_exists(cache_dir() / "thumbs" / "abc.png"));
    CHECK_EQ(mode_of(config_dir()), 0700);
    CHECK_EQ(mode_of(data_dir()), 0700);
    CHECK_EQ(mode_of(data_dir() / "state.db"), 0600);
    CHECK_EQ(mode_of(config_dir() / "config.json"), 0600);

    // The old directories are untouched, and later runs change nothing.
    CHECK_EQ(count_items(old_data / "state.db"), int64_t{4});
    CHECK(path_exists(old_config / "config.json"));
    CHECK_FALSE(legacy_data_pending());
    write_text(config_dir() / "config.json", "{\"visual_style\": \"golden-gate\"}");
    CHECK(migrate_legacy_data().status == MigrationStatus::NotNeeded);
    CHECK_EQ(SearchConfig::load().visual_style, std::string("golden-gate"));
    CHECK_EQ(SearchConfig::load().blur_strength, 16);
    write_text(config_dir() / "config.json", "{\"blur_strength\": 50}");
    CHECK_EQ(SearchConfig::load().blur_strength, 50);

    // SQLite reuses descriptors of this process: close it to lose the access.
    writer.reset();

    // A failure that may be temporary leaves the migration pending.
    fs::remove(data_dir() / "migration.json");
    fs::remove(data_dir() / "state.db");
    if (::geteuid() != 0) {
        fs::permissions(old_data / "state.db", fs::perms::none);
        const MigrationReport failed = migrate_legacy_data();
        CHECK(failed.status == MigrationStatus::Failed);
        CHECK_FALSE(failed.error.empty());
        CHECK(legacy_data_pending());
        CHECK_FALSE(path_exists(data_dir() / "state.db"));
        fs::permissions(old_data / "state.db", fs::perms::owner_read | fs::perms::owner_write);
    }
    CHECK(migrate_legacy_data().status == MigrationStatus::Completed);
    CHECK_EQ(count_items(data_dir() / "state.db"), int64_t{4});
}

int main()
{
    using namespace search_test;
    // Nothing here reads or changes the files of who runs the tests.
    const TempDir home;
    std::vector<std::unique_ptr<EnvGuard>> places;
    for (const auto& [name, folder] : {std::pair{"XDG_CONFIG_HOME", "config"}, {"XDG_DATA_HOME", "data"},
                                       {"XDG_CACHE_HOME", "cache"}, {"XDG_STATE_HOME", "state"}, {"XDG_RUNTIME_DIR", "run"}}) {
        fs::create_directories(home / folder);
        fs::permissions(home / folder, fs::perms::owner_all);
        places.push_back(std::make_unique<EnvGuard>(name, (home / folder).string()));
    }
    test_calculator_and_conversions();
    test_indexer_and_search();
    test_desktop_parsing_and_engine();
    test_reef_bundles();
    test_appimages();
    test_position_settings();
    test_wallpaper_light();
    test_opening_appimages();
    test_filter_before_limit_and_preview();
    test_quick_key_and_draft();
    test_action_catalog();
    test_action_runner();
    test_grouping_ranking_and_settings();
    test_file_context();
    test_suggestions_follow_usage_period();
    test_uri_and_helpers();
    test_default_indexed_dirs_and_recent_files();
    test_prefix_search_returns_most_recent();
    test_unix_ipc_roundtrip();
    test_ipc_limits_and_permissions();
    test_private_storage();
    test_run_capture_output_limit();
    test_history_skips_passwords();
    test_thumbnailer_refuses_bad_files();
    test_preview_worker();
    test_daemon_stops_during_reindex();
    test_config_validation_backup_and_actions();
    test_native_clipboard_prune_and_state_clear();
    test_created_shortcuts();
    test_legacy_shortcut();
    test_indexer_progress_vacuum_and_shortcut_labels();
    test_file_meta_and_image_dimensions();
    test_thumbs_md5_owner_cache_and_prune();
    test_filter_chips_strict_mime_isolation();
    test_suggested_file_apps_and_mime_filter();
    test_migration_from_old_name();
    return report("test_search");
}
