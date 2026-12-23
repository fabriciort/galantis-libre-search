#include "action_service.h"

#include "i18n.h"
#include "ipc.h"
#include "text.h"

#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <random>

namespace search_core {
namespace {

using Clock = std::chrono::steady_clock;

constexpr size_t kMaxActions = 200;
constexpr size_t kMaxParams = 4; // the interface shows up to four fields
constexpr size_t kMaxSuggestions = 20;
constexpr size_t kMaxRuns = 8;
constexpr const char* kNoAnswer = trNoop("The actions service did not respond. Try again in a moment.");
constexpr const char* kNotRun = trNoop("The action could not be run.");

Json message(const char* op)
{
    return Json::object({{"v", kActionProtocol}, {"op", op}, {"lang", ui_language()}});
}

// A reply of another protocol version counts as no reply.
std::optional<Json> ask_service(const fs::path& socket, const Json& request, double timeout)
{
    auto reply = send_ipc_message(socket, request, timeout);
    if (!reply || !reply->isObject() || (*reply)["v"].toInt(0) != kActionProtocol
        || !(*reply)["ok"].isBool())
        return std::nullopt;
    return reply;
}

std::string new_run_id()
{
    std::random_device random;
    char id[17];
    std::snprintf(id, sizeof id, "%08x%04x", random(), random() & 0xffffu);
    return id;
}

// Text of the service on one line and with a limit, ready to be shown.
std::string line(const Json& object, std::string_view key, size_t limit)
{
    return cp_slice(strip(join(splitlines(json_string(object, key)), " ")), 0, limit);
}

bool valid_id(const std::string& id, size_t limit)
{
    return !id.empty() && id.size() <= limit && std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ':' || c == '_' || c == '-' || c == '.';
    });
}

std::vector<std::string> suggestions(const Json& reply)
{
    std::vector<std::string> items;
    if (!reply["items"].isArray())
        return items;
    for (const Json& item : reply["items"].toArray()) {
        if (items.size() >= kMaxSuggestions)
            break;
        if (item.isString() && !strip(item.toString()).empty())
            items.push_back(cp_slice(strip(join(splitlines(item.toString()), " ")), 0, 200));
    }
    return items;
}

ActionUpdate update_from(const Json& reply)
{
    using State = ActionUpdate::State;
    const std::string text = line(reply, "message", 300);
    const std::string state = json_string(reply, "state");
    if (!reply["ok"].toBool())
        return {State::Failed, text.empty() ? tr(kNotRun) : text};
    if (state == "running")
        return {State::Running, text};
    if (state == "done")
        return {State::Done, text};
    if (state == "cancelled")
        return {State::Cancelled, text.empty() ? tr("Action cancelled.") : text};
    return {State::Failed, text.empty() ? tr(kNotRun) : text};
}

} // namespace

fs::path action_socket_path()
{
    return xdg_runtime_dir() / "galantis-actions.sock";
}

ActionCatalog::ActionCatalog(fs::path socket)
    : m_socket(socket.empty() ? action_socket_path() : std::move(socket))
{
}

bool ActionCatalog::refresh(std::chrono::seconds max_age)
{
    const std::lock_guard<std::mutex> guard(m_mutex);
    struct stat info {};
    if (::lstat(m_socket.c_str(), &info) != 0 || !S_ISSOCK(info.st_mode)) {
        const bool changed = m_offer != nullptr;
        m_offer.reset();
        m_identity = {0, 0};
        return changed;
    }
    // A new socket means that the service restarted.
    const std::pair<ino_t, int64_t> identity{info.st_ino,
                                             info.st_ctim.tv_sec * 1000000000LL + info.st_ctim.tv_nsec};
    if (identity == m_identity && Clock::now() - m_asked < max_age)
        return false;
    auto offer = ask();
    m_identity = identity;
    m_asked = Clock::now();
    const bool changed = (offer ? offer->raw : std::string()) != (m_offer ? m_offer->raw : std::string());
    m_offer = std::move(offer);
    return changed;
}

