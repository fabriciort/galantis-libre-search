#include "preview.h"

#include "controller.h"
#include "i18n.h"
#include "isolated.h"
#include "text.h"

#include <unistd.h>

#include <algorithm>
#include <utility>

namespace search_core {
namespace {

constexpr int64_t kMaxSide = 2048;

// The interface deletes each file as it reads it; this covers one that ended first.
void remove_leftovers()
{
    std::error_code error;
    for (fs::directory_iterator entry(xdg_runtime_dir(), error), end; !error && entry != end;
         entry.increment(error)) {
        if (starts_with(entry->path().filename().string(), kPreviewPrefix)) {
            std::error_code ignored;
            fs::remove(entry->path(), ignored);
        }
    }
}

} // namespace

PreviewWorker::PreviewWorker(Reply reply)
    : m_reply(std::move(reply))
{
    remove_leftovers();
    m_thread = std::thread([this] { run(); });
}

PreviewWorker::~PreviewWorker()
{
    {
        const std::lock_guard<std::mutex> guard(m_mutex);
        m_stop = true;
        m_cancel = true;
    }
    m_wake.notify_one();
    m_thread.join();
    remove_leftovers();
}

void PreviewWorker::show(SearchResult result, Json request)
{
    {
        const std::lock_guard<std::mutex> guard(m_mutex);
        m_next = Job{std::move(result), std::move(request)};
        m_cancel = true;
    }
    m_wake.notify_one();
}

void PreviewWorker::run()
{
    for (;;) {
        std::optional<Job> job;
        {
            std::unique_lock<std::mutex> guard(m_mutex);
            m_wake.wait(guard, [this] { return m_stop || m_next; });
            if (m_stop)
                return;
            job = std::exchange(m_next, std::nullopt);
            m_cancel = false;
        }
        try {
            prepare(*job);
        } catch (const std::exception&) {
            // The card keeps "Carregando…"; the next request starts clean.
        }
    }
}

void PreviewWorker::prepare(const Job& job)
{
    const auto answer = [&](const char* op, const Json& extra) {
        Json reply = Json::object({{"op", op}, {"id", job.request["id"]}, {"index", job.request["index"]}});
        for (const auto& [key, value] : extra.toObject())
            reply.insert(key, value);
        m_reply(reply);
    };
    Json content = preview(job.result, &m_cancel);
    if (m_cancel)
        return;
    // First the text and the space for the picture, then the picture.
    answer("preview", content);
    if (!content.contains("image"))
        return;

    std::error_code error;
    const fs::path source = fs::canonical(fs::path(json_string(job.result.payload, "path")), error);
    const auto side = [&](const char* name) {
        return std::to_string(std::clamp<int64_t>(job.request[name].toInt(592), 16, kMaxSide));
    };
    const fs::path output = xdg_runtime_dir()
        / (std::string(kPreviewPrefix) + std::to_string(::getpid()) + "-" + std::to_string(++m_count));
    const bool ok = !error
        && run_thumbnailer({"pixels", side("width"), side("height")}, source, output,
                           std::chrono::milliseconds(5000), &m_cancel);
    if (ok) {
        answer("preview_pixels", Json::object({{"file", output.string()}}));
    } else if (!m_cancel) {
        const std::string body = json_string(content, "body");
        answer("preview", Json::object({{"body", std::string(tr("This image could not be shown.")) + "\n" + body}}));
    }
}

} // namespace search_core
