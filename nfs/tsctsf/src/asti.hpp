#pragma once

// ADR-0921: network time over the radio for UEs that an AF names, Ntsctsf_ASTI (TS 29.565 V19.7.0
// 5.4 and 6.3, TS29565_Ntsctsf_ASTI.yaml), TS 23.502 4.15.9.4, TS 23.501 5.27.1.9 to 5.27.1.11.
//   - The UEs' Time Synchronization Subscription data at the UDM (Nudm_SDM) decides who may.
//   - The AMFs tell who is in the coverage area (N89, Namf_EventExposure PRESENCE_IN_AOI_REPORT).
//   - The BSF tells the PCF for each UE, before and after it registers.
//   - That PCF gets the time setting and its error budget (Npcf_AMPolicyAuthorization) and has the
//     AMF and the gNB follow it.
//   - The consumer is told when the time is on or off for a UE.
//
// DISCLOSED: the feature NetTimeSyncStatus (clock quality, RAN timing status) is not supported, so
// clkQltDetLvl and clkQltAcptCri are dropped. The configurations are in memory, as this NF's other
// contexts. No PTP instances, so the time of a UE never comes from one.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "producer.hpp"

namespace tsctsf {

class Asti {
public:
    using Clock = std::chrono::system_clock;
    using Answer = std::optional<sbi_core::http2::ClientResponse>;
    using Call = std::function<Answer(
        const std::string& method, const std::string& target, const std::string& body)>;
    struct Outside {
        Call udm;    // `target` is a path
        Call bsf;    // `target` is a path
        Call direct; // an AMF or a PCF; `target` is a URL
        // The AMFs that may serve one of the tracking areas; nullopt: the NRF did not say.
        std::function<std::optional<std::vector<Amf>>(const nlohmann::json& areas)> amfs;
        // An AstiConfigNotification for the consumer, away from the caller.
        std::function<void(const std::string& url, const nlohmann::json& body)> notify;
        std::function<Clock::time_point()> now;
        // ADR-1004: the network gives this UE its time, or no longer. May be empty.
        std::function<void(const std::string& supi, bool active)> clock_exact{};
    };
    struct Settings {
        std::string self_base;
        std::string instance_id;
        std::int64_t default_error_budget_ns = 0; // when the AF names none
        nlohmann::json serving_plmn;              // PlmnId of a covReq without servingNetwork
        std::size_t max_configurations = 0;
    };
    Asti(Settings settings, Outside outside);

    // AccessTimeDistributionData.
    sbi_core::http2::Response create(const nlohmann::json& wanted);
    sbi_core::http2::Response replace(const std::string& id, const nlohmann::json& wanted);
    sbi_core::http2::Response remove(const std::string& id);
    // StatusRequestData.
    sbi_core::http2::Response status(const nlohmann::json& request);

    // The notifications: BsfNotification, AmfEventNotification, AmTerminationInfo.
    void pcf_for_ue(const std::string& supi, const nlohmann::json& notification);
    void presence(const std::string& id, const nlohmann::json& notification);
    void
    pcf_ended(const std::string& id, const std::string& supi, const nlohmann::json& notification);

    // Starts and ends configurations on time, and tries again what an NF did not take.
    void tick();
    // Finds AMFs that came or restarted. Blocks on the NRF and on them.
    void refresh();

private:
    struct Target {
        std::string gpsi; // empty: the consumer knows the UE by its SUPI
        std::int64_t budget = 0;
        nlohmann::json areas;          // of Tai; null: anywhere
        std::set<std::string> seen_by; // the subscriptions whose AMF has the UE in the area
        std::string context;           // URL of the application AM context at the PCF
        nlohmann::json given;          // its asTimeDisParam
        bool active = false;
    };
    struct AtAmf {
        std::string key; // notifyCorrelationId
        std::string instance;
        nlohmann::json areas;
        std::string location;
    };
    struct Configuration {
        nlohmann::json data;
        bool enabled = false;
        std::optional<Clock::time_point> start;
        std::optional<Clock::time_point> stop;
        std::map<std::string, Target> targets; // by SUPI
        std::vector<AtAmf> at_amfs;
    };
    struct Ue {
        std::string pcf;          // apiRoot; empty: it is not registered
        std::string subscription; // path at the BSF
        std::size_t users = 0;
    };
    struct Refused {
        sbi_core::http2::Response response;
    };

    // Who, how exact and where: TS 29.565 5.4.2.2.2. Asks the UDM.
    std::optional<Refused> authorise(const nlohmann::json& wanted, Configuration& out);
    std::optional<Refused> resolve(const nlohmann::json& wanted, Configuration& out);
    std::optional<Refused>
    check_subscriber(const std::string& supi, Configuration& config, bool& allowed);
    std::optional<std::string> supi_of(const std::string& gpsi, std::optional<Refused>& refused);
    nlohmann::json answer_of(const nlohmann::json& wanted) const;

    void follow(const std::string& supi);   // one more configuration has the UE
    void unfollow(const std::string& supi); // one fewer
    bool subscribe_at_bsf(const std::string& supi);
    void watch(const std::string& id); // at each AMF, each area of the configuration once
    void unwatch(const std::vector<AtAmf>& gone);
    void arrived(const std::string& id, const std::string& key, const nlohmann::json& reports);
    // Brings the PCF of the UE in line with the configuration.
    void settle(const std::string& id, const std::string& supi);
    std::vector<std::string> ues_of(const std::string& id);
    nlohmann::json wanted_at_pcf(const Configuration& config, const Target& target) const;
    void tell(const Configuration& config, const std::string& supi, bool active);
    void end_context(const std::string& url);
    std::mutex& lock_of(const std::string& supi);

    const Settings settings_;
    const Outside outside_;
    std::array<std::mutex, 64>
        locks_;           // one exchange with the PCF at a time for a UE; before mutex_
    std::mutex watching_; // one round of AMF subscriptions at a time; before mutex_
    std::mutex mutex_;    // never held across a call
    std::map<std::string, Configuration> configurations_;
    std::map<std::string, Ue> ues_;
};

} // namespace tsctsf
