#include "controller.h"

#include "apps.h"
#include "file_meta.h"
#include "filters.h"
#include "i18n.h"
#include "ipc.h"
#include "isolated.h"
#include "identity.h"
#include "migration.h"
#include "preview.h"
#include "shortcuts.h"
#include "text.h"
#include "url.h"

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace search_core {
namespace {


// Python's dict repr, which `print(reply)` produced for --bind and --unbind.
void repr_string(std::string& out, const std::string& text)
{
    const bool has_single = text.find('\'') != std::string::npos;
    const bool has_double = text.find('"') != std::string::npos;
    const char quote = (has_single && !has_double) ? '"' : '\'';
    out += quote;
    for (const char c : text) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c == quote) {
                out += '\\';
                out += c;
            } else if (static_cast<unsigned char>(c) < 0x20
                       || static_cast<unsigned char>(c) == 0x7f) {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\x%02x", static_cast<unsigned char>(c));
                out += buffer;
            } else {
                out += c;
            }
        }
    }
    out += quote;
}

void python_repr(std::string& out, const Json& value)
{
    switch (value.type()) {
    case Json::Type::Null: out += "None"; return;
    case Json::Type::Bool: out += value.toBool() ? "True" : "False"; return;
    case Json::Type::Number: {
        const double number = value.toDouble();
        if (number == std::trunc(number) && std::abs(number) < 1e16) {
            out += std::to_string(static_cast<long long>(number));
        } else {
            char buffer[64];
            const auto result = std::to_chars(buffer, buffer + sizeof buffer, number);
            out.append(buffer, result.ptr);
        }
        return;
    }
    case Json::Type::String: repr_string(out, value.toString()); return;
    case Json::Type::Array: {
        out += '[';
        const auto& items = value.toArray();
        for (size_t i = 0; i < items.size(); ++i) {
            if (i)
                out += ", ";
            python_repr(out, items[i]);
        }
        out += ']';
        return;
    }
    case Json::Type::Object: {
        out += '{';
        const auto& members = value.toObject();
        for (size_t i = 0; i < members.size(); ++i) {
            if (i)
                out += ", ";
            repr_string(out, members[i].first);
            out += ": ";
            python_repr(out, members[i].second);
        }
        out += '}';
        return;
    }
    }
}

void dump_default_number(std::string& out, const Json& value, bool force_float)
{
    const double number = value.toDouble();
    if (!force_float && std::isfinite(number) && number == std::trunc(number) && std::abs(number) < 1e16) {
        out += std::to_string(static_cast<long long>(number));
        return;
    }
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, number);
    out.append(buffer, result.ptr);
    // Python distinguishes floats from ints: json.dumps(1.0) is "1.0".
    const std::string_view written(buffer, result.ptr - buffer);
    if (written.find_first_of(".eE") == std::string_view::npos
        && written.find("inf") == std::string_view::npos
        && written.find("nan") == std::string_view::npos)
        out += ".0";
}

// json.dumps(value, ensure_ascii=False): ", " and ": " separators.
void dump_default(std::string& out, const Json& value, bool force_float = false)
{
    switch (value.type()) {
    case Json::Type::Null: out += "null"; return;
    case Json::Type::Bool: out += value.toBool() ? "true" : "false"; return;
    case Json::Type::Number: dump_default_number(out, value, force_float); return;
    case Json::Type::String: out += json_dump_line(Json(value.toString())); return;
    case Json::Type::Array: {
        out += '[';
        const auto& items = value.toArray();
        for (size_t i = 0; i < items.size(); ++i) {
            if (i)
                out += ", ";
            dump_default(out, items[i]);
        }
        out += ']';
        return;
    }
    case Json::Type::Object: {
        out += '{';
        const auto& members = value.toObject();
        for (size_t i = 0; i < members.size(); ++i) {
            if (i)
                out += ", ";
            out += json_dump_line(Json(members[i].first));
            out += ": ";
            dump_default(out, members[i].second, members[i].first == "last_indexed");
        }
        out += '}';
        return;
    }
    }
}

std::string python_repr(const Json& value)
{
    std::string out;
    python_repr(out, value);
    return out;
}

std::string default_json(const Json& value)
{
    std::string out;
    dump_default(out, value);
    return out;
}

std::string path_with_suffix(const fs::path& path, const std::string& suffix)
{
    fs::path result = path;
    result.replace_extension(suffix);
    return result.string();
}

// The overlay child, with the same pipes subprocess.Popen opened.
class OverlayProcess
{
public:
    explicit OverlayProcess(const std::string& program)
    {
        int input[2] = {-1, -1};
        int output[2] = {-1, -1};
        if (::pipe2(input, O_CLOEXEC) != 0 || ::pipe2(output, O_CLOEXEC) != 0) {
            const std::string message = std::string("pipe: ") + std::strerror(errno);
            if (input[0] >= 0) {
                ::close(input[0]);
                ::close(input[1]);
            }
            throw std::runtime_error(message);
        }

        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, input[0], 0);
        posix_spawn_file_actions_adddup2(&actions, output[1], 1);
        posix_spawn_file_actions_addclose(&actions, input[0]);
        posix_spawn_file_actions_addclose(&actions, input[1]);
        posix_spawn_file_actions_addclose(&actions, output[0]);
        posix_spawn_file_actions_addclose(&actions, output[1]);