std::shared_ptr<const ActionCatalog::Offer> ActionCatalog::ask() const
{
    const auto reply = ask_service(m_socket, message("list"), 0.3);
    if (!reply || !(*reply)["ok"].toBool() || !(*reply)["actions"].isArray())
        return nullptr;
    auto offer = std::make_shared<Offer>();
    offer->raw = json_dump_line(*reply);
    // All the suggestions together may take this long.
    const auto deadline = Clock::now() + std::chrono::milliseconds(400);
    for (const Json& item : (*reply)["actions"].toArray()) {
        if (offer->actions.size() >= kMaxActions)
            break;
        if (!item.isObject())
            continue;
        ActionItem action;
        action.external = true;
        action.action_id = json_string(item, "id");
        action.name = line(item, "name", 100);
        action.description = line(item, "description", 200);
        action.icon = line(item, "icon", 100);
        if (action.icon.empty() || action.icon.find('/') != std::string::npos)
            action.icon = "system-run";
        action.confirm = json_truthy(item["confirm"]);
        if (item["keywords"].isArray()) {
            for (const std::string& word : json_string_list(item["keywords"]))
                if (action.keywords.size() < 20)
                    action.keywords.push_back(cp_slice(word, 0, 50));
        }
        bool valid = valid_id(action.action_id, 100) && !action.name.empty();
        if (item["params"].isArray()) {
            for (const Json& field : item["params"].toArray()) {
                ActionParam param;
                param.id = json_string(field, "id");
                param.label = line(field, "label", 40);
                param.prefix = line(field, "prefix", 40);
                param.required = !field.contains("required") || field["required"].toBool();
                valid = valid && valid_id(param.id, 40) && !param.label.empty();
                if (valid && json_truthy(field["suggest"]) && Clock::now() < deadline) {
                    Json request = message("suggest");
                    request.insert("action", action.action_id);
                    request.insert("param", param.id);
                    request.insert("text", "");
                    if (const auto found = ask_service(m_socket, request, 0.2)) {
                        param.suggestions = suggestions(*found);
                        offer->raw += json_dump_line(*found);
                    }
                }
                action.params.push_back(std::move(param));
            }
        }
        // An action that cannot be filled in completely is not offered at all.
        if (valid && action.params.size() <= kMaxParams)
            offer->actions.push_back(std::move(action));
    }
    return offer;
}

std::vector<ActionItem> ActionCatalog::actions() const
{
    const std::lock_guard<std::mutex> guard(m_mutex);
    return m_offer ? m_offer->actions : std::vector<ActionItem>{};
}

bool ActionCatalog::available() const
{
    const std::lock_guard<std::mutex> guard(m_mutex);
    return m_offer != nullptr;
}

ActionRunner::ActionRunner(fs::path socket)
    : m_socket(socket.empty() ? action_socket_path() : std::move(socket))
{
}

ActionRunner::~ActionRunner()
{
    {
        const std::lock_guard<std::mutex> guard(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    for (Run& run : m_runs)
        run.thread.join();
}

std::string ActionRunner::run(const std::string& action, const Json& values, Report report)
{
    std::unique_lock<std::mutex> guard(m_mutex);
    for (auto it = m_runs.begin(); it != m_runs.end();) {
        if (it->finished) {
            it->thread.join();
            it = m_runs.erase(it);
        } else {
            ++it;
        }
    }
    if (m_runs.size() >= kMaxRuns) {
        guard.unlock();
        report({ActionUpdate::State::Failed, tr("Too many actions are running. Wait for one to finish.")});
        return {};
    }
    Run& run = m_runs.emplace_back();
    run.id = new_run_id();
    run.thread = std::thread([this, &run, action, values, report = std::move(report)] {
        follow(run, action, values, report);
        run.finished = true;
    });
    return run.id;
}

void ActionRunner::cancel(const std::string& id)
{
    {
        const std::lock_guard<std::mutex> guard(m_mutex);
        for (Run& run : m_runs)
            if (run.id == id)
                run.cancelled = true;
    }
    m_wake.notify_all();
}

void ActionRunner::follow(Run& run, const std::string& action, const Json& values, const Report& report)
{
    using State = ActionUpdate::State;
    const auto began = Clock::now();
    Json request = message("run");
    request.insert("run", run.id);
    request.insert("action", action);
    request.insert("values", values);
    auto reply = ask_service(m_socket, request, 2.0);
    bool announced = false;
    int silent = 0;
    for (;;) {
        if (reply) {
            silent = 0;
            const ActionUpdate update = update_from(*reply);
            if (update.state != State::Running) {
                report(update);
                return;
            }
            if (!announced && Clock::now() - began > std::chrono::milliseconds(300)) {
                announced = true;
                report(update);
            }
        } else if (++silent >= 3 || !path_exists(m_socket)) {
            report({State::Failed, tr(kNoAnswer)});
            return;
        }
        {
            std::unique_lock<std::mutex> guard(m_mutex);
            m_wake.wait_for(guard, std::chrono::milliseconds(200), [&] { return m_stop || run.cancelled; });
            if (m_stop)
                return;
            if (run.cancelled) {
                guard.unlock();
                Json stop = message("cancel");
                stop.insert("run", run.id);
                const auto stopped = ask_service(m_socket, stop, 2.0);
                // Say "cancelled" only when the service did: it may be too late.
                ActionUpdate update = stopped ? update_from(*stopped) : ActionUpdate{State::Failed, tr(kNoAnswer)};
                if (update.state == State::Running)
                    update = {State::Failed, tr("The action could not be cancelled and is still running.")};
                report(update);
                return;
            }
        }
        Json poll = message("result");
        poll.insert("run", run.id);
        reply = ask_service(m_socket, poll, 1.0);
    }
}

} // namespace search_core
