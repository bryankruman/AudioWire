// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>

namespace aw {
// Main thread only. A system interruption and the user's background preference
// are independent. Neither a route change nor a retry may override a pause.
class PhoneAudioRecovery {
  public:
    using Clock = std::chrono::steady_clock;
    enum class Stall { none, render, microphone };

    void legacyInterruption(bool wasSuspended, bool active) {
        // A suspension notice can arrive after the app has already returned.
        if (pause_ != Pause::user)
            pause_ = wasSuspended && active ? Pause::none : Pause::legacy;
    }
    void systemDeactivated() {
        if (pause_ != Pause::user)
            pause_ = Pause::system;
    }
    void ended(bool shouldResume) {
        if (pause_ != Pause::user)
            pause_ = shouldResume ? Pause::none : Pause::user;
    }
    void becameActive() {
        // iOS can suspend the process and omit the matching end notification.
        if (pause_ == Pause::legacy)
            pause_ = Pause::none;
    }
    void requireUser() {
        pause_ = Pause::user;
    }
    void resume() {
        pause_ = Pause::none;
    }
    bool paused() const {
        return pause_ != Pause::none;
    }
    bool canStart(bool inBackground, bool allowBackground) const {
        return !paused() && (!inBackground || allowBackground);
    }
    void started(Clock::time_point now, unsigned renders, unsigned inputs) {
        render_ = {now, renders};
        input_ = {now, inputs};
    }
    Stall poll(Clock::time_point now, unsigned renders, unsigned inputs, bool expectInput) {
        if (paused())
            return Stall::none;
        // Count successful callbacks, never signal amplitude. The phone can
        // legitimately be silent for hours, including while muted.
        if (render_.stale(now, renders, std::chrono::milliseconds(1500)))
            return Stall::render;
        if (expectInput && input_.stale(now, inputs, std::chrono::seconds(3)))
            return Stall::microphone;
        return Stall::none;
    }

  private:
    enum class Pause { none, legacy, system, user } pause_ = Pause::none;
    struct Progress {
        Clock::time_point last{};
        unsigned count = 0;
        bool stale(Clock::time_point now, unsigned current, Clock::duration limit) {
            if (current != count) {
                count = current;
                last = now;
            }
            return now - last >= limit;
        }
    } render_, input_;
};
} // namespace aw
