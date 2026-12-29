// SPDX-License-Identifier: GPL-3.0-or-later
#include "Probe.h"
#include <algorithm>
#include <cstdio>
namespace aw {
namespace {
const std::string question = "AudioWire?1", answer = "AudioWire!1";
constexpr std::size_t nonceSize = 16, idSize = 16, portSize = 5;
bool isHex(const std::string& s) {
    return s.find_first_not_of("0123456789abcdef") == std::string::npos;
}
} // namespace
Bytes makeProbe(const std::string& nonce) {
    Bytes b(question.begin(), question.end());
    b.insert(b.end(), nonce.begin(), nonce.end());
    b.resize(probeSize);
    return b;
}
std::optional<std::string> readProbe(const void* data, std::size_t size) {
    if (size != probeSize)
        return {};
    const std::string s(static_cast<const char*>(data), size);
    const auto nonce = s.substr(question.size(), nonceSize);
    if (s.compare(0, question.size(), question) != 0 || !isHex(nonce))
        return {};
    return nonce;
}
Bytes makeProbeReply(const std::string& nonce, const Device& pc) {
    char port[portSize + 1];
    std::snprintf(port, sizeof(port), "%05u", static_cast<unsigned>(pc.port));
    const auto s = answer + nonce + pc.id + port + displayName(pc.name);
    return Bytes(s.begin(), s.end());
}
std::optional<Device> readProbeReply(const void* data, std::size_t size, const std::string& nonce) {
    const std::size_t fixed = answer.size() + nonceSize + idSize + portSize;
    if (size < fixed || size > probeSize || nonce.size() != nonceSize)
        return {};
    const std::string s(static_cast<const char*>(data), size);
    if (s.compare(0, answer.size(), answer) != 0 || s.compare(answer.size(), nonceSize, nonce) != 0)
        return {};
    Device d;
    d.id = s.substr(answer.size() + nonceSize, idSize);
    const auto port = s.substr(answer.size() + nonceSize + idSize, portSize);
    if (!isHex(d.id) || port.find_first_not_of("0123456789") != std::string::npos)
        return {};
    const int n = std::stoi(port);
    if (n < 1 || n > 65535)
        return {};
    d.port = static_cast<std::uint16_t>(n);
    d.name = displayName(s.substr(fixed));
    for (char& c : d.name)
        if (static_cast<unsigned char>(c) < 0x20)
            c = ' ';
    if (d.name.empty())
        d.name = "PC";
    return d;
}
std::optional<std::uint32_t> parseIpv4(const std::string& text) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    char extra = 0;
    if (text.find_first_not_of("0123456789.") != std::string::npos ||
        std::sscanf(text.c_str(), "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &extra) != 4 || a > 255 || b > 255 ||
        c > 255 || d > 255)
        return {};
    return (a << 24) | (b << 16) | (c << 8) | d;
}
std::string formatIpv4(std::uint32_t a) {
    return std::to_string(a >> 24) + "." + std::to_string((a >> 16) & 255) + "." +
           std::to_string((a >> 8) & 255) + "." + std::to_string(a & 255);
}
bool privateIpv4(std::uint32_t a) {
    return (a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8;
}
SearchPlan planSearch(const std::vector<std::string>& ownAddresses, const std::vector<std::string>& pcHosts) {
    SearchPlan plan;
    auto known = [&](std::uint32_t n) {
        return std::count(plan.nearby.begin(), plan.nearby.end(), n) ||
               std::count(plan.wide.begin(), plan.wide.end(), n);
    };
    auto add = [&](std::vector<std::uint32_t>& list, std::uint32_t address) {
        const auto network = address & 0xffffff00u;
        if (privateIpv4(network) && !known(network))
            list.push_back(network);
    };
    bool onPrivateNetwork = false;
    for (const auto* list : {&pcHosts, &ownAddresses})
        for (const auto& text : *list)
            if (const auto ip = parseIpv4(text)) {
                add(plan.nearby, *ip);
                onPrivateNetwork = onPrivateNetwork || (list == &ownAddresses && privateIpv4(*ip));
            }
    if (!onPrivateNetwork) // A public or cellular network has no home PC to look for.
        return {};
    for (const char* common : {"192.168.1.0", "192.168.0.0"})
        add(plan.nearby, *parseIpv4(common));
    // A home split into several networks usually numbers them close together.
    for (const auto& text : ownAddresses)
        if (const auto ip = parseIpv4(text))
            for (std::uint32_t third : {0u, 1u, 2u, 3u, 10u, 20u})
                add(plan.wide, (*ip & 0xffff0000u) | (third << 8));
    for (const char* common : {"192.168.2.0", "192.168.4.0", "192.168.10.0", "192.168.50.0", "192.168.68.0",
                               "192.168.86.0", "192.168.88.0", "192.168.100.0", "10.0.0.0", "10.0.1.0"})
        add(plan.wide, *parseIpv4(common));
    return plan;
}
} // namespace aw
