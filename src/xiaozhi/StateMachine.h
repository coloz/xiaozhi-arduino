#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "Types.h"

namespace xiaozhi {

class StateMachine {
public:
    using Listener = std::function<void(State old_state, State new_state)>;

    StateMachine() = default;
    StateMachine(const StateMachine&) = delete;
    StateMachine& operator=(const StateMachine&) = delete;

    State state() const;
    bool canTransitionTo(State target) const;
    bool transitionTo(State target);
    int addListener(Listener listener);
    void removeListener(int listener_id);

    static bool isValidTransition(State from, State to);

private:
    mutable std::mutex mutex_;
    using ListenerList = std::vector<std::pair<int, Listener>>;
    std::atomic<State> state_{State::Unknown};
    // Registration is infrequent; publish an immutable snapshot there so
    // transitions need no heap allocation or std::function copy.
    std::shared_ptr<const ListenerList> listeners_;
    int next_listener_id_ = 1;
};

}  // namespace xiaozhi
