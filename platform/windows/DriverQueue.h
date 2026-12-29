// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
namespace aw {
// Keeps the microphone delay short with the first AudioWire driver (0.1.0.0), which can stay
// loaded until the PC restarts. That driver keeps the latest 200 ms while no program records, so
// each recording starts that far behind and never catches up. Later drivers never hold more than
// 60 ms and are left alone.
class DriverQueue {
  public:
    static constexpr unsigned block = 480, most = 2880;
    enum class Step {
        write,  // Send the block.
        skip,   // Leave the block out: a program is recording and has fallen behind.
        restart // Empty the driver, send two blocks of silence as a cushion, then the block.
    };
    // Call before each block with the number of samples the driver holds.
    Step next(unsigned queued) {
        unread_ = queued >= expected_ ? unread_ + 1 : 0;
        const auto step = queued <= most ? Step::write : unread_ >= 6 ? Step::restart : Step::skip;
        expected_ = step == Step::restart ? 3 * block : queued + (step == Step::write ? block : 0);
        return step;
    }

  private:
    unsigned expected_ = 0;
    int unread_ = 0;
};
// Joins two blocks that were not neighbours: starts as the left-out block and turns into this one.
template <class Sample> void joinBlocks(const Sample* leftOut, Sample* block, int count) {
    for (int i = 0; i < count; ++i)
        block[i] = static_cast<Sample>((leftOut[i] * (count - i) + block[i] * i) / count);
}
} // namespace aw
