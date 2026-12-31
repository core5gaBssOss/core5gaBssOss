#pragma once

// ADR-0903, N14: a UE that comes from another AMF (TS 23.502 4.2.2.2.2 steps 4, 5 and 10; TS 29.518
// 5.2.2.2.1, 5.2.2.2.2). The new AMF finds the old one at the NRF by the GUAMI in the 5G-GUTI. The
// old AMF gives the context only against the UE's own integrity protected REGISTRATION REQUEST.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "ue_security_context_store.hpp"

namespace amf {

struct Guami {
    std::string mcc;
    std::string mnc;
    std::uint8_t region_id = 0;
    std::uint16_t set_id = 0;
    std::uint8_t pointer = 0;

    friend bool operator==(const Guami&, const Guami&) = default;
};

// The ueContextId of a UE by its 5G-GUTI ("5g-guti-...", TS29518_Namf_Communication.yaml).
std::string ue_context_id(const Guami& guami, std::uint32_t tmsi);
// The 5G-TMSI in it, when the 5G-GUTI is of the AMF `own`.
std::optional<std::uint32_t> tmsi_of(const std::string& ue_context_id, const Guami& own);

// A UE's context as the old AMF gives it. `known`: the UE's entry in the UeContextStore;
// `smf_sm_contexts`: the URI in front of an SM context reference that is not a URI itself.
nlohmann::json ue_context_for_transfer(const UeSecurityContext& security,
                                       std::uint32_t uplink_count,
                                       std::uint32_t next_downlink_count,
                                       const nlohmann::json& known,
                                       const std::string& smf_sm_contexts);

struct TransferredUe {
    UeSecurityContext security;
    // smContextRefs, smContextSnssais and smContextDnns, as the UeContextStore keeps them.
    nlohmann::json sessions = nlohmann::json::object();
    nlohmann::json v2x = nlohmann::json::object(); // ADR-0998: kV2xContext and kV2xPc5Qos
};
// Why not, when a UE cannot be served with what `ue_context` holds.
tl::expected<TransferredUe, std::string> read_transferred_ue(const nlohmann::json& ue_context);

// The `context_transfer` setting.
struct ContextTransferSettings {
    bool enabled = true;
    std::chrono::milliseconds timeout{3000};
};
tl::expected<ContextTransferSettings, std::string>
parse_context_transfer(const nlohmann::json& setting);

// What the new AMF asks the old one. Safe to call from several threads.
class OldAmf {
public:
    OldAmf(ContextTransferSettings settings, std::string nrf_base, sbi_core::http2::TlsConfig tls);

    struct Answer {
        std::string ue_uri; // of the UE at the old AMF; empty: from the UDSF (ADR-0905)
        TransferredUe ue;
    };
    struct NoContext {
        std::string why;
        bool refused = false; // the old AMF is there, and the request is not the UE's
    };
    tl::expected<Answer, NoContext> transfer(const Guami& old_amf,
                                             std::uint32_t tmsi,
                                             Access access,
                                             const std::vector<std::uint8_t>& registration);
    // RegistrationStatusUpdate; nothing without a `ue_uri`. `released`: PDU sessions the old AMF is
    // to release.
    void update_status(const std::string& ue_uri,
                       bool transferred,
                       const std::vector<std::uint8_t>& released);

private:
    const std::string nrf_base_;
    sbi_core::http2::Client client_;
};

} // namespace amf