        std::vector<std::string> argv_storage = {program};
        std::vector<char*> argv;
        for (std::string& argument : argv_storage)
            argv.push_back(argument.data());
        argv.push_back(nullptr);
        // The overlay applies the chosen language by itself, over the session's.
        std::vector<std::string> variables = child_environment();
        std::vector<char*> environment;
        for (std::string& variable : variables)
            environment.push_back(variable.data());
        environment.push_back(nullptr);
        const int rc = posix_spawn(&m_pid, program.c_str(), &actions, nullptr, argv.data(), environment.data());
        posix_spawn_file_actions_destroy(&actions);
        ::close(input[0]);
        ::close(output[1]);
        if (rc != 0) {
            ::close(input[1]);
            ::close(output[0]);
            throw std::runtime_error("overlay: " + std::string(std::strerror(rc)));
        }
        m_input = ::fdopen(input[1], "w");
        m_output = ::fdopen(output[0], "r");
        if (!m_input || !m_output)
            throw std::runtime_error("fdopen failed");
    }

    ~OverlayProcess()
    {
        close_input();
        if (m_output)
            std::fclose(m_output);
        if (m_pid > 0) {
            int status = 0;
            ::waitpid(m_pid, &status, 0);
        }
    }

    OverlayProcess(const OverlayProcess&) = delete;
    OverlayProcess& operator=(const OverlayProcess&) = delete;

    void send(const std::string& line)
    {
        std::lock_guard<std::mutex> guard(m_lock);
        if (!m_input)
            return;
        std::fputs(line.c_str(), m_input);
        std::fputc('\n', m_input);
        std::fflush(m_input);
    }

    std::string read_line()
    {
        if (!m_output)
            return {};
        std::string line;
        int character = 0;
        while ((character = std::fgetc(m_output)) != EOF) {
            if (character == '\n')
                break;
            line += static_cast<char>(character);
        }
        if (character == EOF && line.empty())
            return {};
        return line;
    }

    bool exited(int& status)
    {
        if (m_pid <= 0)
            return true;
        int state = 0;
        const pid_t result = ::waitpid(m_pid, &state, WNOHANG);
        if (result == 0)
            return false;
        m_pid = -1;
        status = state;
        return true;
    }

    int wait()
    {
        if (m_pid <= 0)
            return 0;
        int status = 0;
        const pid_t result = ::waitpid(m_pid, &status, 0);
        m_pid = -1;
        if (result < 0)
            return 0;
        if (WIFEXITED(status))
            return WEXITSTATUS(status);
        if (WIFSIGNALED(status))
            return -WTERMSIG(status);
        return 0;
    }

    void close_input()
    {
        std::lock_guard<std::mutex> guard(m_lock);
        if (m_input) {
            std::fclose(m_input);
            m_input = nullptr;
        }
    }

private:
    pid_t m_pid = -1;
    FILE* m_input = nullptr;
    FILE* m_output = nullptr;
    std::mutex m_lock;
};

} // namespace

const std::vector<std::string> kModes = {"all", "apps", "files", "actions", "clipboard"};

std::string overlay_path()
{
    if (const auto override_path = env("GALANTIS_SEARCH_OVERLAY"); override_path && !override_path->empty())
        return *override_path;
    return std::string(kProgramFolder) + "/overlay";
}

std::string settings_path()
{
    if (const auto override_path = env("GALANTIS_SEARCH_SETTINGS"); override_path && !override_path->empty())
        return *override_path;
    const fs::path sibling = fs::path(self_executable()).parent_path() / "settings";
    if (path_exists(sibling) && !path_is_dir(sibling))
        return sibling.string();
    return std::string(kProgramFolder) + "/settings";
}

// The window that asks whether an AppImage may open. It opens it by itself.
bool launch_permission(const AppImageRequest& request)
{
    return spawn_detached({program_path("permission"), json_dump_line(request.to_json())});
}

// The window that asks has a sound, and a device that sleeps would swallow the
// beginning of it. When a result may lead there, the device wakes up in time.
void wake_speakers(const SearchEngine& engine, const std::vector<SearchResult>& results)
{
    static std::optional<std::chrono::steady_clock::time_point> woken;
    const auto now = std::chrono::steady_clock::now();
    if (!engine.config().opening_sound || (woken && now - *woken < std::chrono::seconds(20)))
        return;
    for (const SearchResult& result : results) {
        const auto request = engine.appimage_request(result);
        if (!request || request->question.empty())
            continue;
        spawn_detached({program_path("chime"), "--wake"});
        woken = now;
        return;
    }
}

bool launch_settings()
{
    if (!path_exists(config_file())) {
        try {
            SearchConfig().save();
        } catch (const std::exception&) {
        }
    }
    return spawn_detached({settings_path()});
}

