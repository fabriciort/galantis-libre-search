// Newline-delimited JSON over AF_UNIX sockets.
#pragma once

#include "json_util.h"
#include "platform.h"

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace search_core {

fs::path ui_socket_path();
fs::path daemon_socket_path();

// Longest accepted messages. Requests are a query or a list of paths; replies
// carry results.
inline constexpr size_t kMaxIpcRequest = 1u << 20;
inline constexpr size_t kMaxIpcReply = 16u << 20;

// Sends one JSON line and reads the reply. Nullopt when the socket is absent or
// belongs to another user, the exchange times out, the reply is too long or it
// is not JSON.
std::optional<Json> send_ipc_message(const fs::path& path, const Json& payload, double timeout = 0.8);

class UnixIpcServer
{
public:
    using Handler = std::function<Json(const Json&)>;

    UnixIpcServer(fs::path path, Handler handler);
    ~UnixIpcServer();
    UnixIpcServer(const UnixIpcServer&) = delete;
    UnixIpcServer& operator=(const UnixIpcServer&) = delete;

    void start();
    void stop();

    const fs::path& path() const { return m_path; }

private:
    fs::path m_path;
    Handler m_handler;
    std::atomic<bool> m_stop{false};
    int m_socket = -1;
    std::thread m_thread;

    void serve();
};

// `<package>://search?q=foo&mode=files` -> (query, mode). The scheme is
// not checked, so a link does not depend on the name of the package.
std::pair<std::string, std::string> parse_search_uri(std::string_view uri);

} // namespace search_core
