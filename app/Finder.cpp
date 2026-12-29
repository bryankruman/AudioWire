// SPDX-License-Identifier: GPL-3.0-or-later
#include "Finder.h"
#include "core/Pairing.h"
#ifndef _WIN32
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#endif
namespace aw {
namespace {
// Wi-Fi and Ethernet only: cellular and VPN interfaces also use private addresses.
std::vector<std::string> localAddresses() {
    std::vector<std::string> result;
#ifndef _WIN32
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0)
        return result;
    for (auto* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) ||
            (i->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)) || std::string(i->ifa_name).rfind("en", 0) != 0)
            continue;
        const auto address = ntohl(reinterpret_cast<const sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr);
        if (privateIpv4(address))
            result.push_back(formatIpv4(address));
    }
    freeifaddrs(list);
#endif
    return result;
}
double now() {
    return juce::Time::getMillisecondCounterHiRes();
}
constexpr int maxWideSearches = 3;
} // namespace
Finder::Finder(std::function<void(const Device&)> found)
    : juce::Thread("AudioWire finder"), found_(std::move(found)) {}
Finder::~Finder() {
    stopThread(2000);
}
void Finder::start(std::vector<std::string> pcHosts) {
    hosts_ = std::move(pcHosts);
    startThread();
}
void Finder::restart() {
    restart_ = true;
    notify();
}
void Finder::receive(juce::DatagramSocket& socket, int milliseconds) {
    const auto end = now() + milliseconds;
    std::array<char, 512> data{};
    do {
        const int ready = socket.waitUntilReady(true, std::max(0, static_cast<int>(end - now())));
        if (ready < 0) {
            wait(20);
            return;
        }
        if (ready == 0)
            return;
        juce::String host;
        int port = 0;
        const int n = socket.read(data.data(), static_cast<int>(data.size()), false, host, port);
        if (n <= 0)
            continue;
        auto device = readProbeReply(data.data(), static_cast<size_t>(n), nonce_);
        if (!device || !parseIpv4(host.toStdString()))
            continue;
        device->host = host.toStdString();
        seen_[device->id] = {*device, now()};
        found_(*device);
    } while (!threadShouldExit() && now() < end);
}
void Finder::ask(juce::DatagramSocket& socket, const std::vector<std::uint32_t>& networks) {
    const auto question = makeProbe(nonce_);
    int sent = 0;
    for (const auto network : networks)
        for (std::uint32_t host = 1; host < 255; ++host) {
            if (threadShouldExit() || paused_ || restart_)
                return;
            socket.write(juce::String(formatIpv4(network | host)), fixedPort, question.data(),
                         static_cast<int>(question.size()));
            // Short bursts keep the phone's send queue and the router comfortable.
            if (++sent % 16 == 0)
                receive(socket, 8);
        }
}
void Finder::run() {
    std::unique_ptr<juce::DatagramSocket> socket;
    std::vector<std::string> own;
    int round = 0, wide = 0;
    double wideAt = 0;
    while (!threadShouldExit()) {
        const auto current = localAddresses();
        if (restart_.exchange(false) || current != own || !socket) {
            own = current;
            round = wide = 0;
            nonce_ = randomId();
            // iOS can invalidate sockets while the app is suspended, so a restart opens a new one.
            socket = std::make_unique<juce::DatagramSocket>(false);
            if (!socket->bindToPort(0))
                socket.reset();
        }
        if (paused_ || own.empty() || !socket) {
            wait(1000);
            continue;
        }
        auto hosts = hosts_;
        for (const auto& entry : seen_)
            hosts.push_back(entry.second.device.host);
        const auto plan = planSearch(own, hosts);
        ask(*socket, plan.nearby);
        receive(*socket, 1200);
        if (seen_.empty() && wide < maxWideSearches && (wide == 0 || now() - wideAt > 45000)) {
            ask(*socket, plan.wide);
            ++wide;
            wideAt = now();
        }
        for (auto i = seen_.begin(); i != seen_.end();) {
            if (now() - i->second.at < 70000 || paused_) {
                ++i;
                continue;
            }
            auto gone = i->second.device;
            gone.host.clear();
            i = seen_.erase(i);
            found_(gone);
        }
        const int pause = ++round < 6 ? 4000 : 20000;
        for (const auto end = now() + pause;
             now() < end && !threadShouldExit() && !restart_ && !paused_ && localAddresses() == own;)
            receive(*socket, 500);
    }
}
} // namespace aw
