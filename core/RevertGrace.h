// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Types.h"
#include <chrono>
#include <optional>
namespace aw {
// Delays restoring Windows' previous default audio devices briefly while a dropped
// connection is reconnecting, so transient Wi-Fi glitches and UDP stall recoveries
// do not knock PC sound off the iPhone. Deliberate disconnects still revert at once.
class RevertGrace {
  public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto defaultGrace = std::chrono::seconds(8);

    explicit RevertGrace(Clock::duration grace = defaultGrace) : grace_(grace) {}

    bool update(State state, bool autoRevert, Clock::time_point now) {
        if (state == State::connected) {
            wasConnected_ = true;
            deadline_.reset();
            return false;
        }
        if (!autoRevert) {
            wasConnected_ = false;
            deadline_.reset();
            return false;
        }
        if (state == State::reconnecting) {
            if (wasConnected_) {
                wasConnected_ = false;
                deadline_ = now + grace_;
                return false;
            }
            if (deadline_ && now >= *deadline_) {
                deadline_.reset();
                return true;
            }
            return false;
        }
        // Any non-connected, non-reconnecting state (such as a deliberate disconnect
        // to idle) restores immediately if connected or still holding defaults.
        const bool shouldRevert = wasConnected_ || deadline_.has_value();
        wasConnected_ = false;
        deadline_.reset();
        return shouldRevert;
    }

    void cancel() {
        deadline_.reset();
    }

    bool pending() const {
        return deadline_.has_value();
    }

  private:
    Clock::duration grace_;
    bool wasConnected_ = false;
    std::optional<Clock::time_point> deadline_;
};
} // namespace aw
