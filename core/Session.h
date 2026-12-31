// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Types.h"
#include <chrono>
#include <optional>
namespace aw {
class Session {
  public:
    using Clock = std::chrono::steady_clock;
    State state() const {
        return state_;
    }
    void discover() {
        if (state_ == State::idle)
            state_ = State::discovering;
    }
    void beginPairing();
    void connected(Clock::time_point);
    void received(Clock::time_point);
    // The PC sends encoded blocks even during silence. Control traffic and
    // UDP feedback must not mask a lost PC-to-phone media path.
    void receivedAudio(Clock::time_point now) {
        lastAudio_ = now;
    }
    void audioSent(bool success, Clock::time_point now) {
        if (success) {
            firstSendFailure_.reset();
            writesStalled_ = false;
        } else if (!firstSendFailure_)
            firstSendFailure_ = now;
        else
            writesStalled_ = now - *firstSendFailure_ >= std::chrono::seconds(3);
    }
    bool audioStalled(Clock::time_point now) const {
        return state_ == State::connected && (now - lastAudio_ >= std::chrono::seconds(3) || writesStalled_);
    }
    void lost(Clock::time_point);
    void disconnect();
    bool retryDue(Clock::time_point) const;
    void retryFailed(Clock::time_point);
    void networkAvailable(Clock::time_point now) {
        if (state_ == State::reconnecting)
            retry_ = now;
    }
    bool timedOut(Clock::time_point) const;
    int attempts() const {
        return attempts_;
    }

  private:
    State state_ = State::idle;
    int attempts_ = 0;
    Clock::time_point retry_{}, lastReceived_{}, lastAudio_{};
    std::optional<Clock::time_point> firstSendFailure_;
    bool writesStalled_ = false;
};
} // namespace aw
