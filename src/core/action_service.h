// The only contact between the search and galantis-libre-actions, the service that
// runs actions. The contract is in docs/ARCHITECTURE.md. Without the service,
// the catalog is empty and nothing of it appears in the interface.
#pragma once

#include "actions.h"
#include "json_util.h"
#include "platform.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace search_core {

inline constexpr int kActionProtocol = 1;

fs::path action_socket_path();

// What the service offers now. Safe to use from several threads.
class ActionCatalog
{
public:
    explicit ActionCatalog(fs::path socket = {});

    // Looks for the service, and asks for its actions when it has just started or
    // the ones known are older than `max_age`. Otherwise costs one lstat(), so
    // it may be called at every key. True when the actions changed.
    bool refresh(std::chrono::seconds max_age);
    std::vector<ActionItem> actions() const;
    bool available() const;

private:
    struct Offer {
        std::string raw;
        std::vector<ActionItem> actions;
    };

    fs::path m_socket;
    mutable std::mutex m_mutex;
    std::shared_ptr<const Offer> m_offer; // null: no service
    std::pair<ino_t, int64_t> m_identity{0, 0};
    std::chrono::steady_clock::time_point m_asked{};

    std::shared_ptr<const Offer> ask() const;
};

struct ActionUpdate {
    enum class State { Running, Done, Failed, Cancelled };
    State state = State::Failed;
    std::string message; // in the language in use, may be empty when done
};

// Asks the service to run actions and follows them on their own threads.
class ActionRunner
{
public:
    // Called from the thread of the action: Running at most once, when it is
    // not immediate, and then one final state.
    using Report = std::function<void(const ActionUpdate&)>;

    explicit ActionRunner(fs::path socket = {});
    // Stops following. An action already started goes on in the service.
    ~ActionRunner();
    ActionRunner(const ActionRunner&) = delete;
    ActionRunner& operator=(const ActionRunner&) = delete;

    // Returns the identifier used by cancel().
    std::string run(const std::string& action, const Json& values, Report report);
    void cancel(const std::string& run);

private:
    struct Run {
        std::string id;
        bool cancelled = false;
        std::atomic<bool> finished{false};
        std::thread thread;
    };

    fs::path m_socket;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stop = false;
    std::list<Run> m_runs;

    void follow(Run& run, const std::string& action, const Json& values, const Report& report);
};

} // namespace search_core