Json row(const SearchResult& result, std::string_view text, const SearchEngine* engine)
{
    std::string suffix;
    if (!text.empty()
        && (result.kind == "app" || result.kind == "action" || result.kind == "file"
            || result.kind == "folder")
        && starts_with(casefold(result.title), casefold(text))) {
        suffix = cp_slice(result.title, cp_length(text));
    }

    std::string fallback = "application-x-executable";
    if (result.kind == "clipboard")
        fallback = "text-x-generic";
    else if (result.kind == "web")
        fallback = "text-html";
    else if (result.kind == "action")
        fallback = "preferences-system";
    else if (result.kind == "file")
        fallback = "text-x-generic";
    else if (result.kind == "folder")
        fallback = "folder";

    Json data = Json::object();
    data.insert("title", result.title);
    data.insert("detail", result.subtitle);
    data.insert("icon", result.icon);
    data.insert("suffix", suffix);
    data.insert("fallback", fallback);
    data.insert("confirm", result.item_id == "action:shutdown"
                             || result.item_id == "action:reboot"
                             || result.item_id == "action:empty_trash"
                             || result.item_id == "action:clear_clipboard"
                             || (result.kind == "action" && result.payload.contains("action")
                                 && json_truthy(result.payload["action"]["confirm"])));

    if (result.kind == "app") {
        const Json& app = result.payload.contains("app") ? result.payload["app"] : result.payload;
        data.insert("path", json_string(app, "desktop_path"));
    } else if (result.kind == "action") {
        data.insert("action", true);
        data.insert("alias", json_string(result.payload, "alias"));
        data.insert("argument", json_string(result.payload, "argument"));
        if (result.payload.contains("action") && result.payload["action"].isObject()) {
            const Json& act = result.payload["action"];
            if (act.contains("params") && act["params"].isArray() && !act["params"].toArray().empty()) {
                data.insert("params", act["params"]);
            }
        }
    } else if (result.kind == "filter") {
        data.insert("prefix", json_string(result.payload, "prefix"));
        if (result.payload.contains("filter_key"))
            data.insert("filter_key", json_string(result.payload, "filter_key"));
        if (result.payload.contains("filter_label"))
            data.insert("filter_label", json_string(result.payload, "filter_label"));
        if (json_truthy(result.payload["open_help"]))
            data.insert("open_help", true);
    } else if (result.kind == "file" || result.kind == "folder") {
        const std::string path = absolute_path(json_string(result.payload, "path"));
        const bool is_dir = result.kind == "folder" || json_truthy(result.payload["is_dir"]);
        const int64_t size = result.payload.contains("size") ? result.payload["size"].toInt(0) : 0;
        const double mtime = result.payload.contains("mtime") ? result.payload["mtime"].toDouble(0.0) : 0.0;
        const std::string mime = json_string(result.payload, "mime");
        const std::string snippet = json_string(result.payload, "snippet");
        std::optional<ImageDimensions> dims;
        if (!is_dir && starts_with(mime, "image/"))
            dims = read_image_dimensions(path, mime);
        const std::string detail_line = format_file_detail_line(path, is_dir, size, mtime, mime, snippet, dims);
        if (!detail_line.empty())
            data.insert("detail", detail_line);
        data.insert("path", path);
        data.insert("uri", file_uri(path));
        data.insert("is_dir", is_dir);
        data.insert("size", size);
        data.insert("mtime", mtime);
        data.insert("mime", mime);
        data.insert("from_recent", json_truthy(result.payload["from_recent"]));
        data.insert("folder", compact_folder_label(path));
        data.insert("type_label", friendly_file_type(mime, path, is_dir));
        if (dims) {
            data.insert("width", dims->width);
            data.insert("height", dims->height);
        }
        if (engine && !is_dir && !mime.empty()) {
            if (const auto owner = engine->owner_for_mime(mime)) {
                if (!owner->icon.empty())
                    data.insert("owner_icon", owner->icon);
                if (!owner->name.empty())
                    data.insert("owner_name", owner->name);
            }
        }
    } else if (result.kind == "url" || result.kind == "web") {
        data.insert("url", json_string(result.payload, "url"));
    } else if (result.kind == "conversion" || result.kind == "calc") {
        data.insert("copy", json_string(result.payload, "raw_value"));
    } else if (result.kind == "clipboard") {
        data.insert("copy", json_string(result.payload, "content"));
    } else if (result.kind == "dictionary") {
        data.insert("copy", json_string(result.payload, "definition"));
    }
    return data;
}

Json preview(const SearchResult& result, const std::atomic<bool>* cancel)
{
    if (result.kind != "file") {
        const Json data = row(result, "");
        const std::string body = data.contains("copy") && data["copy"].isString()
            ? data["copy"].toString()
            : result.subtitle;
        Json reply = Json::object();
        reply.insert("body", cp_slice(body, 0, 2000));
        return reply;
    }

    const std::string path = json_string(result.payload, "path");
    const auto info = file_status(fs::path(path));
    if (!info)
        return Json::object({{"body", tr("File not available")}});
    if (!info->regular) {
        Json reply = Json::object();
        reply.insert("body", path);
        return reply;
    }

    std::string mime = json_string(result.payload, "mime");
    if (mime.empty())
        mime = "application/octet-stream";
    const std::string details =
        mime + "  ·  " + trn("{n} byte", "{n} bytes", static_cast<int64_t>(info->size)) + "\n" + path;

    const bool image = mime == "image/png" || mime == "image/jpeg" || mime == "image/webp"
        || mime == "image/gif" || mime == "image/bmp";
    if (image) {
        Json reply = Json::object();
        reply.insert("image", true);
        reply.insert("body", details);
        return reply;
    }

    const std::string suffix = lower(path_suffix(path));
    if (starts_with(mime, "text/") || suffix == ".json" || suffix == ".md" || suffix == ".yaml"
        || suffix == ".toml") {
        if (const auto start = isolated_text(fs::path(path), cancel); start && !start->empty())
            return Json::object({{"body", cp_slice(*start, 0, 2000)}});
        return Json::object({{"body", details}});
    }

    Json reply = Json::object();
    reply.insert("body", details);
    return reply;
}

