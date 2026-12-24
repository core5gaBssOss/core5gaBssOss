#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "nssai.hpp"

namespace amf {

// The slices of a subscription (Nssai of TS 29.503): the ones used when a UE asks for none it may
// have, and the others.
struct SubscribedNssai {
    Nssai defaults;
    Nssai others;
};

// The answer to a registration, TS 23.501 5.15.5.2.1 and TS 24.501 5.5.1.2.4 / 5.5.1.2.5.
struct SliceDecision {
    Nssai allowed; // default S-NSSAIs first; empty: the registration is rejected with cause #62
    Nssai rejected;
    Nssai configured; // told to the UE when it asked for none, or for one it may not have
};

SliceDecision decide_slices(const std::optional<Nssai>& requested,
                            const SubscribedNssai& subscribed,
                            const Nssai& supported);

// The S-NSSAI of a session the UE asked for without naming one or, named, whether it is allowed
// (TS 24.501 5.4.5.2.4). nullopt: the UE may not use it.
std::optional<ngap::SNssaiBytes> session_slice(const std::optional<ngap::SNssaiBytes>& requested,
                                               const Nssai& allowed);

// The S-NSSAI recorded in a UE context when session `psi` was set up ("smContextSnssais"), else
// `fallback`.
ngap::SNssaiBytes recorded_session_slice(const std::optional<nlohmann::json>& ue_context,
                                         const std::string& psi,
                                         const ngap::SNssaiBytes& fallback);

// TS 29.571 Snssai, both ways. A malformed one is nullopt.
nlohmann::json to_json(const ngap::SNssaiBytes& slice);
std::optional<ngap::SNssaiBytes> slice_from_json(const nlohmann::json& snssai);
Nssai nssai_from_json(const nlohmann::json& list);
std::string to_string(const Nssai& nssai);

// Nudm_SDM_Get of the Slice Selection Subscription Data (TS 29.503 5.2.2.2.2, N8).
class SliceSubscriptions {
public:
    SliceSubscriptions(std::string udm_base,
                       const std::string& nrf_base,
                       const std::string& amf_instance_id,
                       sbi_core::http2::TlsConfig tls);

    // An unknown subscription is empty; an error means the UDM gave no answer.
    tl::expected<SubscribedNssai, std::string> get(const std::string& supi);

private:
    const std::string udm_base_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
};

} // namespace amf
