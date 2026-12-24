#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "uplink_classifier.hpp"

// ADR-0882: the SMF's part of a handover between two gNBs (TS 23.502 4.9.1.2 over Xn, 4.9.1.3 over
// N2). The downlink stays at the source gNB until the UE has arrived at the target; packets that
// reach the source after it let the UE go are sent on to the target, directly or through the UPF.
namespace smf::handover {

using ulcl::Tunnel;

struct Settings {
    // Without a direct path between the gNBs, the UPF forwards. False: those packets are lost.
    bool indirect_forwarding = true;
    // How long the UPF's forwarding tunnel stays after the UE's arrival (4.9.1.3.3 step 11).
    std::uint32_t forwarding_release_milliseconds = 2000;
};
tl::expected<Settings, std::string> parse_settings(const nlohmann::json& smf_config);

// In the SM context while a handover is prepared: the target gNB's tunnel, and whether the source
// gNB has a direct path to it. "forwardingTunnel" counts the UPF's forwarding tunnels, so that the
// release of an old one leaves a newer one alone.
inline constexpr const char* kStateKey = "hoState";
inline constexpr const char* kTargetKey = "handoverTarget";
inline constexpr const char* kDirectPathKey = "handoverDirectPath";
inline constexpr const char* kForwardingKey = "forwardingTunnel";
inline constexpr const char* kForwardsKey = "handoverForwards"; // this handover has one
// Set once the UPF has the session's downlink rule: a new gNB is then an Update FAR.
inline constexpr const char* kDownlinkInstalledKey = "downlinkInstalled";

nlohmann::json to_json(const Tunnel& tunnel);
std::optional<Tunnel> tunnel_from(const nlohmann::json& context, const char* key);

// HANDOVER REQUIRED TRANSFER (TS 38.413 9.3.4.14): Direct Forwarding Path Availability.
// nullopt: not decodable.
std::optional<bool> direct_path_available(const std::vector<std::uint8_t>& transfer);

// HANDOVER REQUEST ACKNOWLEDGE TRANSFER (9.3.4.11).
struct TargetAnswer {
    Tunnel downlink;
    std::optional<Tunnel> forwarding;         // DL Forwarding UP TNL Information
    std::vector<std::uint8_t> forwarded_qfis; // flows with Data Forwarding Accepted
};
tl::expected<TargetAnswer, std::string>
decode_request_acknowledge(const std::vector<std::uint8_t>& transfer);

// HANDOVER COMMAND TRANSFER (9.3.4.10): where the source gNB sends the packets it still gets.
// Without a tunnel it is empty, which means no forwarding.
std::vector<std::uint8_t> encode_command(const std::optional<Tunnel>& forwarding,
                                         const std::vector<std::uint8_t>& qfis);

// N4 (TS 29.244): Update FAR of the downlink rule, with or without an End Marker on the old tunnel.
std::vector<std::uint8_t> build_switch_ies(const Tunnel& gnb, bool end_marker);
// The PDR and FAR of indirect forwarding (8.2.2 NOTE 2), and their removal.
inline constexpr std::uint16_t kForwardingPdrId = 6;
inline constexpr std::uint32_t kForwardingFarId = 5;
std::vector<std::uint8_t> build_forwarding_ies(const Tunnel& target);
std::vector<std::uint8_t> build_forwarding_removal_ies();

// Runs work after a delay, on one thread of its own. What is still waiting at the end is dropped.
class Later {
public:
    Later();
    ~Later();
    Later(const Later&) = delete;
    Later& operator=(const Later&) = delete;
    void run_after(std::chrono::milliseconds delay, std::function<void()> work);

private:
    void run();

    std::mutex mutex_;
    std::condition_variable changed_;
    std::multimap<std::chrono::steady_clock::time_point, std::function<void()>> waiting_;
    bool stop_ = false;
    std::thread thread_;
};

} // namespace smf::handover
