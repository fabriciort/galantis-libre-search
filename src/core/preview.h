// The preview worker behind Ctrl+Y.
#pragma once

#include "engine.h"
#include "json_util.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace search_core {

// What Ctrl+Y shows, prepared outside the thread that answers the keyboard.
// Only the last request matters: a new one cancels the one in progress.
class PreviewWorker
{
public:
    using Reply = std::function<void(const Json&)>;

    explicit PreviewWorker(Reply reply);
    ~PreviewWorker();
    PreviewWorker(const PreviewWorker&) = delete;
    PreviewWorker& operator=(const PreviewWorker&) = delete;

    // `request` is the message of the interface: id, index and the size in
    // pixels (width, height) available for a picture.
    void show(SearchResult result, Json request);

private:
    struct Job {
        SearchResult result;
        Json request;
    };

    Reply m_reply;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::optional<Job> m_next;
    bool m_stop = false;
    std::atomic<bool> m_cancel{false};
    unsigned m_count = 0;
    std::thread m_thread;

    void run();
    void prepare(const Job& job);
};

} // namespace search_core
