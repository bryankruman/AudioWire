// SPDX-License-Identifier: GPL-3.0-or-later
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include "core/Discovery.h"
#include <algorithm>
#include <atomic>
#include <juce_core/juce_core.h>
#include <mdns.h>
#include <thread>
#include <vector>
namespace aw {
class MdnsWindows final : public Discovery {
    struct Service {
        MdnsWindows* owner;
        int socket = -1;
        std::string instance, hostname, id, name, aoo;
        mdns_record_t answer{}, extra[7]{};
    };

  public:
    ~MdnsWindows() override {
        stop();
    }
    void advertise(const Device& d, uint16_t audioPort) override {
        stop();
        device_ = d;
        audio_ = audioPort;
        running_ = true;
        thread_ = std::thread([this] { run(); });
    }
    void browse(std::function<void(Device)> found, std::function<void(bool)>) override {
        found_ = std::move(found);
    }
    void stop() override {
        running_ = false;
        if (thread_.joinable())
            thread_.join();
    }

  private:
    static mdns_string_t ms(const std::string& s) {
        return {s.data(), s.size()};
    }
    static int query(int sock, const sockaddr* from, size_t addrlen, mdns_entry_type_t entry,
                     uint16_t queryId, uint16_t type, uint16_t klass, uint32_t, const void* data, size_t size,
                     size_t offset, size_t, size_t, size_t, void* user) {
        if (entry != MDNS_ENTRYTYPE_QUESTION)
            return 0;
        auto& s = *static_cast<Service*>(user);
        char text[512]{};
        auto name = mdns_string_extract(data, size, &offset, text, sizeof(text));
        std::string queryName(name.str, name.length);
        if (queryName != s.owner->type_ && queryName != s.instance && queryName != s.hostname)
            return 0;
        alignas(4) char out[4096]{};
        mdns_record_t answer = s.answer;
        if (queryName == s.instance && (type == MDNS_RECORDTYPE_SRV || type == MDNS_RECORDTYPE_TXT))
            answer = s.extra[0];
        else if (queryName == s.hostname && type == MDNS_RECORDTYPE_A)
            answer = s.extra[1];
        if (klass & MDNS_UNICAST_RESPONSE)
            mdns_query_answer_unicast(sock, from, addrlen, out, sizeof(out), queryId,
                                      static_cast<mdns_record_type_t>(type), queryName.data(),
                                      queryName.size(), answer, nullptr, 0, s.extra, 7);
        else
            mdns_query_answer_multicast(sock, out, sizeof(out), answer, nullptr, 0, s.extra, 7);
        return 0;
    }
    static std::vector<std::string> lanIpv4Addresses() {
        std::vector<std::string> gatewayIps, fallbackIps;
        ULONG size = 16384;
        std::vector<BYTE> buffer(size);
        auto* adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
        ULONG rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, adapters, &size);
        if (rc == ERROR_BUFFER_OVERFLOW) {
            buffer.resize(size);
            adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
            rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, adapters, &size);
        }
        if (rc == NO_ERROR) {
            for (auto* a = adapters; a; a = a->Next) {
                if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
                    a->IfType == IF_TYPE_TUNNEL)
                    continue;
                for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                    if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET)
                        continue;
                    const auto* sin = reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr);
                    char text[INET_ADDRSTRLEN]{};
                    if (!inet_ntop(AF_INET, &sin->sin_addr, text, sizeof(text)))
                        continue;
                    std::string ip(text);
                    if (ip.rfind("127.", 0) == 0 || ip.rfind("169.254.", 0) == 0 || ip == "0.0.0.0")
                        continue;
                    auto& dst = a->FirstGatewayAddress ? gatewayIps : fallbackIps;
                    if (std::find(dst.begin(), dst.end(), ip) == dst.end())
                        dst.push_back(std::move(ip));
                }
            }
        }
        auto& result = !gatewayIps.empty() ? gatewayIps : fallbackIps;
        if (result.empty()) {
            for (auto ip : juce::IPAddress::getAllAddresses()) {
                if (ip.isIPv6 || ip.toString().startsWith("127.") || ip.toString().startsWith("169.254."))
                    continue;
                result.push_back(ip.toString().toStdString());
            }
        }
        std::sort(result.begin(), result.end());
        return result;
    }
    void run() {
        WSADATA winsock{};
        WSAStartup(MAKEWORD(2, 2), &winsock);
        std::vector<std::unique_ptr<Service>> services;
        std::vector<std::string> activeIps;
        auto closeAll = [&](bool goodbye) {
            for (auto& s : services) {
                if (goodbye) {
                    alignas(4) char out[4096]{};
                    mdns_goodbye_multicast(s->socket, out, sizeof(out), s->answer, nullptr, 0, s->extra, 7);
                }
                mdns_socket_close(s->socket);
            }
            services.clear();
        };
        auto openFor = [&](const std::vector<std::string>& ips) {
            closeAll(false);
            activeIps = ips;
            for (const auto& ip : ips) {
                sockaddr_in address{};
                address.sin_family = AF_INET;
                address.sin_port = htons(MDNS_PORT);
                if (inet_pton(AF_INET, ip.c_str(), &address.sin_addr) != 1)
                    continue;
                int sock = mdns_socket_open_ipv4(&address);
                if (sock < 0)
                    continue;
                auto service = std::make_unique<Service>();
                auto& s = *service;
                s.owner = this;
                s.socket = sock;
                s.instance = device_.id + "." + type_;
                s.hostname = device_.id + ".local.";
                s.id = device_.id;
                s.name = device_.name;
                s.aoo = std::to_string(audio_);
                s.answer.name = ms(type_);
                s.answer.type = MDNS_RECORDTYPE_PTR;
                s.answer.data.ptr.name = ms(s.instance);
                s.extra[0].name = ms(s.instance);
                s.extra[0].type = MDNS_RECORDTYPE_SRV;
                s.extra[0].data.srv.name = ms(s.hostname);
                s.extra[0].data.srv.port = device_.port;
                s.extra[1].name = ms(s.hostname);
                s.extra[1].type = MDNS_RECORDTYPE_A;
                s.extra[1].data.a.addr = address;
                static const std::string v = "v", one = "1", id = "id", name = "name", aoo = "aoo",
                                         caps = "caps", abilities = "spk,mic";
                const mdns_string_t keys[] = {ms(v), ms(id), ms(name), ms(aoo), ms(caps)};
                const mdns_string_t values[] = {ms(one), ms(s.id), ms(s.name), ms(s.aoo), ms(abilities)};
                for (int i = 0; i < 5; ++i) {
                    s.extra[i + 2].name = ms(s.instance);
                    s.extra[i + 2].type = MDNS_RECORDTYPE_TXT;
                    s.extra[i + 2].data.txt.key = keys[i];
                    s.extra[i + 2].data.txt.value = values[i];
                }
                alignas(4) char out[4096]{};
                mdns_announce_multicast(sock, out, sizeof(out), s.answer, nullptr, 0, s.extra, 7);
                services.push_back(std::move(service));
            }
        };
        openFor(lanIpv4Addresses());
        while (running_) {
            for (int tick = 0; running_ && tick < 300; ++tick) {
                for (auto& s : services) {
                    alignas(4) char data[4096]{};
                    mdns_socket_listen(s->socket, data, sizeof(data), query, s.get());
                }
                juce::Thread::sleep(100);
            }
            if (!running_)
                break;
            // Re-announce without sending goodbye, and reopen sockets only if LAN interfaces changed.
            auto latestIps = lanIpv4Addresses();
            if (latestIps != activeIps || services.empty()) {
                openFor(latestIps);
            } else {
                for (auto& s : services) {
                    alignas(4) char out[4096]{};
                    mdns_announce_multicast(s->socket, out, sizeof(out), s->answer, nullptr, 0, s->extra, 7);
                }
            }
        }
        closeAll(true);
        WSACleanup();
    }
    Device device_;
    uint16_t audio_ = 0;
    std::string type_ = "_audiowire._udp.local.";
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::function<void(Device)> found_;
};
std::unique_ptr<Discovery> makeDiscovery() {
    return std::make_unique<MdnsWindows>();
}
} // namespace aw
