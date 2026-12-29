// SPDX-License-Identifier: MIT
#include <windows.h>
#include "driver/shared/AwProtocol.h"
#include "driver/shared/AwSample.h"
#include "platform/windows/DriverQueue.h"
#include <cstring>
#include <iostream>
namespace {
// The queue of driver 0.1.0.0: 200 ms that overflows and never shortens itself.
struct OldDriver {
    unsigned queued = 0;
    int resets = 0, skips = 0;
    aw::DriverQueue control;
    void write() {
        queued = queued + 480 > AW_RING_SAMPLES ? AW_RING_SAMPLES : queued + 480;
    }
    void tick(unsigned recorded) {
        queued -= recorded > queued ? queued : recorded;
        switch (control.next(queued)) {
        case aw::DriverQueue::Step::restart:
            queued = 0;
            ++resets;
            write();
            write();
            [[fallthrough]];
        case aw::DriverQueue::Step::write:
            write();
            break;
        case aw::DriverQueue::Step::skip:
            ++skips;
        }
    }
};
const char* queueProblem() {
    for (int idle = 0; idle < 200; ++idle) {
        OldDriver d;
        for (int i = 0; i < idle; ++i)
            d.tick(0);
        if (d.queued > 3360 || (idle > 10 && d.queued < 960))
            return "waiting sound outside 20-70 ms before a recording";
        const int resets = d.resets;
        for (int i = 0; i < 6000; ++i) // A minute, recorded in 30 ms pieces.
            d.tick(i % 3 == 0 ? 1440 : 0);
        if (d.resets != resets)
            return "queue emptied during a recording";
        if (d.queued > 3360 || d.skips > 3)
            return "recording did not settle";
        for (int i = 0; i < 6000; ++i) // Recorder's clock 0.1% slow.
            d.tick(i % 1000 == 999 ? 0 : 480);
        if (d.resets != resets || d.queued > 3360)
            return "slow recorder not followed";
    }
    // Newer drivers cut themselves back to 1920 when above 2880, so nothing may be changed.
    aw::DriverQueue control;
    for (unsigned i = 0, queued = 0; i < 1000; ++i) {
        if (control.next(queued) != aw::DriverQueue::Step::write)
            return "newer driver interfered with";
        queued += 480;
        if (queued > 2880)
            queued = 1920;
    }
    short left[480], block[480];
    for (int i = 0; i < 480; ++i) {
        left[i] = 30000;
        block[i] = -30000;
    }
    aw::joinBlocks(left, block, 480);
    for (int i = 1; i < 480; ++i)
        if (block[0] != 30000 || block[i] > block[i - 1] || block[i - 1] - block[i] > 130)
            return "joined blocks are not smooth";
    return nullptr;
}
} // namespace
int main() {
    static_assert(sizeof(AW_AUDIO_BLOCK) == 968, "Stable audio block ABI");
    static_assert(sizeof(AW_STATS) == 24, "Stable statistics ABI");
    static_assert((IOCTL_AUDIOWIRE_WRITE & 3) == METHOD_BUFFERED, "No user pointers in feed");
    for (int i = -32768; i <= 32767; ++i) {
        unsigned int bits = AwPcm16ToFloatBits(static_cast<short>(i));
        float value;
        std::memcpy(&value, &bits, 4);
        if (value != static_cast<float>(i) / 32768.0f) {
            std::cerr << "FAIL: driver float conversion\n";
            return 1;
        }
    }
    if (const char* problem = queueProblem()) {
        std::cerr << "FAIL: " << problem << "\n";
        return 1;
    }
    std::cout << "PASS: microphone delay with the first driver, newer drivers left alone\n";
    std::cout << "PASS: driver ABI layout and all 65536 PCM16-to-float values\n";
    return 0;
}
