#pragma once

// ADR-0920: IMS application servers at the HSS and the events they detect (N71, N91). TS 23.228
// V19.8.0 AD.2.3.2, AD.3.1, AD.3.2; TS 29.562 V19.6.0 5.2.2.2.3, 5.2.2.4.3, 5.2.2.10.2, 5.7 with
// TS29562_Nhss_imsUECM.yaml and TS29562_Nhss_imsEE.yaml; TS 29.175 V19.7.0 5.5 with
// TS29175_Nimsas_ImsEE.yaml (specs/5G_APIs-REL-19). Routes:
//
//   {apiRoot}/nhss-ims-uecm/v1  GET  /{imsUeId}/imsas-registrations
//                               GET, PUT, DELETE .../imsas-registrations/{instanceId}
//   {apiRoot}/nhss-ims-ee/v1    POST /{imsUeId}/ee-subscriptions
//                               PATCH, DELETE .../ee-subscriptions/{subscriptionId}
//
// An application server is assigned to a whole implicit registration set. A subscription outlives
// the user's registration: the HSS gives it to the application server that registers for the user,
// and again whenever that one registers again, which the pair of notification URI and correlation
// ID makes harmless. The application server notifies the consumer itself.
//
// DISCLOSED: in memory, like the rest of this HSS. No revocation notification (5.7.2.5): nothing
// ends a subscriber or a permission at run time. The report counters of a subscription are the
// application server's: a user that gets another one starts again at zero.

#include "sbi_core/bounded_worker.hpp"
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

#include "hss_store.hpp"
#include "ims_store.hpp"

namespace hss {

class ImsEvents {
public:
    using Notify = std::function<void(const std::string& url, const nlohmann::json& body)>;

    ImsEvents(const ImsStore& ims,
              sbi_core::ImsAs& application_servers,
              SubscriptionStore& subscriptions,
              Notify notify)
        : ims_(ims), as_(application_servers), subscriptions_(subscriptions),
          notify_(std::move(notify)) {}

    // Every method answers as the service operation does; {imsUeId} is the path segment.
    sbi_core::http2::Response put_as(const std::string& ue_id,
                                     const std::string& instance,
                                     const nlohmann::json& registration,
                                     const std::string& location);
    sbi_core::http2::Response get_as(const std::string& ue_id, const std::string& instance) const;
    sbi_core::http2::Response list_as(const std::string& ue_id,
                                      const std::optional<std::string>& type) const;
    sbi_core::http2::Response delete_as(const std::string& ue_id, const std::string& instance);

    sbi_core::http2::Response subscribe(const std::string& ue_id,
                                        const std::string& consumer,
                                        const nlohmann::json& subscription,
                                        const std::string& collection);
    sbi_core::http2::Response modify(const std::string& ue_id,
                                     const std::string& id,
                                     const sbi_core::http2::Request& request);
    sbi_core::http2::Response unsubscribe(const std::string& ue_id, const std::string& id);

    // Gives the user's subscriptions to its application servers. Blocks on them.
    void hand_over(const std::string& ue_id);

private:
    struct Given { // a subscription at an application server
        std::string instance;
        std::string location;
    };
    struct Result {
        nlohmann::json events;  // the accepted part of subscrImsEvents
        nlohmann::json reports; // ImsEventReport of the present state
        std::vector<Given> given;
        bool asked = false; // an application server is assigned
        bool over = false;  // it made its last report, or its time has passed
    };
    // The set of an IMPU: its members, the first one being its key here.
    std::optional<std::vector<std::string>> members(const std::string& ue_id) const;
    std::vector<std::string> assigned(const std::string& key) const;
    Result give(const std::string& ue_id, const std::string& key, const nlohmann::json& body);
    std::mutex& user_lock(const std::string& key);

    const ImsStore& ims_;
    sbi_core::ImsAs& as_;
    SubscriptionStore& subscriptions_;
    Notify notify_;
    std::array<std::mutex, 64> user_locks_; // one user's calls to its AS in order; before mutex_
    mutable std::mutex mutex_;              // never held across a call
    std::map<std::string, std::map<std::string, nlohmann::json>> by_set_; // by instance
    std::map<std::string, std::vector<Given>> given_;                     // by subscriptionId
};

// `events` and `worker` must outlive the server.
void add_ims_event_routes(sbi_core::http2::Server& server,
                          ImsEvents& events,
                          sbi_core::BoundedWorker& worker,
                          std::string self_base);

} // namespace hss
