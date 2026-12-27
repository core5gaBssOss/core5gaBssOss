#pragma once

// ADR-0933: a UE that asks for a slice this AMF does not serve goes to an AMF that does, at its
// registration (TS 23.501 5.15.5.2.1 (A) and (B), TS 23.502 4.2.2.2.3). The NSSF names the target
// AMF set (N22), the NRF its AMFs, and the initial AMF hands one of them the REGISTRATION REQUEST
// and the UE's context, step 7(A) (N14, TS 29.518 5.2.2.3.5.2).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "slice_admission.hpp"
#include "ue_context_transfer.hpp"

namespace amf {

// A subscribed slice that the UE asked for and this AMF does not serve; without one, or when the UE
// asked for none it may have, a default one that it does not serve while it serves no other.
bool needs_other_amf(const std::optional<Nssai>& requested,
                     const SubscribedNssai& subscribed,
                     const Nssai& supported);

// SliceInfoForRegistration of TS 29.531.
nlohmann::json slice_info_for_registration(const std::optional<Nssai>& requested,
                                           const SubscribedNssai& subscribed);

// Where N1 messages of class 5GMM go at the AMFs of a SearchResult that are in `amf_set`
// (mcc-mnc-region-set) or, that being empty, among `candidates`; without `own_instance`.
std::vector<std::string> n1_callbacks(const nlohmann::json& search_result,
                                      const std::string& amf_set,
                                      const std::vector<std::string>& candidates,
                                      const std::string& own_instance);

// What the initial AMF knows of a UE.
struct ReallocatedUe {
    TransferredUe ue;
    std::vector<std::uint8_t> registration; // the whole REGISTRATION REQUEST, in clear
    std::uint32_t ran_ue_id = 0;
    nlohmann::json ran_node_id;   // GlobalRanNodeId
    std::string initial_amf_name; // the gNB finds the N2 connection of the UE by it
    nlohmann::json location;      // UserLocation
};
// N1MessageNotification; its N1 message goes beside it, under this content ID.
inline constexpr const char* kReallocatedRequestId = "registration-request";
nlohmann::json reallocation_notice(const ReallocatedUe& ue);
tl::expected<ReallocatedUe, std::string> read_reallocation(const nlohmann::json& notice,
                                                           std::vector<std::uint8_t> registration);

// The initial AMF's side. Safe to call from several threads.
class AmfReallocation {
public:
    AmfReallocation(std::string nssf_base,
                    std::string nrf_base,
                    std::string amf_instance_id,
                    std::string own_amf_set,
                    sbi_core::http2::TlsConfig tls);

    // True when another AMF has taken the UE. False: this one goes on with it.
    bool hand_over(const std::optional<Nssai>& requested,
                   const SubscribedNssai& subscribed,
                   const nlohmann::json& tai,
                   const ReallocatedUe& ue);

private:
    std::optional<nlohmann::json> get(const std::string& url);

    const std::string nssf_base_, nrf_base_, instance_, own_set_;
    sbi_core::http2::Client client_;
};

// The target AMF's side: the gNBs that this AMF has a connection with, by their GlobalRanNodeId.
class UeArrivals {
public:
    // Must not wait: it runs on a thread of the SBI server.
    using Take = std::function<void(ReallocatedUe)>;

    void open(const nlohmann::json& ran_node_id, const void* connection, Take take);
    // After this `take` does not run any more.
    void close(const void* connection);
    // False when this AMF has no connection with the gNB.
    bool offer(ReallocatedUe ue);

private:
    struct Gnb {
        nlohmann::json id;
        Take take;
    };
    std::mutex mutex_;
    std::map<const void*, Gnb> gnbs_;
};

} // namespace amf
