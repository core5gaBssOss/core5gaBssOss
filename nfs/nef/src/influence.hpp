#pragma once

// An AF's request to influence traffic routing (TS 29.522 4.4.7, TS 23.502 4.3.6), the NEF's side
// (ADR-0883). A request for one UE address goes to the PCF of its PDU session, which the BSF knows
// (Nbsf_Management_Discovery, then Npcf_PolicyAuthorization). Any other request, for a GPSI, a
// group or any UE, is stored in the UDR as TrafficInfluData, with the 3GPP-internal identity from
// the UDM.
//
// TS 29.522 4.4.7.2/3: when the BSF, the PCF, the UDM or the UDR says no, the AF's subscription is
// not created, changed or deleted, and the AF gets the error.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "TS26510_CommonData_grp.hpp"

namespace nef::influence {

// Why `sub` (TrafficInfluSub) is not a request this API takes; std::nullopt: it is.
std::optional<std::string> invalid(const sbi_gen::TrafficInfluSub_TrafficInfluence& sub);
bool by_address(const sbi_gen::TrafficInfluSub_TrafficInfluence& sub);

// The query for the PDU session's binding (TS 29.521 table 5.3.2.3.2-1), and the PCF's address in
// the answer (PcfBinding).
std::string binding_query(const sbi_gen::TrafficInfluSub_TrafficInfluence& sub);
std::optional<std::string> pcf_of(const nlohmann::json& pcf_binding);

// TS 29.514 AppSessionContextReqData: the traffic as one media component with one subcomponent
// for each flow, and its afRoutReq.
nlohmann::json app_session_request(const sbi_gen::TrafficInfluSub_TrafficInfluence& sub,
                                   const std::string& notif_uri);
// The merge patch from one such request to another; medCompN and fNum stay (required).
nlohmann::json app_session_patch(const nlohmann::json& before, const nlohmann::json& after);

struct Peers {
    std::string bsf_base_url; // empty: every UE address is the PCF's below
    std::string pcf_base_url;
    std::string udr_base_url;
    std::string udm_base_url;
    std::string self_base_url;
};

class Broker {
public:
    // `client` adds the tokens (sbi_core::install_default_token_source).
    Broker(Peers peers, sbi_core::http2::Client& client);

    // Creates or changes what the core has for the AF's subscription. The error is the answer for
    // the AF.
    std::optional<sbi_core::http2::Response>
    apply(const std::string& af_id,
          const std::string& sub_id,
          const sbi_gen::TrafficInfluSub_TrafficInfluence& sub,
          const sbi_gen::TrafficInfluData& data);
    std::optional<sbi_core::http2::Response> withdraw(const std::string& af_id,
                                                      const std::string& sub_id);
    // The PCF says the PDU session is gone (Npcf_PolicyAuthorization_Notify, terminationRequest).
    // False: it is not about a subscription with an app session.
    bool session_ended(const std::string& af_id, const std::string& sub_id);

private:
    struct AtCore {
        std::string app_session; // URL at the PCF; empty: the data is in the UDR
        std::string ue;          // the address the app session is for
        nlohmann::json request;  // its ascReqData
    };
    tl::expected<nlohmann::json, sbi_core::http2::Response>
    ask(const std::string& method, const std::string& url, const nlohmann::json& body);
    std::optional<AtCore> at_core(const std::string& key) const;
    std::optional<sbi_core::http2::Response>
    to_pcf(const std::string& af_id,
           const std::string& sub_id,
           const std::optional<AtCore>& before,
           const sbi_gen::TrafficInfluSub_TrafficInfluence& sub);
    std::optional<sbi_core::http2::Response>
    to_udr(const std::string& key,
           const sbi_gen::TrafficInfluSub_TrafficInfluence& sub,
           const sbi_gen::TrafficInfluData& data);
    std::optional<sbi_core::http2::Response> remove(const std::string& key, const AtCore& what);
    std::string influence_url(const std::string& key) const;

    const Peers peers_;
    sbi_core::http2::Client& client_;
    mutable std::mutex mutex_;
    std::map<std::string, AtCore> at_core_; // by "{afId}-{subscriptionId}"
};

} // namespace nef::influence
