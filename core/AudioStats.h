// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "AudioRing.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>

namespace aw {
// One audio writer. Publish only once per callback, never allocate or lock on that thread.
struct PeakStats {
    std::atomic<float> peak{0};
    std::atomic<std::uint64_t> aboveFullScale{0};

    void observe(const float* const* data, int channels, int frames) noexcept {
        float highest = 0;
        unsigned above = 0;
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < frames; ++i) {
                const float value = std::abs(data[ch][i]);
                highest = std::max(highest, value);
                above += value > 1.0f;
            }
        if (highest > peak.load(std::memory_order_relaxed))
            peak.store(highest, std::memory_order_relaxed);
        if (above)
            aboveFullScale.fetch_add(above, std::memory_order_relaxed);
    }
    void reset() {
        peak = 0;
        aboveFullScale = 0;
    }
    std::string describe() const {
        return std::to_string(peak.load()) + " peak, " + std::to_string(aboveFullScale.load()) +
               " samples above full scale";
    }
};

// Capture thread writes stereo pairs. The Windows 10 ms clock consumes them together.
class SpeakerCapture {
  public:
    std::atomic<std::uint64_t> empty{0}, partial{0}, trims{0}, droppedFrames{0}, discontinuities{0};
    void reset() {
        for (auto& channel : ring_)
            channel.discard(channel.available());
        empty = partial = trims = droppedFrames = discontinuities = 0;
        primed_ = false;
        emptyTicks_ = 0;
    }
    std::size_t available() const {
        return std::min(ring_[0].available(), ring_[1].available());
    }
    void write(const float* left, const float* right, std::size_t count) noexcept {
        const auto room = capacity - std::max(ring_[0].available(), ring_[1].available());
        const auto accepted = std::min(count, room);
        ring_[0].write(left, accepted);
        ring_[1].write(right, accepted);
        if (accepted < count)
            droppedFrames += count - accepted;
    }
    void read(float* left, float* right) noexcept {
        constexpr std::size_t block = 480, target = 960, maximum = 2400;
        std::fill_n(left, block, 0.f);
        std::fill_n(right, block, 0.f);
        auto ready = available();
        if (!primed_ && ready < target)
            return;
        primed_ = true;
        if (ready > maximum) {
            for (auto& channel : ring_)
                channel.discard(ready - target);
            droppedFrames += ready - target;
            ready = target;
            ++trims;
        }
        if (!ready) {
            ++empty;
            if (++emptyTicks_ >= 3)
                primed_ = false;
            return;
        }
        emptyTicks_ = 0;
        const auto count = std::min(ready, block);
        ring_[0].read(left, count);
        ring_[1].read(right, count);
        if (count < block) {
            const auto fade = std::min<std::size_t>(count, 16);
            for (std::size_t i = 0; i < fade; ++i) {
                const auto gain = static_cast<float>(fade - 1 - i) / static_cast<float>(fade);
                left[count - fade + i] *= gain;
                right[count - fade + i] *= gain;
            }
            ++partial;
            primed_ = false;
        }
    }

  private:
    static constexpr std::size_t capacity = 48000;
    AudioRing<capacity> ring_[2];
    bool primed_ = false;
    int emptyTicks_ = 0;
};
} // namespace aw
