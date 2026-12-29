// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Probe.h"
#include <atomic>
#include <functional>
#include <juce_core/juce_core.h>
#include <map>
namespace aw {
// Finds PCs that Bonjour cannot see because they are on another subnet of the home network.
class Finder final : private juce::Thread {
  public:
    // A device that stopped answering is reported with an empty host. Called on the finder thread.
    explicit Finder(std::function<void(const Device&)> found);
    ~Finder() override;
    void start(std::vector<std::string> pcHosts);
    // Starts over, including the wider search.
    void restart();
    void setPaused(bool paused) {
        paused_ = paused;
    }

  private:
    void run() override;
    void ask(juce::DatagramSocket&, const std::vector<std::uint32_t>& networks);
    void receive(juce::DatagramSocket&, int milliseconds);
    struct Seen {
        Device device;
        double at = 0;
    };
    std::function<void(const Device&)> found_;
    std::map<std::string, Seen> seen_;
    std::string nonce_;
    std::vector<std::string> hosts_;
    std::atomic<bool> paused_{false}, restart_{false};
};
} // namespace aw
