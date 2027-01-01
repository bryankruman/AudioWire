// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "AudioRing.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>

namespace aw {
// The decoder can overshoot even with legal input. Use the samples already in
// this callback as lookahead. A common gain preserves the stereo image and
// avoids adding another buffer of delay. Owned by the audio thread.
class OutputLimiter {
  public:
    void reset() noexcept { gain_ = 1.f; }
    void process(float* const* data, int channels, int frames, float volume, double rate) noexcept {
        float target = 1.f, attack = 0.f;
        for (int i = 0; i < frames; ++i) {
            float peak = 0.f;
            for (int ch = 0; ch < channels; ++ch) {
                float& sample = data[ch][i];
                sample = std::isfinite(sample) ? sample * volume : 0.f;
                peak = std::max(peak, std::abs(sample));
            }
            if (peak > 1.f) {
                const float limit = 0.999f / peak;
                target = std::min(target, limit);
                // Reach each peak's safe gain no later than its sample.
                attack = std::min(attack, (limit - gain_) / (i + 1));
            }
        }
        if (target == 1.f && gain_ == 1.f)
            return;
        const float step = attack < 0.f ? attack : static_cast<float>((target - gain_) / (0.1 * rate));
        const float start = gain_;
        for (int i = 0; i < frames; ++i) {
            const float next = start + step * (i + 1);
            gain_ = attack < 0.f ? std::max(target, next) : std::min(target, next);
            for (int ch = 0; ch < channels; ++ch)
                data[ch][i] *= gain_;
        }
    }

  private:
    float gain_ = 1.f;
};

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
    std::atomic<std::uint64_t> empty{0}, partial{0}, trims{0}, droppedFrames{0}, discontinuities{0},
        corrections{0};
    void reset() {
        for (auto& channel : ring_)
            channel.discard(channel.available());
        empty = partial = trims = droppedFrames = discontinuities = 0;
        primed_ = false;
        emptyTicks_ = 0;
        corrections = 0;
        averageReady_ = 960;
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
            averageReady_ = target;
            ++trims;
        }
        if (!ready) {
            ++empty;
            if (++emptyTicks_ >= 3)
                primed_ = false;
            return;
        }
        emptyTicks_ = 0;
        // The endpoint and our 10 ms timer run on independent clocks. Average
        // out scheduling jitter. Near either edge, stretch or compress one
        // sample across a block instead of waiting for a gap or a large trim.
        averageReady_ += (static_cast<double>(ready) - averageReady_) / 50;
        const bool stretch = averageReady_ < 840 && ready >= block && ready < target;
        const bool compress = averageReady_ > 1560 && ready > target;
        if (stretch || compress) {
            const auto count = stretch ? block - 1 : block + 1;
            std::array<float, block + 1> input;
            for (int ch = 0; ch < 2; ++ch) {
                ring_[ch].read(input.data(), count);
                auto* output = ch ? right : left;
                output[0] = input[0];
                for (std::size_t i = 1; i < block - 1; ++i) {
                    const float fraction = static_cast<float>(i) / (block - 1);
                    output[i] = input[i] + fraction * (input[stretch ? i - 1 : i + 1] - input[i]);
                }
                output[block - 1] = input[count - 1];
            }
            ++corrections;
            return;
        }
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
    double averageReady_ = 960;
};
} // namespace aw
