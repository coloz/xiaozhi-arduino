#include "StateMachine.h"

#include <algorithm>
#include <limits>

namespace xiaozhi {

State StateMachine::state() const { return state_.load(std::memory_order_acquire); }

bool StateMachine::isValidTransition(State from, State to) {
    if (static_cast<uint8_t>(from) > static_cast<uint8_t>(State::Notifying) ||
        static_cast<uint8_t>(to) > static_cast<uint8_t>(State::Notifying)) {
        return false;
    }
    if (from == to) {
        return true;
    }
    // FatalError is an emergency sink and must be reachable from every live state.
    if (to == State::FatalError) {
        return from != State::FatalError;
    }

    switch (from) {
        case State::Unknown:
            return to == State::Starting;
        case State::Starting:
            return to == State::WifiConfiguring || to == State::Activating;
        case State::WifiConfiguring:
            return to == State::Activating || to == State::AudioTesting;
        case State::AudioTesting:
            return to == State::WifiConfiguring;
        case State::Activating:
            return to == State::Upgrading || to == State::Idle || to == State::WifiConfiguring;
        case State::Upgrading:
            return to == State::Idle || to == State::Activating;
        case State::Idle:
            return to == State::Connecting || to == State::Listening || to == State::Speaking ||
                   to == State::Notifying || to == State::Activating || to == State::Upgrading ||
                   to == State::WifiConfiguring;
        case State::Connecting:
            return to == State::Idle || to == State::Listening;
        case State::Listening:
            return to == State::Speaking || to == State::Idle;
        case State::Speaking:
            return to == State::Listening || to == State::Idle;
        case State::Notifying:
            return to == State::Idle;
        case State::FatalError:
            return false;
    }
    return false;
}

bool StateMachine::canTransitionTo(State target) const {
    return isValidTransition(state(), target);
}

bool StateMachine::transitionTo(State target) {
    State previous;
    std::shared_ptr<const ListenerList> listeners;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        previous = state_.load(std::memory_order_relaxed);
        if (!isValidTransition(previous, target)) {
            return false;
        }
        if (previous == target) {
            return true;
        }
        state_.store(target, std::memory_order_release);
        listeners = listeners_;
    }

    if (listeners) {
        for (const auto& item : *listeners) {
            if (item.second) {
                item.second(previous, target);
            }
        }
    }
    return true;
}

int StateMachine::addListener(Listener listener) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!listener || next_listener_id_ == std::numeric_limits<int>::max()) {
        return 0;
    }
    const int id = next_listener_id_++;
    auto next =
        listeners_ ? std::make_shared<ListenerList>(*listeners_) : std::make_shared<ListenerList>();
    next->emplace_back(id, std::move(listener));
    listeners_ = std::move(next);
    return id;
}

void StateMachine::removeListener(int listener_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!listeners_ ||
        std::none_of(listeners_->begin(), listeners_->end(),
                     [listener_id](const auto& item) { return item.first == listener_id; })) {
        return;
    }
    auto next = std::make_shared<ListenerList>(*listeners_);
    next->erase(
        std::remove_if(next->begin(), next->end(),
                       [listener_id](const auto& item) { return item.first == listener_id; }),
        next->end());
    listeners_ = std::move(next);
}

}  // namespace xiaozhi
