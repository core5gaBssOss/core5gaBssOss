#pragma once

// The IMS services of the HSS over SBI (ADR-0819): Nhss_imsUECM, Nhss_imsSDM and Nhss_imsUEAU,
// TS 29.562 V19.6.0, TS29562_Nhss_{imsUECM,imsSDM,imsUEAU}.yaml (specs/5G_APIs-REL-19,
// forge.3gpp.org REL-19, commit bca84b6). Routes:
//
//   {apiRoot}/nhss-ims-uecm/v1  POST /{impu}/authorize
//                               PUT  /{imsUeId}/scscf-registration
//                               PUT, GET, DELETE .../scscf-registration/scscf-restoration-info
//   {apiRoot}/nhss-ims-ueau/v1  POST /{impi}/security-information/generate-sip-auth-data
//   {apiRoot}/nhss-ims-sdm/v1   GET  /{imsUeId}/ims-data/registration-status
//                               GET  .../ims-data/location-data/{server-name, scscf-capabilities,
//                                    scscf-selection-assistance-info}
//                               GET  .../ims-data/profile-data and its /ifcs, /charging-info,
//                                    /priority-levels, /service-level-trace-information
//                               GET  .../identities/{ims-associated-identities,private-identities}
//                               POST /{imsUeId}/subscriptions, PATCH and DELETE .../{id}
// plus the callbacks it sends: DeregistrationNotification (5.2.2.3) and the SDM data change
// notification for the registration status and the server name.
//
// DISCLOSED: the other imsSDM resources (MSISDN, IMEI(SV), access data, SRVCC,
// PSI, DSAI, SMS registration, shared data) are not served; ims_repository.hpp has the repository
// data, ims_events.hpp the application servers and their events. SIP Digest, NBA and GIBA
// authentication are refused 501; only IMS AKA is built. Profiles are configuration, so no profile
// change is ever notified, and no PERMANENT_TERMINATION, SERVER_CHANGE or REMOVE_S-CSCF
// deregistration is sent: nothing can end a subscription at run time.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "hss_store.hpp"
#include "ims_store.hpp"

namespace hss {

// Sends callbacks from one thread, so a slow or dead consumer never holds a request. The queue is
// bounded: when it is full the newest notification is dropped and logged. Not retried.
class ImsNotifier {
public:
    explicit ImsNotifier(sbi_core::http2::TlsConfig tls);
    void post(std::string url, nlohmann::json body);

private:
    void run(const std::stop_token& stop);
    static constexpr std::size_t kMaxQueued = 10'000;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::deque<std::pair<std::string, nlohmann::json>> queue_;
    std::jthread worker_; // last: it uses everything above
};

struct ImsApi {
    ImsStore& ims;
    SubscriberStore& subscribers;
    SubscriptionStore& subscriptions;
    ImsNotifier& notifier;
    std::string self_base; // the {apiRoot} of Location URIs
};

// `api` must outlive the server.
void add_ims_routes(sbi_core::http2::Server& server, ImsApi& api);

} // namespace hss
