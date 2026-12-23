// Background indexing and clipboard daemon .
#pragma once

#include "clipboard_store.h"
#include "config.h"
#include "indexer.h"
#include "ipc.h"
#include "json_util.h"
#include "thumbs.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace search_core {

class SearchDaemon
{
public:
    explicit SearchDaemon(std::optional<SearchConfig> config = std::nullopt);
    ~SearchDaemon();
    SearchDaemon(const SearchDaemon&) = delete;
    SearchDaemon& operator=(const SearchDaemon&) = delete;

    Json handle_ipc(const Json& request);
    void run();
    // Makes run() return; safe from any thread.
    void stop() { m_stop = true; }

private:
    const SearchConfig m_config; // as loaded at start; the stores keep the current one
    FileIndexStore m_index_store;
    ClipboardStore m_clipboard_store;
    LinuxInotifyWatcher m_watcher;
    ThumbnailWorkerPool m_thumbs;
    std::atomic<bool> m_stop{false};
    std::mutex m_reindex_lock;
    std::mutex m_wake_lock;
    std::condition_variable m_wake;
    bool m_requested = false;
    std::thread m_indexer;
    UnixIpcServer m_ipc;

    void run_reindex();
    void request_reindex();
    void reindex_loop();
    void shut_down();
};

int daemon_main(int argc, char** argv);

} // namespace search_core
