#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <unordered_map>

#include "nssai.hpp"

namespace amf {

// The slices of a subscription (Nssai of TS 29.503): the ones used when a UE asks for none it may
// have, and the others.
struct SubscribedNssai {
    Nssai defaults;
    Nssai others;
    // ADR-0907: those of both that need an authentication of their own (TS 23.501 5.15.10).
    Nssai needs_authentication;
    // ADR-0934: the NSSRGs of the slices that have some, and suppressNssrgInd (TS 23.501 5.15.12).
    std::vector<std::pair<ngap::SNssaiBytes, std::vector<std::string>>> groups = {};
    bool all_despite_groups = false;
};

// The answer to a registration, TS 23.501 5.15.5.2.1 and TS 24.501 5.5.1.2.4 / 5.5.1.2.5.
struct SliceDecision {
    // Default S-NSSAIs first. With nothing in `pending` either, the registration is rejected with
    // cause #62.
    Nssai allowed;
    Nssai pending; // ADR-0907: they wait for their own authentication
    Nssai rejected;
    Nssai configured; // told to the UE when it asked for none, or for one it may not have
};

// Slices that share no NSSRG with the allowed ones are in none of the lists but `configured`, and
// there only with `all_despite_groups`: the UE counts as one that does not know NSSRGs.
SliceDecision decide_slices(const std::optional<Nssai>& requested,
                            const SubscribedNssai& subscribed,
                            const Nssai& supported,
                            bool can_authenticate = false); // ADR-0907: the UE and this AMF can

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

// localOffloadingMngtInd of a DNN in the SmfSelectionSubscriptionData of TS 29.503.
bool allows_local_offloading(const nlohmann::json& smf_selection_data,
                             const nlohmann::json& snssai,
                             const std::string& dnn);

// Nudm_SDM_Get of the Slice Selection Subscription Data (TS 29.503 5.2.2.2.2, N8).
class SliceSubscriptions {
public:
    SliceSubscriptions(std::string udm_base,
                       const std::string& nrf_base,
                       const std::string& amf_instance_id,
                       sbi_core::http2::TlsConfig tls);

    // An unknown subscription is empty; an error means the UDM gave no answer.
    tl::expected<SubscribedNssai, std::string> get(const std::string& supi);

    // ADR-0924, TS 23.548 6.10.2.2 step 1: the SMF Selection Subscription Data allow local
    // offloading management for this DNN and slice. An error of the UDM is a no.
    bool local_offloading_allowed(const std::string& supi,
                                  const nlohmann::json& snssai,
                                  const std::string& dnn);

    // ADR-0907: a GPSI of the UE, for the AAA server of a slice; nullopt when it has none.
    tl::expected<std::optional<std::string>, std::string> gpsi(const std::string& supi);
    // The same, asked for once in ten minutes for each UE; no answer is remembered for one minute.
    tl::expected<std::optional<std::string>, std::string> known_gpsi(const std::string& supi);
    // The Aerial UE Indication (TS 29.503 6.1.6.2.4, aerialUeSubInfo) and a GPSI, empty without
    // one.
    struct Aerial {
        bool allowed = false;
        std::string gpsi;
    };
    tl::expected<Aerial, std::string> aerial(const std::string& supi);
    // ADR-0976: the V2xSubscriptionData (TS 29.503 5.2.2.2.18), empty without one.
    tl::expected<nlohmann::json, std::string> v2x(const std::string& supi);
    // The SUPI of a GPSI; nullopt when the UDM knows none or does not answer.
    tl::expected<std::optional<std::string>, std::string> supi_of(const std::string& gpsi);

private:
    tl::expected<std::optional<nlohmann::json>, std::string> ask(const std::string& url);

    const std::string udm_base_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
    struct Known {
        tl::expected<std::optional<std::string>, std::string> gpsi;
        std::chrono::steady_clock::time_point until;
    };
    std::mutex mutex_;
    std::unordered_map<std::string, Known> gpsis_; // by SUPI
};

} // namespace amf
