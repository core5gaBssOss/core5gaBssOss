#pragma once

// ADR-1103: a message of a company to a group of devices in an area, by broadcast.
// MBSGroupMsgDelivery of TS 29.522 V19.8.0 4.4.29.7 and 5.29 (TS29522_MBSGroupMsgDelivery.yaml),
// TS 23.247 6.15 and 7.5. The NEF makes a file of the message and is itself the provider of a
// planned broadcast with that file (ADR-1101), at an MBSF.
//
// DISCLOSED: a device does not answer a broadcast. "Delivered" means that a base station had taken
// the broadcast and the MBSTF took the file.

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "mbs_broadcasts.hpp"

namespace nef {

class GroupMessages {
public:
    using Response = sbi_core::http2::Response;
    using Time = std::chrono::sys_seconds;
    struct Settings {
        MbsBroadcasts::Settings broadcasts; // `most` and `most_of_one`: messages
        std::string bit_rate;               // on the air, BitRate of TS 29.571
        std::size_t most_octets = 0;        // of a message
        std::chrono::seconds repeat{0};     // for devices that slept; 0: it is sent once
    };
    // Gives a file to the MBSTF. False: it did not take it.
    using Push = std::function<bool(
        const std::string& url, const std::vector<std::uint8_t>& content, const std::string& etag)>;

    // `messages` and `parts`: what is kept. Throws when they cannot be read.
    GroupMessages(nf_config::StateMap& messages,
                  nf_config::StateMap& parts,
                  Settings settings,
                  MbsTmgis::Send send,
                  Push push,
                  MbsTmgis::Notify notify,
                  MbsBroadcasts::Payer payer);

    // `wanted`: MbsGroupMsgDel. `path`: of the collection.
    Response create(const std::string& caller,
                    const std::string& path,
                    const nlohmann::json& wanted,
                    Time now);
    Response list(const std::string& caller) const;
    Response get(const std::string& caller, const std::string& id);
    // `patch`: MbsGroupMsgDelPatch.
    Response
    change(const std::string& caller, const std::string& id, const nlohmann::json& patch, Time now);
    Response remove(const std::string& caller, const std::string& id);
    // News of the MBSF. 404: of something else.
    Response notified(const std::string& hook, const nlohmann::json& news);
    // Sends what is due, and ends what is over. Often.
    void step(Time now);

private:
    std::optional<nlohmann::json> find(const std::string& caller, const std::string& id) const;
    std::optional<Response> check(const nlohmann::json& wanted, Time now) const;
    Response make(const std::string& caller, const std::string& id, nlohmann::json& record);
    // The session as the MBSF has it, and the announcement once there is one.
    std::optional<nlohmann::json> look(nlohmann::json& record);
    void heard(const std::string& id, const nlohmann::json& news);
    void send(const std::string& id, nlohmann::json& record, Time now);
    void tell(nlohmann::json& record, bool delivered);
    // Ends all of it at the MBSF. The error: the broadcast itself could not be ended.
    std::optional<Response> end(nlohmann::json& record);

    const Settings settings_;
    const Push push_;
    const MbsTmgis::Notify notify_;
    mutable std::mutex mutex_;
    // {"caller", "wanted", "service", "session", "subscription", "version", ...}
    ue_tracking::Resources kept_;
    MbsBroadcasts broadcasts_; // last: it calls heard()
};

} // namespace nef
