#include "ipc.h"

#include "identity.h"
#include "text.h"
#include "url.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <stdexcept>

namespace search_core {
namespace {

sockaddr_un make_address(const fs::path& path)
{
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    const std::string text = path.string();
    if (text.size() >= sizeof address.sun_path)
        throw std::runtime_error("AF_UNIX path too long: " + text);
    std::memcpy(address.sun_path, text.c_str(), text.size() + 1);
    return address;
}

void set_timeout(int descriptor, double seconds)
{
    timeval timeout {};
    timeout.tv_sec = static_cast<time_t>(seconds);
    timeout.tv_usec = static_cast<suseconds_t>((seconds - static_cast<double>(timeout.tv_sec)) * 1e6);
    ::setsockopt(descriptor, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    ::setsockopt(descriptor, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
}

// The directory already keeps other users out. This also covers a runtime
// directory with loose permissions and a socket planted by someone else.
bool peer_is_same_user(int descriptor)
{
    ucred peer {};
    socklen_t length = sizeof peer;
    return ::getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED, &peer, &length) == 0
        && peer.uid == ::getuid();
}

// Reads until `complete` or the end of the stream. False on an error, on a
// message above `limit` or when the whole message takes longer than `seconds`.
template <typename Complete>
bool receive(int descriptor, std::string& data, size_t limit, double seconds, Complete complete)
{
    const auto deadline = std::chrono::steady_clock::now()
        + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(seconds));
    char buffer[8192];
    while (!complete(data)) {
        const ssize_t length = ::recv(descriptor, buffer, sizeof buffer, 0);
        if (length == 0)
            return true;
        if (length < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        data.append(buffer, static_cast<size_t>(length));
        if (data.size() > limit || std::chrono::steady_clock::now() > deadline)
            return false;
    }
    return true;
}

bool send_all(int descriptor, std::string_view text)
{
    size_t sent = 0;
    while (sent < text.size()) {
        const ssize_t written = ::send(descriptor, text.data() + sent, text.size() - sent, MSG_NOSIGNAL);
        if (written < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        sent += static_cast<size_t>(written);
    }
    return true;
}

} // namespace

fs::path ui_socket_path()
{
    return xdg_runtime_dir() / (std::string(kPackage) + "-ui.sock");
}

fs::path daemon_socket_path()
{
    return xdg_runtime_dir() / (std::string(kPackage) + "-daemon.sock");
}

std::optional<Json> send_ipc_message(const fs::path& path, const Json& payload, double timeout)
{
    if (!path_exists(path))
        return std::nullopt;
    const int client = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (client < 0)
        return std::nullopt;
    set_timeout(client, timeout);
    const sockaddr_un address = make_address(path);
    if (::connect(client, reinterpret_cast<const sockaddr*>(&address), sizeof address) < 0
        || !peer_is_same_user(client)) {
        ::close(client);
        return std::nullopt;
    }
    const std::string line = json_dump_line(payload) + "\n";
    if (!send_all(client, line)) {
        ::close(client);
        return std::nullopt;
    }
    std::string data;
    // Each read may wait for `timeout`; the whole reply gets a little more.
    const bool received = receive(client, data, kMaxIpcReply, timeout * 2.0 + 1.0,
                                  [](const std::string&) { return false; });
    ::close(client);
    if (!received)
        return std::nullopt;
    const std::string raw = strip(utf8_sanitize(data, true));
    if (raw.empty())
        return Json::object();
    auto parsed = Json::parse(raw);
    if (!parsed)
        return std::nullopt;
    return parsed;
}

UnixIpcServer::UnixIpcServer(fs::path path, Handler handler)
    : m_path(std::move(path))
    , m_handler(std::move(handler))
{
}

UnixIpcServer::~UnixIpcServer()
{
    stop();
}

void UnixIpcServer::start()
{
    std::error_code error;
    if (path_exists(m_path))
        fs::remove(m_path, error);
    fs::create_directories(m_path.parent_path(), error);

    m_socket = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (m_socket < 0)
        throw std::runtime_error(std::string("socket: ") + std::strerror(errno));
    const sockaddr_un address = make_address(m_path);
    // bind() creates the file with the mode of the descriptor, so there is no
    // moment in which the socket is open to others.
    ::fchmod(m_socket, 0600);
    if (::bind(m_socket, reinterpret_cast<const sockaddr*>(&address), sizeof address) < 0) {
        const std::string message = std::string("bind: ") + std::strerror(errno);
        ::close(m_socket);
        m_socket = -1;
        throw std::runtime_error(message);
    }
    ::chmod(m_path.c_str(), 0600);
    if (::listen(m_socket, 16) < 0) {
        const std::string message = std::string("listen: ") + std::strerror(errno);
        ::close(m_socket);
        m_socket = -1;
        throw std::runtime_error(message);
    }
    m_stop = false;
    m_thread = std::thread([this] { serve(); });
}

void UnixIpcServer::serve()
{
    while (!m_stop) {
        struct pollfd descriptor {
            m_socket, POLLIN, 0
        };
        const int ready = poll(&descriptor, 1, 500);
        if (ready <= 0)
            continue;
        const int connection = ::accept4(m_socket, nullptr, nullptr, SOCK_CLOEXEC);
        if (connection < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (!peer_is_same_user(connection)) {
            ::close(connection);
            continue;
        }
        set_timeout(connection, 1.5);
        std::string data;
        const bool received = receive(connection, data, kMaxIpcRequest, 3.0, [](const std::string& text) {
            return text.size() >= 2 && text.back() == '\n';
        });
        if (!received) {
            ::close(connection);
            continue;
        }
        Json response;
        try {
            const std::string text = strip(utf8_sanitize(data, true));
            auto parsed = Json::parse(text.empty() ? std::string("{}") : text);
            if (!parsed)
                throw std::runtime_error("Expecting value");
            response = m_handler(*parsed);
        } catch (const std::exception& error) {
            response = Json::object();
            response.insert("ok", false);
            response.insert("error", error.what());
        }
        const std::string reply = json_dump_line(response) + "\n";
        send_all(connection, reply);
        ::close(connection);
    }
}

void UnixIpcServer::stop()
{
    m_stop = true;
    // Wakes serve(). The descriptor is closed only after the thread ends: its
    // number could be reused while the thread still waits on it.
    if (m_socket >= 0)
        ::shutdown(m_socket, SHUT_RDWR);
    if (m_thread.joinable())
        m_thread.join();
    if (m_socket >= 0) {
        ::close(m_socket);
        m_socket = -1;
    }
    std::error_code error;
    if (path_exists(m_path))
        fs::remove(m_path, error);
}

std::pair<std::string, std::string> parse_search_uri(std::string_view uri)
{
    const UrlParts parsed = urlsplit(uri);
    const QueryPairs params = parse_qs(parsed.query);
    auto first = [&](std::string_view name) -> std::optional<std::string> {
        for (const auto& [key, value] : params) {
            if (key == name)
                return value;
        }
        return std::nullopt;
    };
    std::string q = first("q").value_or(first("query").value_or(""));
    std::string mode;
    if (const auto given = first("mode")) {
        mode = *given;
    } else {
        static const std::string_view known[] = {"apps", "files", "actions", "clipboard"};
        mode = "all";
        for (const std::string_view candidate : known) {
            if (parsed.netloc == candidate) {
                mode = parsed.netloc;
                break;
            }
        }
    }
    if (q.empty() && !parsed.path.empty() && parsed.path != "/") {
        const size_t start = parsed.path.find_first_not_of('/');
        q = percent_decode(start == std::string::npos ? std::string_view() : std::string_view(parsed.path).substr(start));
    }
    return {q, mode};
}

} // namespace search_core
