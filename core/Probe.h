// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Types.h"
#include <optional>
namespace aw {
// Routed discovery. Bonjour is link-local, so it cannot find a PC on another subnet or VLAN of the same
// home network. The phone sends a small unicast question to private addresses; a PC running AudioWire
// answers with what Bonjour already advertises. The pairing code is never part of either message.
constexpr std::uint16_t fixedPort = 47821; // TCP for pairing, UDP for these questions.
constexpr std::size_t probeSize = 128;     // Answers are never longer than questions.
Bytes makeProbe(const std::string& nonce);
std::optional<std::string> readProbe(const void* data, std::size_t size);
Bytes makeProbeReply(const std::string& nonce, const Device& pc);
// The caller fills in the host from the packet's source address.
std::optional<Device> readProbeReply(const void* data, std::size_t size, const std::string& nonce);

std::optional<std::uint32_t> parseIpv4(const std::string& text);
std::string formatIpv4(std::uint32_t address);
bool privateIpv4(std::uint32_t address);
// /24 networks to ask, as their .0 address. "nearby" is the phone's own network, networks where a paired PC
// was seen, and the two most common home ranges; "wide" adds other ranges home routers use.
struct SearchPlan {
    std::vector<std::uint32_t> nearby, wide;
};
SearchPlan planSearch(const std::vector<std::string>& ownAddresses, const std::vector<std::string>& pcHosts);
} // namespace aw