void notify_update(const std::string& name, const ActionUpdate& update)
{
    const auto detail = [&] {
        return format(tr("{name}: {message}"), {{"name", name}, {"message", update.message}});
    };
    switch (update.state) {
    case ActionUpdate::State::Running:
        return;
    case ActionUpdate::State::Done:
        notify_desktop(tr("Action completed"), update.message.empty() ? name : detail());
        return;
    case ActionUpdate::State::Failed:
        notify_desktop(tr("The action failed"), detail());
        return;
    case ActionUpdate::State::Cancelled:
        notify_desktop(tr("Action cancelled"), name);
        return;
    }
}

int run_overlay()
{
    const SearchConfig initial = SearchConfig::load();
    use_language(initial.ui_language);
    SearchEngine engine{initial};
    // The engine and the language are used by the searches, here, and by the
    // messages of the other programs, on the threads of the server.
    std::recursive_mutex engine_lock;
    // What the panel needs to open. Apart, so that opening never waits for a
    // search in progress.
    std::atomic<std::shared_ptr<const SearchConfig>> shown_config{
        std::make_shared<const SearchConfig>(initial)};
    OverlayProcess overlay(overlay_path());

    auto normalized_style = [](std::string_view raw) -> std::string {
        return raw == "classic" ? "classic" : "golden-gate";
    };

    auto enrich_config = [&](const Json& base, bool include_history) -> Json {
        const std::shared_ptr<const SearchConfig> config = shown_config.load();
        Json enriched = base;
        if (!enriched.contains("visual_style"))
            enriched.insert("visual_style", normalized_style(config->visual_style));
        if (!enriched.contains("simulate_answers"))
            enriched.insert("simulate_answers", config->simulate_answers);
        if (!enriched.contains("ui_language"))
            enriched.insert("ui_language", config->ui_language);
        if (!enriched.contains("theme"))
            enriched.insert("theme", config->theme);
        if (!enriched.contains("blur_strength"))
            enriched.insert("blur_strength", config->blur_strength);
        if (!enriched.contains("glass_tint"))
            enriched.insert("glass_tint", config->glass_tint);
        if (!enriched.contains("follow_dock_tint"))
            enriched.insert("follow_dock_tint", config->follow_dock_tint);
        if (!enriched.contains("apps_view_mode"))
            enriched.insert("apps_view_mode", config->apps_view_mode);
        if (!enriched.contains("morph_sounds"))
            enriched.insert("morph_sounds", config->morph_sounds);
        if (!enriched.contains("position_mode")) {
            enriched.insert("position_mode", config->position_mode);
            enriched.insert("position_x", config->position_x);
            enriched.insert("position_y", config->position_y);
            enriched.insert("position_screen", config->position_screen);
            enriched.insert("position_remember", config->position_remember);
        }
        if (!enriched.contains("welcome_seen"))
            enriched.insert("welcome_seen", engine.usage_store().get_meta("welcome_seen") == "1");
        if (include_history && !enriched.contains("history")) {
            Json list = Json(Json::Array{});
            if (config->save_search_history) {
                for (const std::string& q : engine.usage_store().get_recent_queries(20))
                    list.append(q);
            }
            enriched.insert("history", list);
        }
        return enriched;
    };

    // Where the search opens from now on.
    const auto place = [&](double x, double y, const std::string& screen) {
        SearchConfig updated = engine.config();
        if (!std::isfinite(x) || !std::isfinite(y) || screen.size() > 64
            || (updated.position_x == x && updated.position_y == y && updated.position_screen == screen))
            return;
        updated.position_x = std::clamp(x, 0.0, 1.0);
        updated.position_y = std::clamp(y, 0.0, 1.0);
        updated.position_screen = screen;
        try {
            updated.save();
        } catch (const std::exception&) {
        }
        engine.reload_config(updated);
        shown_config.store(std::make_shared<const SearchConfig>(updated));
    };

    // When the panel was last used, for the update that closes it.
    std::atomic<int64_t> used{0};
    const auto uptime = [] {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    auto deliver = [&](const Json& message) -> Json {
        const std::string op = json_string(message, "op");
        if (op == "idle")
            return Json::object({{"ok", true}, {"seconds", uptime() - used.load()}});
        if (op == "reset") {
            const std::lock_guard<std::recursive_mutex> guard(engine_lock);
            place(SearchConfig::kDefaultPositionX, SearchConfig::kDefaultPositionY, "");
        }
        if (op == "show" || op == "toggle" || op == "reset") {
            overlay.send(json_dump_line(enrich_config(message, true)));
            return Json::object({{"ok", true}});
        }
        const std::lock_guard<std::recursive_mutex> guard(engine_lock);
        if (op == "reload_config") {
            const std::string language = ui_language();
            const SearchConfig config = SearchConfig::load();
            use_language(config.ui_language);
            engine.reload_config(config);
            shown_config.store(std::make_shared<const SearchConfig>(config));
            if (ui_language() != language)
                engine.refresh_actions(std::chrono::seconds(0));
            send_ipc_message(daemon_socket_path(), Json::object({{"cmd", "reload_config"}}), 1.0);
            overlay.send(json_dump_line(enrich_config(message, true)));
            return Json::object({{"ok", true}});
        }
        if (op == "reload_quick_keys") {
            engine.quick_keys() = engine.usage_store().quick_keys();
            return Json::object({{"ok", true}});
        }
        if (op == "clear_frecency") {
            engine.usage_store().clear_frecency();
            return Json::object({{"ok", true}});
        }
        if (op == "clear_search_history") {
            engine.usage_store().clear_search_history();
            overlay.send(json_dump_line(Json::object({{"op", "clear_history"}})));
            return Json::object({{"ok", true}});
        }
        if (op == "prune_clipboard") {
            engine.clipboard_store().prune();
            send_ipc_message(daemon_socket_path(), Json::object({{"cmd", "prune_clipboard"}}), 1.0);
            return Json::object({{"ok", true}});
        }
        if (op == "clear_clipboard") {
            engine.clipboard_store().clear();
            send_ipc_message(daemon_socket_path(), Json::object({{"cmd", "clear_clipboard"}}), 1.0);
            return Json::object({{"ok", true}});
        }
        overlay.send(json_dump_line(message));
        return Json::object({{"ok", true}});
    };

    PreviewWorker previews([&](const Json& reply) { overlay.send(json_dump_line(reply)); });
    ActionRunner runner;
    std::string form_run;
    UnixIpcServer server(ui_socket_path(), deliver);
    server.start();
    // Loads the formats of the language while the panel starts, so that the first
    // search does not wait for them.
    ui_locale();

    Json last_id;
    bool has_last_id = false;
    std::vector<SearchResult> results;
    std::string text;
    auto refreshed = std::chrono::steady_clock::now();

    try {
        for (;;) {
            const std::string line = overlay.read_line();
            if (line.empty())
                break;
            const auto parsed = Json::parse(line);
            if (!parsed) {
                std::cerr << "overlay: invalid JSON: " << line << "\n";
                continue;
            }
            const Json& message = *parsed;
            const std::string op = json_string(message, "op");
            const std::lock_guard<std::recursive_mutex> guard(engine_lock);

            if (op == "session_language") {
                // The overlay follows the session for both, so they never differ.
                LanguageVariables variables;
                for (const auto& [name, value] : message["variables"].toObject()) {
                    if (value.isString())
                        variables.emplace(name, value.toString());
                }
                if (variables != session_variables()) {
                    set_session_variables(variables);
                    engine.refresh_catalogs();
                    engine.refresh_actions(std::chrono::seconds(0));
                }
            } else if (op == "query") {
                used.store(uptime());
                last_id = message["id"];
                has_last_id = true;
                text = json_string(message, "text");
                try {
                    if (std::chrono::steady_clock::now() - refreshed
                        > std::chrono::seconds(30)) {
                        engine.refresh_catalogs();
                        refreshed = std::chrono::steady_clock::now();
                    }
                    std::string source;
                    std::vector<std::string> mime_filter;
                    if (message.contains("mime_filter") && message["mime_filter"].isArray()) {
                        for (const Json& m : message["mime_filter"].toArray()) {
                            if (m.isString() && !m.toString().empty())
                                mime_filter.push_back(m.toString());
                        }
                    }
                    if (!mime_filter.empty()) {
                        results = engine.search_files_by_mimes(text, mime_filter, 30);
                    } else if (message.contains("filter") && json_truthy(message["filter"])) {
                        source = message["filter"].toString();
                        results = engine.search(text, source);
                    } else {
                        const int mode = static_cast<int>(message["mode"].toInt());
                        source = (mode >= 0 && mode < static_cast<int>(kModes.size()))
                            ? kModes[static_cast<size_t>(mode)]
                            : kModes[0];
                        results = engine.search(text, source);
                    }
                } catch (const std::exception& error) {
                    std::cerr << "search: " << error.what() << "\n";
                    results.clear();
                }

                Json response = Json::object();
                response.insert("op", "results");
                response.insert("id", last_id);
                Json rows = Json(Json::Array{});
                for (const SearchResult& result : results)
                    rows.append(row(result, text, &engine));
                response.insert("rows", rows);

                if (text.empty() && message["mode"].toInt() == 1) {
                    // The Python code indexed result.payload["app"] directly, so
                    // anything else aborted the resident process.
                    std::vector<Json> apps;
                    apps.reserve(results.size());
                    for (const SearchResult& result : results) {
                        if (!result.payload.contains("app"))
                            throw std::runtime_error("app");
                        apps.push_back(result.payload["app"]);
                    }
                    Json sections = Json(Json::Array{});
                    for (const BrowseSection& section : browse_sections(apps))
                        sections.append(section.to_json());
                    response.insert("sections", sections);
                } else if (text.empty() && message["mode"].toInt() == 2) {
                    Json suggested = Json(Json::Array{});
                    for (const SuggestedFileApp& app : engine.suggested_file_apps(5)) {
                        Json mimes = Json(Json::Array{});
                        for (const std::string& m : app.mimes)
                            mimes.append(m);
                        suggested.append(Json::object({
                            {"app_id", app.app_id},
                            {"name", app.name},
                            {"icon", app.icon},
                            {"mimes", mimes},
                        }));
                    }
                    response.insert("suggested_apps", suggested);
                } else if (!text.empty()
                           && !(message.contains("filter") && json_truthy(message["filter"]))) {
                    const std::string lowered = lower(text);
                    const std::string scope = lowered.substr(0, lowered.find(':'));
                    const bool has_scope = scope.size() < lowered.size()
                        && (is_kind_scope(scope) || is_name_scope(scope));
                    if (has_scope || message["mode"].toInt() != 0)
                        response.insert("filters", Json(Json::Array{}));
                    else
                        response.insert("filters", contextual_filters(results));
                    response.insert("answer",
                                    !results.empty()
                                        && (results.front().kind == "calc"
                                            || results.front().kind == "conversion"));
                }
                deliver(response);
                wake_speakers(engine, results);
            } else if ((op == "assign" || op == "run_action") && has_last_id
                       && message["id"] == last_id) {
                const int64_t index = message["index"].toInt(-1);
                if (index < 0 || static_cast<size_t>(index) >= results.size())
                    continue;
                const SearchResult& item = results[static_cast<size_t>(index)];
                const auto answer = [&overlay, id = last_id](const std::string& error) {
                    overlay.send(json_dump_line(Json::object({{"op", "form"}, {"id", id}, {"error", error}})));
                };
                if (op == "run_action") {
                    const Json& action = item.payload["action"];
                    if (item.kind != "action" || !json_truthy(action["external"])) {
                        answer(tr("This action is not available"));
                        continue;
                    }
                    form_run = runner.run(
                        item.item_id, message["values"].isObject() ? message["values"] : Json::object(),
                        [&overlay, answer, id = last_id, name = item.title](const ActionUpdate& update) {
                            if (update.state == ActionUpdate::State::Running) {
                                overlay.send(json_dump_line(Json::object(
                                    {{"op", "form_progress"}, {"id", id}, {"message", update.message}})));
                                return;
                            }
                            // The panel may be closed by now, so the result is also notified.
                            const bool done = update.state == ActionUpdate::State::Done;
                            answer(done ? "" : update.message);
                            if (update.state != ActionUpdate::State::Cancelled)
                                notify_update(name, update);
                        });
                    continue;
                }
                std::string error;
                try {
                    if (item.kind == "action") {
                        engine.usage_store().assign_key(item.item_id, json_string(message, "alias"));
                        engine.quick_keys() = engine.usage_store().quick_keys();
                    } else {
                        error = tr("This action is not available");
                    }
                } catch (const std::exception& exception) {
                    error = exception.what();
                }
                answer(error);
            } else if (op == "cancel_action") {
                runner.cancel(form_run);
            } else if (op == "thumb" && has_last_id && message["id"] == last_id) {
                Json paths = message.contains("paths") && message["paths"].isArray()
                    ? message["paths"]
                    : Json(Json::Array{});
                Json reply = Json::object({{"op", "thumbs"}, {"id", last_id},
                                           {"items", Json::object()}, {"pending", 0}});
                if (const auto daemon_reply = send_ipc_message(
                        daemon_socket_path(),
                        Json::object({{"cmd", "thumb"}, {"paths", paths}}), 0.4)) {
                    if (daemon_reply->contains("items") && (*daemon_reply)["items"].isObject())
                        reply.insert("items", (*daemon_reply)["items"]);
                    if (daemon_reply->contains("pending"))
                        reply.insert("pending", (*daemon_reply)["pending"]);
                }
                deliver(reply);
            } else if (op == "preview" && has_last_id && message["id"] == last_id) {
                const int64_t index = message["index"].toInt(-1);
                if (index < 0 || static_cast<size_t>(index) >= results.size())
                    continue;
                previews.show(results[static_cast<size_t>(index)], message);
            } else if (op == "activate" && has_last_id && message["id"] == last_id) {
                const int64_t index = message["index"].toInt(-1);
                if (index < 0 || static_cast<size_t>(index) >= results.size())
                    continue;
                const bool secondary = json_truthy(message["secondary"]);
                const auto [ok, detail] =
                    engine.activate(results[static_cast<size_t>(index)], secondary);
                if (ok && !secondary) {
                    engine.remember_choice(text, results[static_cast<size_t>(index)]);
                    if (engine.config().save_search_history && !text.empty() && text != "/"
                        && results[static_cast<size_t>(index)].kind != "clipboard"
                        && results[static_cast<size_t>(index)].kind != "filter") {
                        engine.usage_store().record_query(text);
                    }
                }
                if (detail == "SERVICE") {
                    const SearchResult& item = results[static_cast<size_t>(index)];
                    runner.run(item.item_id, Json::object(),
                               [name = item.title](const ActionUpdate& update) { notify_update(name, update); });
                } else if (detail == "PERMISSION") {
                    if (const auto request = engine.appimage_request(results[static_cast<size_t>(index)]))
                        launch_permission(*request);
                } else if (detail == "INTERNAL:open_settings") {
                    launch_settings();
                } else if (detail == "INTERNAL:clear_clipboard"
                           || detail == "INTERNAL:reindex") {
                    send_ipc_message(daemon_socket_path(),
                                     Json::object({{"cmd", detail.substr(detail.find(':') + 1)}}));
                } else if (!ok) {
                    std::cerr << detail << "\n";
                }
            } else if (op == "status") {
                Json reply = Json::object({{"op", "index_status"}, {"indexing", false},
                                           {"processed", 0}, {"estimated_total", 0}, {"total_files", 0}});
                if (const auto daemon_reply = send_ipc_message(
                        daemon_socket_path(), Json::object({{"cmd", "status"}}), 0.35)) {
                    if (daemon_reply->contains("stats") && (*daemon_reply)["stats"].isObject()) {
                        const Json& st = (*daemon_reply)["stats"];
                        reply.insert("indexing", json_truthy(st["indexing"]));
                        reply.insert("processed", st["processed"].toInt(0));
                        reply.insert("estimated_total", st["estimated_total"].toInt(0));
                        reply.insert("total_files", st["total_files"].toInt(0));
                    }
                }
                deliver(reply);
            } else if (op == "welcome_seen") {
                engine.usage_store().set_meta("welcome_seen", "1");
            } else if (op == "open_settings") {
                launch_settings();
            } else if (op == "record_query") {
                if (engine.config().save_search_history)
                    engine.usage_store().record_query(json_string(message, "text"));
            } else if (op == "place") {
                if (engine.config().position_remember && message["x"].isNumber() && message["y"].isNumber())
                    place(message["x"].toDouble(), message["y"].toDouble(), json_string(message, "screen"));
            } else if (op == "set_apps_view_mode") {
                const std::string mode = json_string(message, "mode");
                if (mode == "grid" || mode == "list") {
                    SearchConfig updated = engine.config();
                    if (updated.apps_view_mode != mode) {
                        updated.apps_view_mode = mode;
                        try {
                            updated.save();
                        } catch (const std::exception&) {
                        }
                        engine.reload_config(updated);
                        shown_config.store(std::make_shared<const SearchConfig>(updated));
                    }
                }
            } else if (op == "history") {
                run_wait({"busctl", "--user", "call", "org.cutefish.ClipboardHistory",
                          "/ClipboardHistory", "org.cutefish.ClipboardHistory", "toggle"},
                         std::chrono::milliseconds(3000));
            }
        }
    } catch (...) {
        server.stop();
        overlay.close_input();
        throw;
    }

    server.stop();
    overlay.close_input();
    return overlay.wait();
}

namespace {

// For the messages on the terminal. Not at every start: --toggle has none, and
// must stay quick.
void speak()
{
    use_language(SearchConfig::load().ui_language);
}

int refuse(const char* message, const std::string& argument)
{
    speak();
    std::cerr << kPackage << ": " << format(tr(message), {{"option", argument}}) << "\n";
    return 2;
}

} // namespace

int controller_main(int argc, char** argv)
{
    std::signal(SIGPIPE, SIG_IGN);

    bool background = false;
    bool close = false;
    bool reset_position = false;
    bool status = false;
    bool reindex = false;
    bool bind = false;
    bool unbind = false;
    bool release_shortcut = false;
    bool open_settings = false;
    bool migrate = false;
    std::string uri;

    bool positional_only = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (!positional_only && argument == "--") {
            positional_only = true;
            continue;
        }
        if (!positional_only && starts_with(argument, "--")) {
            const std::string name = argument.substr(2);
            if (name == "help") {
                speak();
                std::cout << tr("Usage:") << " " << kPackage << " [-h] [--background] [--toggle] [--close]\n"
                             "                          [--reset-position] [--status] [--reindex]\n"
                             "                          [--settings] [--bind] [--unbind] [--release-shortcut]\n"
                             "                          [--migrate] [--version] [uri]\n";
                return 0;
            }
            if (name == "version") {
                std::cout << kPackage << " " << kVersion << "\n";
                return 0;
            }
            // argparse accepts any unambiguous prefix of a long option.
            static const std::vector<std::string> options = {
                "background", "toggle", "close", "reset-position",
                "status", "reindex", "settings", "bind", "unbind", "release-shortcut", "migrate",
            };
            std::vector<std::string> matches;
            for (const std::string& option : options) {
                if (starts_with(option, name))
                    matches.push_back(option);
            }
            if (matches.size() != 1) {
                return refuse(matches.empty() ? trNoop("unknown option: {option}")
                                              : trNoop("ambiguous option: {option}"),
                              argument);
            }
            const std::string& option = matches.front();
            if (option == "background")
                background = true;
            else if (option == "toggle")
                ; // the default message already toggles
            else if (option == "close")
                close = true;
            else if (option == "reset-position")
                reset_position = true;
            else if (option == "status")
                status = true;
            else if (option == "reindex")
                reindex = true;
            else if (option == "settings")
                open_settings = true;
            else if (option == "bind")
                bind = true;
            else if (option == "unbind")
                unbind = true;
            else if (option == "release-shortcut")
                release_shortcut = true;
            else if (option == "migrate")
                migrate = true;
            continue;
        }
        if (!positional_only && starts_with(argument, "-") && argument != "-") {
            return refuse(trNoop("unknown option: {option}"), argument);
        }
        if (!uri.empty()) {
            return refuse(trNoop("unknown option: {option}"), argument);
        }
        uri = argument;
    }

    if (migrate)
        return migrate_from_legacy() && ensure_private_storage() ? 0 : 1;

    if (open_settings) {
        if (!migrate_from_legacy())
            return 1;
        if (!launch_settings()) {
            speak();
            std::cerr << tr("Search Preferences could not be opened.") << "\n";
            return 1;
        }
        return 0;
    }

    if (release_shortcut) {
        try {
            return release_created_shortcuts() ? 0 : 1;
        } catch (const std::exception& error) {
            std::cerr << "shortcut: " << error.what() << "\n";
            return 1;
        }
    }

    if (bind || unbind) {
        try {
            const Json reply = shortcut(unbind);
            std::cout << python_repr(reply) << "\n";
            const std::string result = json_string(reply, "result");
            return (result == "success" || result == "registered" || result == "absent") ? 0 : 1;
        } catch (const std::exception& error) {
            std::cerr << "shortcut: " << error.what() << "\n";
            return 1;
        }
    }

    if (status || reindex) {
        const auto reply = send_ipc_message(daemon_socket_path(),
                                            Json::object({{"cmd", status ? "status" : "reindex"}}));
        std::cout << (reply ? default_json(*reply) : "null") << "\n";
        return (!reply || !json_truthy((*reply)["ok"])) ? 1 : 0;
    }

    Json message = Json::object({{"op", close ? "close" : "toggle"}});
    if (reset_position) {
        message = Json::object({{"op", "reset"}});
    } else if (!uri.empty()) {
        const auto [text, mode] = parse_search_uri(uri);
        int index = 0;
        for (size_t i = 0; i < kModes.size(); ++i) {
            if (kModes[i] == mode)
                index = static_cast<int>(i);
        }
        message = Json::object();
        message.insert("op", "show");
        message.insert("text", cp_slice(text, 0, 1024));
        message.insert("mode", index);
    }

    const fs::path socket = ui_socket_path();
    if (!background) {
        const auto response = send_ipc_message(socket, message);
        if (response)
            return json_truthy((*response)["ok"]) ? 0 : 1;
        if (close)
            return 0;
        if (!migrate_from_legacy())
            return 1;

        const std::string log_path = path_with_suffix(socket, ".log");
        const int log = ::open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
        pid_t resident = -1;
        if (log >= 0) {
            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
            posix_spawn_file_actions_adddup2(&actions, log, 1);
            posix_spawn_file_actions_adddup2(&actions, log, 2);
            posix_spawnattr_t attributes;
            posix_spawnattr_init(&attributes);
            posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
            const std::string executable = self_executable();
            std::vector<std::string> storage = {executable, "--background"};
            std::vector<char*> spawned;
            for (std::string& argument : storage)
                spawned.push_back(argument.data());
            spawned.push_back(nullptr);
            std::vector<std::string> variables = child_environment();
            std::vector<char*> environment;
            for (std::string& variable : variables)
                environment.push_back(variable.data());
            environment.push_back(nullptr);
            posix_spawn(&resident, executable.c_str(), &actions, &attributes, spawned.data(),
                        environment.data());
            posix_spawnattr_destroy(&attributes);
            posix_spawn_file_actions_destroy(&actions);
            ::close(log);
        }

        for (int attempt = 0; attempt < 120; ++attempt) {
            const auto probe = send_ipc_message(socket, message);
            if (probe)
                return json_truthy((*probe)["ok"]) ? 0 : 1;
            if (resident > 0) {
                int state = 0;
                const pid_t result = ::waitpid(resident, &state, WNOHANG);
                if (result == resident) {
                    resident = -1;
                    if (!(WIFEXITED(state) && WEXITSTATUS(state) == 0))
                        break;
                }
            }
            ::usleep(50000);
        }
        speak();
        std::cerr << format(tr("Search could not start. See {path}"), {{"path", log_path}}) << "\n";
        return 1;
    }

    const std::string lock_path = path_with_suffix(socket, ".lock");
    const int guard = ::open(lock_path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (guard < 0)
        return 1;
    if (::flock(guard, LOCK_EX | LOCK_NB) != 0) {
        ::close(guard);
        return 0;
    }

    if (!migrate_from_legacy()) {
        spawn_detached({"notify-send", "-a", kProductName, tr("Search could not start"),
                        tr("The data of the previous version could not be copied. Check the free disk space.")});
        ::close(guard);
        return 1;
    }
    ensure_private_storage();

    try {
        std::cout << python_repr(shortcut()) << "\n";
    } catch (const std::exception& error) {
        std::cerr << "shortcut: " << error.what() << "\n";
    }

    run_wait({"systemctl", "--user", "start", "--no-block", kDaemonService},
             std::chrono::milliseconds(30000));
    std::cerr.flush();
    const int result = run_overlay();
    ::close(guard);
    return result;
}

} // namespace search_core
