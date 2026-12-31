#pragma once

#include "sbi_core/multipart.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "TS29255_Naf_Authentication.hpp" // ADR-0798
#include "TS29256_Nnef_Authentication.hpp"

// ADR-0798: the NEF (UAS NF) relays UUAA between its consumers (AMF, SMF) and the USS.
//   - Consumer side: Nnef_Authentication, TS 29.256 V19.4.0 5.2.2.2 (AuthenticateAuthorize) and
//     5.2.2.3 (AuthNotify), TS29256_Nnef_Authentication.yaml.
//   - USS side: Naf_Authentication, TS 29.255 V19.3.0 4.2.2.2 / 4.2.2.3,
//     TS29255_Naf_Authentication.yaml (POST {apiRoot}/naf-auth/v1/request-auth, and the
//     reauthRevokeNotification callback).
//   - Procedures: TS 23.256 V19.5.0 5.2.2.2 (UUAA-MM) steps 2-6 and 5.2.3 (UUAA-SM); USS-initiated
//     re-authentication, authorization update and revocation (5.2.4, TS 29.256 5.2.2.3).
// Pure logic, no I/O; the routes live in main.cpp. Private to nfs/nef.
namespace nef::uav {

// A JSON root plus the binary parts it references by RefToBinaryData.contentId. Both YAMLs declare
// application/json only; the AA payload (AuthContainer.authMsgPayload, a RefToBinaryData) travels
// as multipart/related parts, as the NEF's other binary APIs do (maintainer decision 2026-12-13,
// disclosed in ADR-0798).
struct Message {
    nlohmann::json root;
    std::vector<sbi_core::multipart::Part> binary_parts; // content_id set on each
};

// Decodes an application/json or multipart/related body. Error text on a malformed body.
tl::expected<Message, std::string> decode(const std::string& content_type, const std::string& body);

struct Encoded {
    std::string content_type;
    std::string body;
};
// application/json when there are no binary parts, multipart/related otherwise (root part first).
Encoded encode(const Message& message);

// USS selection (TS 23.256 5.2.2.2 step 2): "UAS NF resolves the USS address based on CAA-Level
// UAV ID or considers the pre-configured USS addresses per serving area based on the current
// location of the UAV or uses the provided USS address". Configuration (ADR-0798): a map from USS
// FQDN (authServerAddress) to its base URL, and one default base URL. Resolution from the
// CAA-Level UAV ID and per-serving-area selection are not implemented (disclosed).
struct UssRouting {
    std::map<std::string, std::string> base_url_by_fqdn;
    std::string default_base_url; // empty = none
    // Base URL -> the DNS name in the certificate of that USS. Without one, the host of the URL.
    std::map<std::string, std::string> certificate_name_by_base_url;
};

// TS 33.256 5.2.1.4 and 5.2.1.5: only the USS that authenticated the UAV may have it authenticated
// again or take its authorization back; note 1: known by the identity in its certificate
// (ADR-1028). "localhost" and an IP address are no identity.
bool is_uss(const UssRouting& routing,
            const std::string& uss_base_url,
            const std::vector<std::string>& certificate_names);

// authServerAddress when present must be configured; absent (intermediate round trips, TS 29.256
// 5.2.2.2.1), the USS of the ongoing UUAA; otherwise the default. nullopt = no USS.
std::optional<std::string> resolve_uss(const UssRouting& routing,
                                       const std::optional<std::string>& auth_server_address,
                                       const std::optional<std::string>& ongoing_uss);

// UUAA context: what the NEF keeps between the round trips and for the USS's later notifications
// (TS 29.256 5.2.2.2.1 step 2a "the NEF (UAS-NF) shall store the result"; 5.2.2.3.1 "based on the
// previously stored UUAA context").
struct Context {
    std::string notify_corr_id; // the NEF's, given to the USS and to the consumer
    std::string uss_base_url;
    std::string gpsi;
    std::string service_level_id;
    std::string nf_type;
    std::optional<std::string> consumer_notify_uri; // authNotificationURI
    bool authorized = false;
};

// Bounded (ADR-0798; never-repeat 6), keyed by GPSI + Service Level Device Identity + the
// authNotificationURI of the consumer (the AMF and each PDU session have their own, ADR-0971), and
// by notifyCorrId. Thread-safe.
class ContextStore {
public:
    explicit ContextStore(std::size_t max_entries) : max_entries_(max_entries) {}
    std::optional<Context> find(const std::string& gpsi,
                                const std::string& service_level_id,
                                const std::optional<std::string>& consumer_notify_uri) const;
    // Whichever consumer asked. An authorized one goes first.
    std::optional<Context> find_any(const std::string& gpsi,
                                    const std::string& service_level_id) const;
    std::optional<Context> find_by_corr(const std::string& notify_corr_id) const;
    // Inserts or replaces the context with the same key. False when full.
    bool put(const Context& ctx);
    void erase(const Context& ctx);
    std::size_t size() const;

private:
    mutable std::mutex mutex_;
    std::size_t max_entries_;
    std::map<std::string, Context> by_key_;
};

// Nnef UAVAuthInfo -> Naf UAVAuthInfo (TS 23.256 5.2.2.2 step 3). Carried: gpsi, serviceLevelId,
// ipAddr, pei, authContainer (authMsgType, authMsgPayload, authResult); the NEF's own notifyUri and
// notifyCorrId. Not carried (disclosed): the deprecated authMsg (RefToBinaryData vs string), and
// uavLocInfo (no Cell ID to geographic area translation).
sbi_gen::UAVAuthInfo_Naf_Authentication
to_uss_request(const sbi_gen::UAVAuthInfo_Nnef_Authentication& in,
               const std::string& notify_uri,
               const std::string& notify_corr_id);

// The final USS answer carries an AuthResult (in an authContainer item, or the deprecated
// top-level authResult); intermediate round trips carry none (TS 29.256 5.2.2.2.1 step 2a).
// With results for UUAA and for C2 it is the one for UUAA: "If C2 authorization request is sent
// during UUAA-SM, the final response indicates that at least UUAA has succeeded"
// (table 6.1.3.2.3.1-3).
std::optional<std::string> final_auth_result(const sbi_gen::UAVAuthResponse_Naf_Authentication& r);

// Every payload is for C2 authorization, TS 23.256 5.2.5.2.3.
bool only_c2(const sbi_gen::UAVAuthInfo_Nnef_Authentication& in);

// Naf UAVAuthResponse -> Nnef UAVAuthResponse (TS 23.256 5.2.2.2 step 6). gpsi, serviceLevelId,
// authContainer (authMsgType, authMsgPayload, authResult), the deprecated authResult when the USS
// sent it, authProfIndex; notifyCorrId on the final answer. Not carried (disclosed): authSessAmbr
// (TS 29.255 BitRate vs TS 29.256 Ambr with uplink and downlink, no mapping defined).
sbi_gen::UAVAuthResponse_Nnef_Authentication
to_consumer_response(const sbi_gen::UAVAuthResponse_Naf_Authentication& in,
                     const std::string& gpsi,
                     const std::string& service_level_id,
                     const std::optional<std::string>& notify_corr_id);

// TS 29.255 NotifyType -> TS 29.256 NotifType: REAUTHENTICATE -> REAUTH, REAUTHORIZE ->
// UPDATEAUTH, REVOKE -> REVOKE (TS 29.256 5.2.2.3.1). nullopt for any other value.
std::optional<std::string> to_notif_type(const std::string& notify_type);

// Naf ReauthRevokeNotify -> Nnef AuthNotification (TS 29.256 5.2.2.3.1 step 1). nullopt when the
// notifyType has no mapping.
std::optional<sbi_gen::AuthNotification> to_auth_notification(const sbi_gen::ReauthRevokeNotify& in,
                                                              const std::string& notify_corr_id);

// The contentIds an AuthContainer list references, so that only those binary parts are relayed.
std::vector<std::string> referenced_content_ids(const nlohmann::json& root);

} // namespace nef::uav
