// Port of tests/test_native.py: clipboard frames, inotify and the overlay
// protocol driven through the packaged headless executable.
#include "test_main.h"

#include "clipboard_store.h"
#include "config.h"
#include "indexer.h"
#include "json_util.h"
#include "platform.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

extern char** environ;

using namespace search_core;
namespace fs = std::filesystem;

namespace {

class TempDir
{
public:
    TempDir()
    {
        std::string pattern = (fs::temp_directory_path() / "search-native-XXXXXX").string();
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

Json object(std::initializer_list<std::pair<std::string, Json>> members)
{
    Json value = Json::object();
    for (const auto& [key, member_value] : members)
        value.insert(key, member_value);
    return value;
}

class Child
{
public:
    explicit Child(const std::string& program)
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
        std::vector<std::string> storage = {program, "--headless", "--style", "classic"};
        std::vector<char*> argv;
        for (std::string& argument : storage)
            argv.push_back(argument.data());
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

    ~Child()
    {
        close_input();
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

    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;

    bool send(const Json& message)
    {
        if (!m_input)
            return false;
        const std::string line = json_dump_line(message);
        std::fputs(line.c_str(), m_input);
        std::fputc('\n', m_input);
        std::fflush(m_input);
        return true;
    }

    std::optional<Json> read(int timeout_ms = 4000)
    {
        if (!m_output)
            return std::nullopt;
        struct pollfd descriptor {
            ::fileno(m_output), POLLIN, 0
        };
        if (::poll(&descriptor, 1, timeout_ms) <= 0)
            return std::nullopt;
        char* line = nullptr;
        size_t capacity = 0;
        const ssize_t length = ::getline(&line, &capacity, m_output);
        if (length < 0) {
            std::free(line);
            return std::nullopt;
        }
        std::string text(line, static_cast<size_t>(length));
        std::free(line);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
            text.pop_back();
        return Json::parse(text);
    }

    void close_input()
    {
        if (m_input) {
            std::fclose(m_input);
            m_input = nullptr;
        }
    }

    int wait(int timeout_ms = 3000)
    {
        if (m_pid <= 0)
            return 0;
        int status = 0;
        for (int waited = 0; waited < timeout_ms; waited += 10) {
            const pid_t result = ::waitpid(m_pid, &status, WNOHANG);
            if (result == m_pid) {
                m_pid = -1;
                if (WIFEXITED(status))
                    return WEXITSTATUS(status);
                return -1;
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

Json must_read(Child& child, int timeout_ms = 4000)
{
    const auto reply = child.read(timeout_ms);
    CHECK(reply.has_value());
    return reply.value_or(Json::object());
}

void test_clipboard_uses_original_mime_body()
{
    TempDir root;
    EnvGuard data("XDG_DATA_HOME", root.path().string());
    const fs::path folder = root / "cutefish/clipboard-history";
    fs::create_directories(folder);
    const std::string key(64, 'a');
    const std::string text = "Café\n" + std::string(9000, 'x');
    std::string content = "text/html\n4\n<br>text/plain\n" + std::to_string(text.size()) + "\n" + text;
    {
        std::ofstream stream(folder / key, std::ios::binary);
        stream << content;
    }
    {
        std::ofstream stream(folder / "index.json", std::ios::binary);
        stream << json_dump_line(Json(Json::Array{object(
            {{"kind", 0}, {"text", text.substr(0, 8192)}, {"key", key}})}));
    }

    const auto hits = system_clipboard_history("café", 1);
    CHECK_EQ(hits.size(), size_t{1});
    if (!hits.empty())
        CHECK_EQ(hits[0].content, text);
    CHECK_EQ(system_clipboard_history("outro", 1).size(), size_t{0});
}

void test_index_events()
{
    TempDir root;
    const fs::path docs = root / "docs";
    fs::create_directories(docs);
    SearchConfig config;
    config.indexed_dirs = {docs.string()};
    config.enable_plocate_fallback = false;
    FileIndexStore store(config, root / "index.db");
    LinuxInotifyWatcher watcher(store);
    CHECK(watcher.start());

    const fs::path sample = docs / "letevent.txt";
    for (const bool expected : {true, false}) {
        if (expected) {
            std::ofstream stream(sample);
            stream << "index";
        } else {
            std::error_code error;
            fs::remove(sample, error);
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!store.search("letevent").empty() != expected
               && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK_EQ(!store.search("letevent").empty(), expected);
    }
    watcher.stop();
}

void test_toolkit_frames_and_input()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay)) {
        std::cout << "test_native: overlay not found at " << overlay << ", skipping frames\n";
        return;
    }

    TempDir root;
    EnvGuard config("XDG_CONFIG_HOME", (root / "config").string());
    EnvGuard data("XDG_DATA_HOME", (root / "data").string());
    EnvGuard cache("XDG_CACHE_HOME", (root / "cache").string());

    Child child(overlay);
    std::string current_text;

    child.send(object({{"op", "show"}, {"text", "fire"}}));
    Json request = must_read(child);
    CHECK_EQ(json_string(request, "text"), std::string("fire"));

    Json rows = Json(Json::Array{});
    rows.append(object({{"title", "Firefox"}}));
    rows.append(object({{"title", "Firebird"}}));
    child.send(object({{"op", "results"}, {"id", request["id"]}, {"rows", rows}}));
    child.send(object({{"op", "key"}, {"key", 32}, {"text", " "}}));
    CHECK_EQ(json_string(must_read(child), "text"), std::string("fire "));

    child.send(object({{"op", "show"}, {"text", "fire"}}));
    request = must_read(child);
    Json filters = Json(Json::Array{});
    filters.append(object({{"key", "all"}, {"title", "All"}}));
    filters.append(object({{"key", "files"}, {"title", "Files"}}));
    child.send(object({{"op", "results"},
                       {"id", request["id"]},
                       {"rows", rows},
                       {"filters", filters}}));
    child.send(object({{"op", "key"}, {"key", 0xff54}}));
    child.send(object({{"op", "key"}, {"key", 32}, {"text", " "}}));
    Json peek = must_read(child);
    CHECK_EQ(json_string(peek, "op"), std::string("preview"));
    CHECK_EQ(peek["index"].toInt(), int64_t{1});
    peek.insert("body", "Firebird");
    child.send(peek);
    child.send(object({{"op", "key"}, {"key", 0xff1b}}));
    child.send(object({{"op", "state"}}));
    CHECK(json_truthy(must_read(child)["open"]));

    Json frame;
    for (const int64_t stamp : {100000000LL, 400000000LL, 450000000LL}) {
        child.send(object({{"op", "frame"},
                           {"time", stamp},
                           {"path", (root / "list.png").string()}}));
        frame = must_read(child);
    }
    CHECK(frame["height"].toInt() > 100);

    child.send(object({{"op", "click"}, {"x", 380}, {"y", 74}}));
    Json narrowed = must_read(child);
    CHECK_EQ(json_string(narrowed, "filter"), std::string("files"));
    CHECK_EQ(json_string(narrowed, "text"), std::string("fire"));

    child.send(object({{"op", "key"}, {"key", 0xff1b}}));
    CHECK_EQ(json_string(must_read(child), "filter"), std::string(""));
    child.send(object({{"op", "key"}, {"key", 0xff1b}}));
    child.send(object({{"op", "toggle"}}));
    child.send(object({{"op", "key"}, {"key", 0xff52}}));
    request = must_read(child);
    CHECK_EQ(json_string(request, "text"), std::string("fire"));

    // An action with fields that asks for confirmation, runs, is cancelled and fails.
    Json fields = Json(Json::Array{});
    fields.append(object({{"id", "body"}, {"label", "mensagem"}, {"required", false}}));
    fields.append(object({{"id", "address"}, {"label", "contato"}, {"required", true}}));
    Json action_rows = Json(Json::Array{});
    action_rows.append(object({{"title", "Enviar"}, {"action", true}, {"confirm", true},
                               {"argument", "ana@example.org"}, {"params", fields}}));
    child.send(object({{"op", "results"}, {"id", request["id"]}, {"rows", action_rows}}));
    child.send(object({{"op", "key"}, {"key", static_cast<int>('k')}, {"mods", 2}}));
    child.send(object({{"op", "key"}, {"key", static_cast<int>('e')}, {"text", "e"}}));
    child.send(object({{"op", "key"}, {"key", 0xff0d}}));
    Json assignment = must_read(child);
    CHECK_EQ(json_string(assignment, "op"), std::string("assign"));
    CHECK_EQ(json_string(assignment, "alias"), std::string("e"));

    child.send(object({{"op", "form"}, {"id", request["id"]}, {"error", ""}}));
    request = must_read(child);
    child.send(object({{"op", "results"}, {"id", request["id"]}, {"rows", action_rows}}));
    int64_t stamp_ms = 5000;
    // The first frame starts the resize; the second one shows it finished.
    const auto height = [&] {
        Json shown;
        for (int i = 0; i < 2; ++i) {
            stamp_ms += 1000;
            child.send(object({{"op", "frame"}, {"time", stamp_ms * 1000000},
                               {"path", (root / "form.png").string()}}));
            shown = must_read(child);
        }
        return shown["height"].toInt();
    };
    child.send(object({{"op", "key"}, {"key", 0xff0d}})); // opens the fields, on "mensagem"
    child.send(object({{"op", "key"}, {"key", static_cast<int>('O')}, {"text", "Olá"}}));
    const int64_t plain = height();
    child.send(object({{"op", "key"}, {"key", 0xff0d}})); // asks for confirmation
    CHECK(height() > plain);
    child.send(object({{"op", "key"}, {"key", 0xff0d}}));
    Json started = must_read(child);
    CHECK_EQ(json_string(started, "op"), std::string("run_action"));
    CHECK_EQ(json_string(started["values"], "address"), std::string("ana@example.org"));
    CHECK_EQ(json_string(started["values"], "body"), std::string("Olá"));
    child.send(object({{"op", "form_progress"}, {"id", request["id"]}, {"message", "Enviando"}}));
    CHECK(height() > plain);
    child.send(object({{"op", "key"}, {"key", 0xff1b}})); // Esc cancels, the form stays
    CHECK_EQ(json_string(must_read(child), "op"), std::string("cancel_action"));
    child.send(object({{"op", "form"}, {"id", request["id"]}, {"error", "Action cancelled."}}));
    CHECK(height() > plain);
    child.send(object({{"op", "key"}, {"key", static_cast<int>('!')}, {"text", "!"}})); // typing clears it
    CHECK_EQ(height(), plain);
    child.send(object({{"op", "key"}, {"key", 0xff1b}})); // Esc leaves the form
    CHECK_EQ(json_string(must_read(child), "op"), std::string("query"));

    child.send(object({{"op", "show"}, {"text", "fire"}}));
    request = must_read(child);
    Json suffix_rows = Json(Json::Array{});
    suffix_rows.append(object({{"title", "Firefox"}, {"suffix", "fox"}}));
    child.send(object({{"op", "results"}, {"id", request["id"]}, {"rows", suffix_rows}}));
    for (const int64_t stamp : {1000000000LL, 1250000000LL, 1450000000LL}) {
        child.send(object({{"op", "frame"},
                           {"time", stamp},
                           {"path", (root / "frame.png").string()}}));
        frame = must_read(child);
        CHECK(json_truthy(frame["saved"]));
    }
    CHECK(frame["height"].toInt() > 64);
    child.send(object({{"op", "key"}, {"key", 0xff09}}));
    CHECK_EQ(json_string(must_read(child), "text"), std::string("firefox"));
    child.send(object({{"op", "key"}, {"key", static_cast<int>('2')}, {"mods", 2}}));
    CHECK_EQ(must_read(child)["mode"].toInt(), int64_t{2});
    child.send(object({{"op", "key"}, {"key", 0xff1b}}));
    child.send(object({{"op", "state"}}));
    CHECK_FALSE(json_truthy(must_read(child)["open"]));

    for (const int64_t stamp : {2000000000LL, 3000000000LL}) {
        child.send(object({{"op", "toggle"}}));
        child.send(object({{"op", "frame"},
                           {"time", stamp},
                           {"path", (root / "pill.png").string()}}));
        frame = must_read(child);
        CHECK_EQ(frame["width"].toInt(), int64_t{640});
        CHECK_EQ(frame["height"].toInt(), int64_t{56});
        child.send(object({{"op", "move"}, {"x", 100}}));
        child.send(object({{"op", "move"}, {"x", 130}}));
        for (const int64_t delta : {10000000LL, 120000000LL, 300000000LL, 400000000LL}) {
            child.send(object({{"op", "frame"},
                               {"time", stamp + delta},
                               {"path", (root / "buttons.png").string()}}));
            frame = must_read(child);
            CHECK_EQ(frame["width"].toInt(), int64_t{640});
            CHECK_EQ(frame["height"].toInt(), int64_t{56});
        }
        child.send(object({{"op", "move"}, {"x", 414}}));
        child.send(object({{"op", "click"}, {"x", 414}, {"y", 28}}));
        request = must_read(child);
        CHECK_EQ(request["mode"].toInt(), int64_t{1});
        Json many = Json(Json::Array{});
        for (int i = 0; i < 25; ++i)
            many.append(object({{"title", "App " + std::to_string(i)}}));
        child.send(object({{"op", "results"}, {"id", request["id"]}, {"rows", many}}));
        for (const int64_t delta :
             {410000000LL, 510000000LL, 600000000LL, 650000000LL, 900000000LL, 950000000LL}) {
            child.send(object({{"op", "frame"},
                               {"time", stamp + delta},
                               {"path", (root / "grid.png").string()}}));
            frame = must_read(child);
            if (delta == 510000000LL) {
                CHECK(frame["height"].toInt() > 250);
                CHECK(frame["height"].toInt() < 380);
            }
        }
        CHECK_EQ(frame["width"].toInt(), int64_t{640});
        CHECK_EQ(frame["height"].toInt(), int64_t{452});
        child.send(object({{"op", "click"}, {"x", 590}, {"y", 26}}));
        child.send(object({{"op", "key"}, {"key", 0xff54}}));
        child.send(object({{"op", "key"}, {"key", static_cast<int>('l')}, {"mods", 2}}));
        child.send(object({{"op", "key"}, {"key", 0xff54}}));
        child.send(object({{"op", "key"}, {"key", 0xff53}}));
        child.send(object({{"op", "key"}, {"key", 0xff0d}}));
        CHECK_EQ(must_read(child)["index"].toInt(), int64_t{7});
        child.send(object({{"op", "state"}}));
        CHECK_FALSE(json_truthy(must_read(child)["open"]));
        child.send(object({{"op", "toggle"}}));
        child.send(object({{"op", "toggle"}}));
        child.send(object({{"op", "state"}}));
        CHECK_FALSE(json_truthy(must_read(child)["open"]));
    }

    child.send(object({{"op", "show"}, {"mode", 1}}));
    request = must_read(child);
    Json thirteen = Json(Json::Array{});
    for (int i = 0; i < 13; ++i)
        thirteen.append(object({{"title", "App " + std::to_string(i)}}));
    const int suggestion_items[] = {0, 1, 2, 3, 4, 5};
    const int productive_items[] = {6, 3, 10, 8, 2, 5, 12};
    const int other_items[] = {1, 4, 7, 9, 11, 0};
    auto item_array = [](const int* values, size_t count) {
        Json items = Json(Json::Array{});
        for (size_t i = 0; i < count; ++i)
            items.append(values[i]);
        return items;
    };
    Json sections = Json(Json::Array{});
    sections.append(object({{"title", "Suggestions"}, {"suggested", true},
                            {"items", item_array(suggestion_items, 6)}}));
    sections.append(object({{"title", "Produtividade"},
                            {"items", item_array(productive_items, 7)}}));
    sections.append(object({{"title", "Outros"}, {"items", item_array(other_items, 6)}}));
    child.send(object({{"op", "results"},
                       {"id", request["id"]},
                       {"rows", thirteen},
                       {"sections", sections}}));
    for (const int64_t delta : {0LL, 300000000LL, 400000000LL, 450000000LL}) {
        child.send(object({{"op", "frame"},
                           {"time", static_cast<int64_t>(4000000000LL + delta)},
                           {"path", (root / "sections.png").string()}}));
        frame = must_read(child);
    }
    CHECK_EQ(frame["height"].toInt(), int64_t{530});
    child.send(object({{"op", "click"}, {"x", 570}, {"y", 226}}));
    child.send(object({{"op", "key"}, {"key", 0xff54}}));
    child.send(object({{"op", "key"}, {"key", 0xff53}}));
    child.send(object({{"op", "key"}, {"key", 32}}));
    CHECK_EQ(must_read(child)["index"].toInt(), int64_t{12});
    child.send(object({{"op", "key"}, {"key", 0xff1b}}));
    child.send(object({{"op", "key"}, {"key", 0xff1b}}));
    child.send(object({{"op", "key"}, {"key", 0xff54}}));
    child.send(object({{"op", "key"}, {"key", 0xff0d}}));
    CHECK_EQ(must_read(child)["index"].toInt(), int64_t{4});

    child.close_input();
    CHECK_EQ(child.wait(3000), 0);
}

void test_shared_panel_features()
{
    const char* configured = ::getenv("GALANTIS_SEARCH_OVERLAY");
    const std::string overlay = configured ? configured : "build/overlay";
    if (!fs::exists(overlay))
        return;

    TempDir root;
    EnvGuard config("XDG_CONFIG_HOME", (root / "config").string());
    EnvGuard data("XDG_DATA_HOME", (root / "data").string());
    EnvGuard cache("XDG_CACHE_HOME", (root / "cache").string());
    Child child(overlay);

    // 1. Welcome screen when welcome_seen is explicitly false (640 x 444 px, T1).
    child.send(object({{"op", "show"}, {"mode", 0}, {"text", ""}, {"welcome_seen", false}}));
    Json frame;
    for (const int64_t stamp : {0LL, 400000000LL, 800000000LL}) {
        child.send(object({{"op", "frame"}, {"time", stamp}, {"path", (root / "w.png").string()}}));
        frame = must_read(child);
    }
    CHECK_EQ(frame["width"].toInt(), int64_t{640});
    CHECK_EQ(frame["height"].toInt(), int64_t{444});

    // Indexing bar adds 30 px under header (T6: 640 x 474 px).
    child.send(object({{"op", "index_status"}, {"indexing", true}, {"processed", 63}, {"estimated_total", 100}}));
    for (const int64_t stamp : {900000000LL, 1400000000LL}) {
        child.send(object({{"op", "frame"}, {"time", stamp}, {"path", (root / "widx.png").string()}}));
        frame = must_read(child);
    }
    CHECK_EQ(frame["height"].toInt(), int64_t{474});
    child.send(object({{"op", "index_status"}, {"indexing", false}}));

    // Enter closes welcome and emits op: welcome_seen.
    child.send(object({{"op", "key"}, {"key", 0xff0d}}));
    CHECK_EQ(json_string(must_read(child), "op"), std::string("welcome_seen"));

    // 2. Removable filter chip inside header (T5).
    child.send(object({{"op", "show"}, {"mode", 0}, {"text", "/"}}));
    Json req = must_read(child);
    Json frows = Json(Json::Array{});
    frows.append(object({{"title", "Images"}, {"prefix", "kind:images "}, {"filter_key", "images"}, {"filter_label", "Images"}}));
    child.send(object({{"op", "results"}, {"id", req["id"]}, {"rows", frows}}));
    child.send(object({{"op", "key"}, {"key", 0xff0d}}));
    req = must_read(child);
    CHECK_EQ(json_string(req, "text"), std::string("kind:images "));
    child.send(object({{"op", "key"}, {"key", static_cast<int>('i')}, {"text", "iDB"}}));
    req = must_read(child);
    CHECK_EQ(json_string(req, "text"), std::string("kind:images iDB"));
    child.send(object({{"op", "key"}, {"key", 0xff1b}})); // Esc removes chip keeping "iDB"
    req = must_read(child);
    CHECK_EQ(json_string(req, "text"), std::string("iDB"));

    // 3. Files grid suggested app chip sends mime_filter and Esc clears it (T3/T4).
    child.send(object({{"op", "show"}, {"mode", 2}, {"text", ""}}));
    req = must_read(child);
    Json file_rows = Json(Json::Array{});
    for (int i = 0; i < 12; ++i)
        file_rows.append(object({{"title", "Foto " + std::to_string(i) + ".png"}, {"mime", "image/png"}}));
    Json sug_apps = Json(Json::Array{});
    Json mimes = Json(Json::Array{});
    mimes.append("image/png");
    sug_apps.append(object({{"app_id", "viewer.desktop"}, {"name", "Visualizador"}, {"mimes", mimes}}));
    child.send(object({{"op", "results"}, {"id", req["id"]}, {"rows", file_rows}, {"suggested_apps", sug_apps}}));
    for (const int64_t stamp : {1500000000LL, 2000000000LL}) {
        child.send(object({{"op", "frame"}, {"time", stamp}, {"path", (root / "fgrid.png").string()}}));
        frame = must_read(child);
    }
    CHECK_EQ(frame["height"].toInt(), int64_t{544});
    // Click the single centered chip (x=320, y=76).
    child.send(object({{"op", "click"}, {"x", 320}, {"y", 76}}));
    req = must_read(child);
    CHECK(req.contains("mime_filter"));
    CHECK_EQ(req["mime_filter"].toArray().size(), size_t{1});
    child.send(object({{"op", "key"}, {"key", 0xff1b}})); // Esc clears app filter
    req = must_read(child);
    CHECK(!req.contains("mime_filter"));

    // 4. Inline variable-field action tokens (T2): Space types, Tab advances, Enter sends run_action.
    child.send(object({{"op", "show"}, {"mode", 3}, {"text", "email"}}));
    req = must_read(child);
    Json params = Json(Json::Array{});
    params.append(object({{"id", "body"}, {"label", "mensagem"}, {"prefix", "Enviar"}, {"required", false}}));
    params.append(object({{"id", "address"}, {"label", "contato"}, {"prefix", "para"}, {"required", true}}));
    Json act_rows = Json(Json::Array{});
    act_rows.append(object({{"title", "Enviar e-mail"}, {"action", true}, {"params", params}}));
    child.send(object({{"op", "results"}, {"id", req["id"]}, {"rows", act_rows}}));
    child.send(object({{"op", "key"}, {"key", 0xff0d}}));
    child.send(object({{"op", "key"}, {"key", static_cast<int>('O')}, {"text", "Oi tudo"}}));
    child.send(object({{"op", "key"}, {"key", 0xff09}})); // Tab -> address
    child.send(object({{"op", "key"}, {"key", static_cast<int>('a')}, {"text", "ana@ex.org"}}));
    child.send(object({{"op", "key"}, {"key", 0xff0d}})); // Enter -> run_action
    Json run = must_read(child);
    CHECK_EQ(json_string(run, "op"), std::string("run_action"));
    CHECK_EQ(json_string(run["values"], "body"), std::string("Oi tudo"));
    CHECK_EQ(json_string(run["values"], "address"), std::string("ana@ex.org"));

    child.close_input();
    CHECK_EQ(child.wait(3000), 0);
}

} // namespace

int main()
{
    using namespace search_test;
    test_clipboard_uses_original_mime_body();
    test_index_events();
    test_toolkit_frames_and_input();
    test_shared_panel_features();
    return report("test_native");
}
