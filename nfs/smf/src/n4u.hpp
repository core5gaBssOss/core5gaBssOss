#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <unordered_map>
#include <utility>
#include <vector>

#include "neighbor_discovery.hpp"
#include "uplink_classifier.hpp"

// ADR-0881, N4-u: packets between a UE and the SMF through the UPF, over GTP-U (TS 29.244 V19.6.0
// 5.3.1, scenario 1). One tunnel per PDU session with an IPv6 prefix, used for the Router
// Advertisements and what the UE asks (TS 23.501 5.8.2.2.3, TS 23.502 4.3.2.2.1 step 19).
namespace smf::n4u {

using ulcl::Tunnel;

inline constexpr std::uint16_t kFromUePdrId = 4;
inline constexpr std::uint16_t kToUePdrId = 5;
inline constexpr std::uint32_t kToSmfFarId = 4;

// For the Session Establishment Request to the UPF that the gNB's tunnel is with: the UE's ICMPv6
// to link-local and link-scope multicast addresses goes to the SMF's F-TEID, on no bill.
void append_from_ue_rules(std::vector<std::uint8_t>& ies, const Tunnel& smf);
// For the Session Modification Request with the downlink rules: what arrives from the SMF at an
// F-TEID that the UPF allocates takes the downlink FAR.
void append_to_ue_rule(std::vector<std::uint8_t>& ies);

// config/smf.json `n4u`.
struct Settings {
    std::string bind_address = "0.0.0.0";
    std::string advertised_ipv4 = "auto"; // "auto": the PFCP one
    std::uint32_t link_mtu = 1358;        // TS 23.501 5.6.10.4 NOTE 2
    std::uint32_t advertisement_interval_seconds = 21600;
};
tl::expected<Settings, std::string> parse_settings(const nlohmann::json& smf_config);

struct Session {
    Tunnel upf; // where the UPF takes packets for the UE
    nd::Ipv6 prefix{};
};

// The SMF's end of all these tunnels. Thread-safe.
class Endpoint {
public:
    // Throws std::runtime_error when the socket cannot be opened.
    Endpoint(const Settings& settings, const std::array<std::uint8_t, 4>& advertised_ipv4);
    ~Endpoint();
    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;

    // An F-TEID for a new session.
    Tunnel allocate();
    // The SMF's end of a session that has this TEID.
    Tunnel tunnel(std::uint32_t smf_teid) const { return {smf_teid, address_}; }
    // The way to the UE is open: sends the first Router Advertisement now, two more to be safe
    // (RFC 4861 6.2.4) and then one per interval. A session known already only gets the new tunnel.
    void start(std::uint32_t smf_teid, const Session& session);
    // A session from before the SMF restarted: its UE has the prefix, so only the regular ones.
    void restore(std::uint32_t smf_teid, const Session& session);
    void stop(std::uint32_t smf_teid);

private:
    struct Entry {
        Session session;
        int initial_left = 0;
        std::uint64_t due_ms = 0;
        std::uint64_t sent_ms = 0;
    };
    void run();
    void
    on_datagram(std::span<const std::uint8_t> datagram, std::uint32_t from, std::uint16_t port);
    int send_due_locked(std::uint64_t now_ms); // returns the time to the next one
    void advertise_locked(std::uint32_t teid, Entry& entry, std::uint64_t now_ms);
    void schedule_locked(std::uint32_t teid, Entry& entry, std::uint64_t due_ms);
    void send(const Tunnel& to, const std::vector<std::uint8_t>& packet) const;

    Settings settings_;
    std::array<std::uint8_t, 4> address_;
    int fd_ = -1;
    int wake_fd_ = -1;
    std::mutex mutex_;
    std::uint32_t next_teid_ = 0;
    std::unordered_map<std::uint32_t, Entry> sessions_;
    std::set<std::pair<std::uint64_t, std::uint32_t>> due_; // time, TEID
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

} // namespace smf::n4u
