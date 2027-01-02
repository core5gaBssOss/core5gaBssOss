#pragma once

#include <nlohmann/json.hpp>

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "nf_config/kept_map.hpp"

// ADR-0921: network time over the radio, as asked through Npcf_AMPolicyAuthorization
// (AppAmContextData.asTimeDisParam, TS 29.534 4.2.2.2) and given to the AMF in the AM policy (TS
// 29.507 4.2.2.2 f, feature 5GAccessStratumTime). TS 23.502 4.15.9.4 steps 9 and 10: of several
// requests for a UE, one that switches it on wins, and the most stringent error budget counts.
//
// DISCLOSED: without the feature NetTimeSyncStatus, clkQltDetLvl and clkQltAcptCri do not go to
// the AMF.
namespace pcf {

inline constexpr unsigned kAccessStratumTime = 13; // Npcf_AMPolicyControl, TS 29.507 5.8

class AccessTime {
public:
    explicit AccessTime(nf_config::StateMap* state = nullptr);

    // An AM policy association of an AMF with the feature.
    struct Associated {
        nlohmann::json param; // asTimeDisParam for the association; null: none
        bool first = false;   // of this UE
    };
    Associated associated(const std::string& association_id,
                          const std::string& supi,
                          std::string notification_uri);
    void set_notification_uri(const std::string& association_id, std::string notification_uri);
    struct Ended {
        std::string supi; // empty: the association had no part in this
        bool last = false;
        // The application contexts that end with the UE's last association (4.2.7.3): their id
        // and termNotifUri.
        std::vector<std::pair<std::string, std::string>> contexts;
    };
    Ended ended(const std::string& association_id);

    bool has_association(const std::string& supi) const;

    // A PolicyUpdate for the AMF.
    struct Update {
        std::string association_id;
        std::string notification_uri;
        nlohmann::json param; // null: removed
    };
    // The asTimeDisParam of an application context, new or changed; null: it has none.
    std::optional<Update> set(const std::string& context_id,
                              const std::string& supi,
                              std::string termination_uri,
                              const nlohmann::json& param);
    std::optional<Update> remove(const std::string& context_id);

private:
    struct Request {
        std::string termination_uri;
        nlohmann::json param;

        NLOHMANN_DEFINE_TYPE_INTRUSIVE(Request, termination_uri, param)
    };
    struct Ue {
        std::vector<std::pair<std::string, std::string>> associations; // id, URI; newest last
        std::map<std::string, Request> requests;                       // by context id
        nlohmann::json given;

        NLOHMANN_DEFINE_TYPE_INTRUSIVE(Ue, associations, requests, given)
    };
    static nlohmann::json decision(const Ue& ue);
    std::optional<Update> decide(Ue& ue);
    Ue of(const std::string& supi) const;
    void keep(const std::string& supi, Ue ue); // or forget it when nothing is left

    mutable std::mutex mutex_;
    nf_config::KeptMap<Ue> ues_;
    std::map<std::string, std::string> supi_of_association_;
    std::map<std::string, std::string> supi_of_context_;
};

} // namespace pcf
