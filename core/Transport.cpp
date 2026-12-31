// SPDX-License-Identifier: GPL-3.0-or-later
// AOO integration adapted from SonoBus by Jesse Chappell (Sonosaurus LLC).
#include "Transport.h"
#include <algorithm>
#include <aoo/aoo_opus.h>
#include <aoo/aoo_pcm.h>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
namespace aw {
Transport::Transport(Role r, Quality q, double rate, int frames, std::function<void(const char*, int)> send)
    : role_(r), channels_(r == Role::pc ? 2 : 1), rate_(static_cast<int>(rate)),
      maxFrames_(std::clamp(r == Role::phone ? rate_ / 100 : frames, 1, 4096)), send_(std::move(send)) {
    if (role_ == Role::phone) {
        microphone_.resize(maxFrames_);
        left_.resize(maxFrames_);
        right_.resize(maxFrames_);
    }
    static std::once_flag init;
    std::call_once(init, [] { aoo_initialize(); });
    source_.reset(aoo::isource::create(1));
    sink_.reset(aoo::isink::create(1));
    if (!source_ || !sink_ || !source_->setup(rate_, maxFrames_, channels_) ||
        !sink_->setup(rate_, maxFrames_, r == Role::pc ? 1 : 2))
        throw std::runtime_error("Audio engine could not start");
    source_->set_dynamic_resampling(1);
    sink_->set_dynamic_resampling(1);
    sink_->set_buffersize(applied_);
    source_->set_buffersize(30);
    source_->set_packetsize(1100);
    source_->set_respect_codec_change_requests(0);
    setQuality(q);
}
Transport::~Transport() {
    stop();
}
void Transport::start() {
    source_->add_sink(this, 1, reply);
    source_->start();
}
void Transport::stop() {
    if (source_) {
        source_->stop();
        source_->remove_all();
    }
    if (sink_)
        sink_->uninvite_all();
}
void Transport::resetPhoneAudio(double sampleRate) {
    // Reset the codec clocks and both queues, including any partial microphone
    // block. Keep the remote format so compact packets still work after a pause.
    const auto elapsed = playedMs();
    rate_ = static_cast<int>(sampleRate);
    maxFrames_ = std::clamp(rate_ / 100, 1, 4096);
    microphone_.resize(maxFrames_);
    left_.resize(maxFrames_);
    right_.resize(maxFrames_);
    captured_ = remaining_ = 0;
    played_ = elapsed * rate_ / 1000;
    quiet_ = 0;
    dry_ = Dry::no;
    if (!source_->setup(rate_, maxFrames_, 1) || !sink_->setup(rate_, maxFrames_, 2))
        throw std::runtime_error("iPhone audio could not restart");
}
void Transport::setQuality(Quality q) {
    if (quality_ == q)
        return; // Setting the format again restarts the stream, which is heard as a gap.
    auto p = preset(q);
    baselineMs_ = p.bufferMs;
    if (automatic_ && buffer_ < baselineMs_) {
        restart(baselineMs_);
    }
    if (p.pcm) {
        aoo_format_pcm f{{AOO_CODEC_PCM, channels_, 48000, 480}, AOO_PCM_INT16};
        if (!source_->set_format(f.header))
            throw std::runtime_error("Audio quality unavailable");
    } else {
        aoo_format_opus f{{AOO_CODEC_OPUS, channels_, 48000, 480},
                          role_ == Role::pc ? p.speakerBitrate : p.micBitrate,
                          5,
                          role_ == Role::pc ? OPUS_SIGNAL_MUSIC : OPUS_SIGNAL_VOICE,
                          OPUS_APPLICATION_AUDIO};
        if (!source_->set_format(f.header))
            throw std::runtime_error("Audio quality unavailable");
    }
    quality_ = q;
}
void Transport::setBufferMs(int ms) {
    if (ms == 0 && automatic_)
        return; // Saving other settings must not discard what was learned about the network.
    automatic_ = ms == 0;
    const int wanted = ms == 0 ? baselineMs_ : std::clamp(ms, 10, 100);
    if (wanted != buffer_)
        restart(wanted);
}
// AOO empties its queue and starts over whenever the size changes, which is heard as
// a gap unless playback has already stopped or there is nothing to hear.
void Transport::restart(int ms) {
    buffer_ = ms;
    // One millisecond less is the same number of blocks, but AOO ignores an unchanged size.
    applied_ = applied_ == ms ? ms - 1 : ms;
    sink_->set_buffersize(applied_);
}
void Transport::process(const float* const* in, float* const* out, int n) noexcept {
    process(in, out, n, aoo_osctime_get());
}
void Transport::process(const float* const* in, float* const* out, int n, std::uint64_t t) noexcept {
    if (n <= 0)
        return;
    const int outChannels = role_ == Role::pc ? 1 : 2;
    for (int ch = 0; ch < outChannels; ++ch)
        std::fill_n(out[ch], n, 0.0f);
    // AOO estimates clock drift assuming each call advances by exactly its setup block size.
    // iOS can change slice length without changing sample rate. Feed and drain separate
    // 10 ms blocks, timestamping their first sample even when a slice straddles a boundary.
    const auto at = [=](int offset) {
        return t + static_cast<std::uint64_t>(static_cast<std::int64_t>(offset) * 4294967296LL / rate_);
    };
    if (role_ == Role::phone) {
        for (int i = 0; i < n;) {
            const int count = std::min(n - i, maxFrames_ - captured_);
            std::copy_n(in[0] + i, count, microphone_.data() + captured_);
            captured_ += count;
            i += count;
            if (captured_ == maxFrames_) {
                const float* input[] = {microphone_.data()};
                source_->process(input, maxFrames_, at(i - maxFrames_));
                captured_ = 0;
            }
        }
        for (int i = 0; i < n;) {
            if (!remaining_) {
                float* output[] = {left_.data(), right_.data()};
                if (!sink_->process(output, maxFrames_, at(i))) {
                    std::fill(left_.begin(), left_.end(), 0.f);
                    std::fill(right_.begin(), right_.end(), 0.f);
                }
                remaining_ = maxFrames_;
            }
            const int count = std::min(n - i, remaining_);
            std::copy_n(left_.data() + maxFrames_ - remaining_, count, out[0] + i);
            std::copy_n(right_.data() + maxFrames_ - remaining_, count, out[1] + i);
            remaining_ -= count;
            i += count;
        }
    } else {
        for (int i = 0; i < n; i += maxFrames_) {
            const int count = std::min(n - i, maxFrames_);
            const float* input[] = {in[0] + i, in[1] + i};
            float* output[] = {out[0] + i};
            source_->process(input, count, at(i));
            sink_->process(output, count, at(i));
        }
    }
    float peak = 0;
    for (int ch = 0; ch < outChannels; ++ch)
        for (int i = 0; i < n; ++i)
            peak = std::max(peak, std::abs(out[ch][i]));
    quiet_.store(peak < 0.001f ? quiet_.load(std::memory_order_relaxed) + n : 0, std::memory_order_relaxed);
    played_.fetch_add(n, std::memory_order_relaxed);
}
int32_t Transport::reply(void* user, const char* data, int32_t n) {
    auto* self = static_cast<Transport*>(user);
    self->send_(data, n);
    return n;
}
bool Transport::receive(const char* data, int n) {
    using namespace std::chrono;
    return receiveAt(data, n, duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
bool Transport::receiveAt(const char* data, int n, std::int64_t arrivalMs) {
    if (!data || n <= 0)
        return false;
    int type = 0, id = 0;
    const int offset = aoo_parse_pattern(data, n, &type, &id);
    if (!offset)
        return false;
    if (type == AOO_TYPE_SOURCE) {
        source_->handle_message(data, n, this, reply);
        return false;
    }
    noteArrival(arrivalMs);
    const bool accepted = sink_->handle_message(data, n, this, reply) != 0;
    return accepted && (id == AOO_ID_NONE ||
                        (n - offset > AOO_MSG_DATA_LEN &&
                         std::memcmp(data + offset, AOO_MSG_DATA, AOO_MSG_DATA_LEN + 1) == 0));
}
int32_t Transport::events(void* user, const aoo_event** list, int32_t n) {
    auto* self = static_cast<Transport*>(user);
    for (int i = 0; i < n; ++i) {
        if (list[i]->type == AOO_BLOCK_LOST_EVENT)
            self->lost_.fetch_add(
                static_cast<std::uint64_t>(reinterpret_cast<const aoo_block_lost_event*>(list[i])->count));
        else if (list[i]->type == AOO_PING_EVENT)
            self->remoteLost_.fetch_add(static_cast<std::uint64_t>(
                std::max(0, reinterpret_cast<const aoo_ping_event*>(list[i])->lost_blocks)));
        else if (list[i]->type == AOO_SOURCE_STATE_EVENT &&
                 reinterpret_cast<const aoo_source_state_event*>(list[i])->state == AOO_SOURCE_STATE_STOP) {
            self->dropouts_.fetch_add(1);
            self->dry_ = Dry::waiting;
        }
    }
    return 0;
}
void Transport::sendPending() {
    source_->send();
    sink_->send();
    source_->handle_events(events, this);
    sink_->handle_events(events, this);
    adaptBuffer();
}
void Transport::noteArrival(std::int64_t arrivalMs) {
    // Sleeping or scanning Wi-Fi holds packets back and then delivers them together.
    // Playback only survives if the buffer holds more than the longest such wait.
    constexpr int interruption = 1000, most = 200;
    const auto now = playedMs();
    const auto wait = lastArrival_ < 0 ? 0 : std::clamp<std::int64_t>(
        arrivalMs - lastArrival_, 0, std::numeric_limits<int>::max());
    lastArrival_ = arrivalMs;
    if (dry_ == Dry::waiting) {
        // Either nothing arrived for a while, or audio kept coming but one block was missing.
        dry_ = wait > 30 ? Dry::stalled : Dry::missing;
        resumedAt_ = now;
    }
    longestWait_ = std::max(longestWait_.load(), static_cast<int>(wait));
    if (wait > interruption) {
        ++interruptions_;
        return;
    }
    const int needed = (static_cast<int>(wait) + 19) / 10 * 10;
    if (needed > most)
        return; // No reasonable buffer would have hidden this one.
    if (needed > comfortable) {
        // A delay this long is only worth it for a network that keeps doing it.
        // A periodic scan can land on opposite sides of a minute boundary.
        const bool recurring = previousLongWait_ >= 0 && arrivalMs - previousLongWait_ <= 90000;
        previousLongWait_ = arrivalMs;
        if (!recurring)
            return;
    }
    neededNow_ = std::max(neededNow_, needed);
}
void Transport::adaptBuffer() {
    constexpr int minute = 60000, period = 5 * minute;
    const auto now = playedMs();
    if (now - minuteStart_ > minute) {
        minuteStart_ = now;
        lostThisMinute_ = 0;
    }
    if (now - periodStart_ > period) { // Forget what has not happened for five to ten minutes.
        periodStart_ = now;
        neededBefore_ = neededNow_;
        neededNow_ = 0;
    }
    // Give a stall 15 ms to finish delivering what it held back.
    const bool resumed = dry_ == Dry::stalled && now - resumedAt_ >= 15;
    const bool quiet = quiet_.load(std::memory_order_relaxed) > rate_ / 2;
    // Blocks lost while audio kept arriving: asking for them again takes longer than the buffer lasts.
    const auto lost = lost_.load();
    std::uint64_t newlyLost = dry_ == Dry::no ? lost - seenLost_ : 0;
    seenLost_ = lost;
    if (dry_ == Dry::missing) {
        newlyLost = 1;
        dry_ = Dry::no;
    }
    lostThisMinute_ += newlyLost;
    const bool losing = newlyLost > 0 && lostThisMinute_ >= 3;
    if (losing)
        neededNow_ = std::max(neededNow_, comfortable);
    const int wanted = automatic_ ? std::max({baselineMs_, neededNow_, neededBefore_}) : buffer_.load();
    // After a stall, start over even at the same size: AOO otherwise keeps the late
    // audio on top of a full buffer, and the delay grows with every stall.
    if (automatic_ && (resumed || (losing && wanted > buffer_) || (quiet && wanted != buffer_)))
        restart(wanted);
    if (resumed)
        dry_ = Dry::no;
}
} // namespace aw
