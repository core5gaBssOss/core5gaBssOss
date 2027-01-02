#pragma once

// PFCP towards the MB-UPF: TS 29.244 V19.6.0, N4mb (ADR-1097).

#include <array>
#include <cstdint>
#include <ctime>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"

namespace mbsmf {

using Ipv4 = std::array<std::uint8_t, 4>;
std::optional<Ipv4> ipv4_of(const std::string& text);
std::string text_of(const Ipv4& address);

// One MB-UPF. Used by one thread at a time.
class N4mb {
public:
    struct Settings {
        Ipv4 own{};               // Node ID and CP F-SEID
        std::string bind_address; // an IPv4 address
        std::uint16_t bind_port = 0;
        std::uint16_t upf_port = 0;
    };
    // `candidates`: the addresses of the UPFs there are now. Throws when the port is taken.
    N4mb(Settings settings, std::function<std::vector<Ipv4>()> candidates);
    ~N4mb();
    N4mb(const N4mb&) = delete;
    N4mb& operator=(const N4mb&) = delete;

    // Which start of which UPF there is an association with; nothing: none that takes multicast
    // and broadcast sessions. Asks the UPF when `check`, or when there is no association.
    // `keep_sessions`: for a new association, the UPF keeps what it has of this MB-SMF.
    std::optional<std::string> association(bool check, bool keep_sessions);

    // The IEs of the answer; nothing: there was none. `seid`: that of the UPF, 0 for a new one.
    std::optional<std::vector<pfcp_core::Ie>>
    ask(pfcp_core::MessageType type, std::uint64_t seid, const std::vector<std::uint8_t>& ies);

    Ipv4 own() const { return settings_.own; }

private:
    std::optional<std::vector<pfcp_core::Ie>> exchange(const Ipv4& to,
                                                       pfcp_core::MessageType type,
                                                       std::optional<std::uint64_t> seid,
                                                       const std::vector<std::uint8_t>& ies);
    void answer_heartbeats(const std::vector<std::uint8_t>& message, const void* from) const;
    std::optional<std::string> associate(const Ipv4& with, bool keep_sessions);

    const Settings settings_;
    const std::function<std::vector<Ipv4>()> candidates_;
    const std::time_t started_;
    int socket_ = -1;
    std::uint32_t number_ = 0;
    std::optional<Ipv4> upf_;
    std::string start_; // what association() says
};

} // namespace mbsmf
