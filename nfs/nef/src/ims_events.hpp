#pragma once

// ADR-0920: IMS events for an AF, ImsEventExposure of TS 29.522 V19.7.0 4.4.47 and 5.43
// (TS29522_ImsEventExposure.yaml), TS 23.228 AD.3. Of named users the NEF asks the HSS (N91,
// Nhss_imsEE, TS29562_Nhss_imsEE.yaml), one subscription for each user; for any user it asks every
// IMS AS that detects the events (N92, Nimsas_ImsEE). Those notify the NEF, the NEF the AF.
//
// A user or a server that refuses is told to the AF with imsFailureCause; when all refuse, the
// AF's request is refused. An IMS AS that comes later gets the any-user subscriptions at refresh().
//
// DISCLOSED: one HSS, from the configuration. maxNumOfReports counts at each IMS AS and user, not
// over all of them. eventsRemoved is never sent: this HSS revokes nothing.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/ims_as_client.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "stores.hpp"

namespace nef {

class ImsEvents {
public:
    using Send = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& method, const std::string& url, const std::string& body)>;
    // One ImsEENotif for `af_id` at `url`. It may come from any thread.
    using Notify = std::function<void(
        const std::string& af_id, const std::string& url, const nlohmann::json& notification)>;

    ImsEvents(std::string hss_base,
              std::string self_base,
              AfDocumentStore& store,
              sbi_core::ImsAs& application_servers,
              Send send,
              Notify notify);

    sbi_core::http2::Response
    create(const std::string& af_id, const std::string& consumer, const nlohmann::json& wanted);
    sbi_core::http2::Response
    replace(const std::string& af_id, const std::string& id, const nlohmann::json& wanted);
    sbi_core::http2::Response
    patch(const std::string& af_id, const std::string& id, const nlohmann::json& changes);
    sbi_core::http2::Response remove(const std::string& af_id, const std::string& id);
    // ImsEventsNotification of an IMS AS.
    sbi_core::http2::Response
    notified(const std::string& af_id, const std::string& id, const nlohmann::json& notification);
    // Ends those past their expiry and gives the any-user ones to new servers. Blocks on them.
    void refresh();

private:
    struct Given { // a subscription at the HSS or at an IMS AS
        std::string instance;
        std::string location;
    };
    struct Failure {
        std::string user; // empty: of an IMS AS
        int status = 0;
        std::string cause;
    };
    struct Outcome {
        std::vector<Given> given;
        std::vector<Failure> failures;
        nlohmann::json reports = nlohmann::json::array();
        std::vector<std::optional<std::string>> expiries;
    };
    Outcome give(const std::string& af_id, const std::string& id, const nlohmann::json& wanted);
    void give_user(const std::string& user,
                   const nlohmann::json& body,
                   const std::string& id,
                   Outcome& outcome);
    void
    give_server(const sbi_core::ImsAs::Found& server, const nlohmann::json& body, Outcome& outcome);
    nlohmann::json
    at_server(const std::string& af_id, const std::string& id, const nlohmann::json& wanted) const;
    void take_back(const std::vector<Given>& given);
    void tell_failures(const std::string& af_id,
                       const std::string& id,
                       const nlohmann::json& wanted,
                       const std::vector<Failure>& failures);
    std::vector<Given> exchange(const std::string& id, std::vector<Given> given);
    std::string callback(const std::string& af_id, const std::string& id) const;
    std::mutex& lock_of(const std::string& id);

    std::string hss_base_;
    std::string self_base_;
    AfDocumentStore& store_;
    sbi_core::ImsAs& as_;
    Send send_;
    Notify notify_;
    std::array<std::mutex, 64> locks_; // the changes of one subscription in order; before mutex_
    std::mutex mutex_;                 // never held across a call
    struct Kept {
        std::string af_id;
        std::vector<Given> given;
    };
    std::map<std::string, Kept> given_; // by subscriptionId
};

} // namespace nef
