#include "daemon.h"

#include "i18n.h"
#include "identity.h"
#include "migration.h"

#include <csignal>
#include <chrono>
#include <iostream>
#include <thread>
#include <utility>

namespace search_core {
namespace {

std::atomic<bool>* g_stop = nullptr;

void on_signal(int)
{
    if (g_stop)
        *g_stop = true;
}

} // namespace

SearchDaemon::SearchDaemon(std::optional<SearchConfig> config)
    : m_config(config.value_or(SearchConfig::load()))
    , m_index_store(m_config)
    , m_clipboard_store(m_config)
    , m_watcher(m_index_store)
    , m_thumbs(m_config, 2)
    , m_ipc(daemon_socket_path(), [this](const Json& request) { return handle_ipc(request); })
{
}

SearchDaemon::~SearchDaemon()
{
    shut_down();
}

Json SearchDaemon::handle_ipc(const Json& request)
{
    std::string command = "status";
    if (request.isObject() && request.contains("cmd"))
        command = request["cmd"].toString();
    if (command == "ping") {
        Json reply = Json::object();
        reply.insert("ok", true);
        reply.insert("service", kDaemonName);
        return reply;
    }
    if (command == "status") {
        Json reply = Json::object();
        reply.insert("ok", true);
        reply.insert("stats", m_index_store.get_stats());
        return reply;
    }
    if (command == "reindex") {
        request_reindex();
        Json reply = Json::object();
        reply.insert("ok", true);
        reply.insert("started", true);
        return reply;
    }
    if (command == "reload_config") {
        const SearchConfig config = SearchConfig::load();
        m_index_store.set_config(config);
        m_clipboard_store.set_config(config);
        m_thumbs.set_config(config);
        return Json::object({{"ok", true}});
    }
    if (command == "thumb") {
        std::vector<std::string> paths;
        if (request.contains("paths") && request["paths"].isArray()) {
            const auto& arr = request["paths"].toArray();
            paths.reserve(std::min<size_t>(arr.size(), 40));
            for (const Json& v : arr) {
                if (v.isString() && !v.toString().empty()) {
                    paths.push_back(v.toString());
                    if (paths.size() >= 40)
                        break;
                }
            }
        }
        size_t pending = 0;
        const auto ready = m_thumbs.lookup_or_enqueue(paths, &pending);
        Json items = Json::object();
        for (const auto& [src, thumb] : ready)
            items.insert(src, thumb);
        return Json::object({{"ok", true}, {"items", items}, {"pending", static_cast<int64_t>(pending)}});
    }
    if (command == "prune_clipboard") {
        m_clipboard_store.set_config(SearchConfig::load());
        m_clipboard_store.prune();
        return Json::object({{"ok", true}});
    }
    if (command == "vacuum") {
        std::unique_lock<std::mutex> guard(m_reindex_lock, std::try_to_lock);
        if (!guard.owns_lock() || m_index_store.is_indexing()) {
            return Json::object({{"ok", false},
                                 {"error", "indexing"}});
        }
        const bool ok = m_index_store.vacuum();
        Json reply = Json::object();
        reply.insert("ok", ok);
        if (ok)
            reply.insert("stats", m_index_store.get_stats());
        else
            reply.insert("error", "vacuum_failed");
        return reply;
    }
    if (command == "clear_clipboard") {
        m_clipboard_store.clear();
        return Json::object({{"ok", true}});
    }
    Json reply = Json::object();
    reply.insert("ok", false);
    reply.insert("error", "Unknown command: " + command);
    return reply;
}

void SearchDaemon::run_reindex()
{
    std::unique_lock<std::mutex> guard(m_reindex_lock, std::try_to_lock);
    if (!guard.owns_lock())
        return;
    m_index_store.set_config(SearchConfig::load());
    m_index_store.rebuild_index(&m_stop);
}

void SearchDaemon::request_reindex()
{
    {
        const std::lock_guard<std::mutex> guard(m_wake_lock);
        m_requested = true;
    }
    m_wake.notify_one();
}

void SearchDaemon::reindex_loop()
{
    // Refresh every 30 minutes to catch anything missed outside the watch limits.
    while (!m_stop) {
        run_reindex();
        std::unique_lock<std::mutex> guard(m_wake_lock);
        m_wake.wait_for(guard, std::chrono::minutes(30), [this] { return m_stop || m_requested; });
        m_requested = false;
    }
}

void SearchDaemon::shut_down()
{
    {
        const std::lock_guard<std::mutex> guard(m_wake_lock);
        m_stop = true;
    }
    m_wake.notify_all();
    m_ipc.stop();
    m_watcher.stop();
    m_thumbs.stop();
    if (m_indexer.joinable())
        m_indexer.join();
}

void SearchDaemon::run()
{
    m_ipc.start();
    m_watcher.start();
    m_indexer = std::thread([this] { reindex_loop(); });

    g_stop = &m_stop;
    struct sigaction action {};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);

    while (!m_stop)
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

    shut_down();
    g_stop = nullptr;
}

int daemon_main(int argc, char** argv)
{
    std::signal(SIGPIPE, SIG_IGN);
    bool once = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--once")
            once = true;
        else if (argument == "--help" || argument == "-h") {
            use_language(SearchConfig::load().ui_language);
            std::cout << tr("Usage:") << " " << kDaemonName << " [-h] [--once]\n";
            return 0;
        } else {
            use_language(SearchConfig::load().ui_language);
            std::cerr << kDaemonName << ": " << format(tr("unknown option: {option}"), {{"option", argument}})
                      << "\n";
            return 2;
        }
    }

    if (!migrate_from_legacy())
        return 1;
    ensure_private_storage();

    if (once) {
        SearchConfig config = SearchConfig::load();
        FileIndexStore store(config);
        const int64_t count = store.rebuild_index();
        use_language(config.ui_language);
        std::cout << trn("{n} entry indexed", "{n} entries indexed", count) << ": " << store.db_path().string() << "\n";
        return 0;
    }

    SearchDaemon daemon;
    daemon.run();
    return 0;
}

} // namespace search_core
