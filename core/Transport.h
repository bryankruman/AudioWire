// SPDX-License-Identifier: GPL-3.0-or-later
// AOO integration adapted from SonoBus by Jesse Chappell (Sonosaurus LLC).
#pragma once
#include "Types.h"
#include <aoo/aoo.hpp>
#include <atomic>
#include <functional>
#include <optional>
namespace aw {
class Transport {
  public:
    Transport(Role, Quality, double rate, int maxFrames, std::function<void(const char*, int)> send);
    ~Transport();
    void start();
    void stop();
    // Network thread, with process() detached. Preserve the peer and learned reserve.
    void resetPhoneAudio(double sampleRate);
    void setQuality(Quality);
    void setBufferMs(int);
    void process(const float* const* input, float* const* output, int frames) noexcept;
    // The same with a given OSC time, so a test can run minutes of audio in seconds.
    void process(const float* const* input, float* const* output, int frames, std::uint64_t oscTime) noexcept;
    // True only for audio data accepted by the sink, excluding pings and format messages.
    bool receive(const char*, int);
    // Monotonic packet time, also used by the simulated link.
    bool receiveAt(const char*, int, std::int64_t arrivalMs);
    void sendPending();
    std::uint64_t lostBlocks() const {
        return lost_.load();
    }
    int bufferMs() const {
        return buffer_.load();
    }
    // Times playback ran dry because nothing had arrived in time.
    std::uint64_t dropouts() const {
        return dropouts_.load();
    }
    std::uint64_t longInterruptions() const {
        return interruptions_.load();
    }
    // Includes interruptions longer than the adaptive buffer can cover.
    int longestWaitMs() const {
        return longestWait_.load();
    }
    // Blocks the other device says it lost of what this one sent.
    std::uint64_t remoteLostBlocks() const {
        return remoteLost_.load();
    }

  private:
    static int32_t reply(void*, const char*, int32_t);
    static int32_t events(void*, const aoo_event**, int32_t);
    std::int64_t playedMs() const {
        return played_.load(std::memory_order_relaxed) * 1000 / rate_;
    }
    void restart(int ms);
    void noteArrival(std::int64_t arrivalMs);
    void adaptBuffer();
    aoo::isource::pointer source_;
    aoo::isink::pointer sink_;
    Role role_;
    int channels_, rate_, maxFrames_;
    // Only the audio thread touches the partial phone blocks.
    std::vector<float> microphone_, left_, right_;
    int captured_ = 0, remaining_ = 0;
    std::function<void(const char*, int)> send_;
    std::atomic<std::uint64_t> lost_{0}, interruptions_{0};
    std::atomic<std::uint64_t> dropouts_{0}, remoteLost_{0};
    std::atomic<int> buffer_{40}, longestWait_{0};
    // Audio played so far, and how much of the latest was silence. Written by the audio
    // thread; the network thread uses the first as its clock.
    std::atomic<std::int64_t> played_{0}, quiet_{0};
    // Everything below belongs to the network thread.
    static constexpr int comfortable = 80;
    int baselineMs_ = 40, applied_ = 40;
    std::optional<Quality> quality_;
    bool automatic_ = true;
    enum class Dry { no, waiting, stalled, missing } dry_ = Dry::no;
    std::int64_t lastArrival_ = -1, resumedAt_ = 0, periodStart_ = 0, minuteStart_ = 0;
    std::uint64_t seenLost_ = 0, lostThisMinute_ = 0;
    int neededNow_ = 0, neededBefore_ = 0;
    std::int64_t previousLongWait_ = -1;
};
} // namespace aw
