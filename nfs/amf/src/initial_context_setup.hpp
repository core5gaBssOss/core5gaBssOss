#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "am_policy.hpp"
#include "pdu_session_resource_setup.hpp"
#include "v2x.hpp"

// ADR-0665: NGAP Initial Context Setup (TS 38.413 V19.4.0 8.3.1, procedure code 14). At the end
// of an initial registration the AMF sends the Registration Accept inside an INITIAL CONTEXT SETUP
// REQUEST rather than a DOWNLINK NAS TRANSPORT (TS 23.502 V19.9.0 4.2.2.2.2 step 21), so the gNB
// establishes the UE context, and with it the AS security context, that a later PDU Session
// Resource Setup needs.
//
// Disclosed scope:
// - no PDU Session Resource Setup List, so no UE Aggregate Maximum Bit Rate either (9.2.2.1:
//   "C-ifPDUsessionResourceSetup"); PDU sessions keep using PDU Session Resource Setup (8.2.1);
// - only the mandatory IEs plus the NAS-PDU: no Mobility Restriction List,
//   Masked IMEISV, Trace Activation or the other optional IEs;
// - one Allowed NSSAI entry (this AMF's single S-NSSAI).
struct ConcreteProtocolIE_Field;

namespace amf::ngap {

// TS 38.413 9.3.1.86 UE Security Capabilities, from the TS 24.501 9.11.3.54 UE security
// capability value (octets 3 onwards, no IEI or length). Each NGAP bitmap is 16 bits; its first
// bit is algorithm 1, so it is the NAS octet shifted left by one (5G-EA0/5G-IA0/EEA0/EIA0, bit 8
// of the NAS octet, has no NGAP position: "all bits equal to 0" means only algorithm 0).
struct UeSecurityCapabilityBits {
    std::array<std::uint8_t, 2> nr_encryption{};
    std::array<std::uint8_t, 2> nr_integrity{};
    std::array<std::uint8_t, 2> eutra_encryption{};
    std::array<std::uint8_t, 2> eutra_integrity{};

    bool operator==(const UeSecurityCapabilityBits&) const = default;
};
// nullopt when the NAS value has fewer than the two mandatory octets. Octets 5-6 (E-UTRA) are
// optional in NAS; absent, the E-UTRA bitmaps are all zero.
std::optional<UeSecurityCapabilityBits>
ngap_security_capabilities(const std::vector<std::uint8_t>& nas_value);

// ADR-0933: Old AMF (TS 38.413 9.3.3.21, id 48), for the first message to a UE that came from it.
ConcreteProtocolIE_Field old_amf_ie(const std::string& name);

struct InitialContextSetupInput {
    std::uint32_t amf_ue_id = 0;
    std::uint32_t ran_ue_id = 0;
    // GUAMI (9.3.3.3): PLMN Identity (3 octets), AMF Region ID (8 bits), AMF Set ID (10 bits),
    // AMF Pointer (6 bits).
    std::array<std::uint8_t, 3> plmn{};
    std::uint8_t amf_region_id = 0;
    std::uint16_t amf_set_id = 0;
    std::uint8_t amf_pointer = 0;
    Nssai allowed_nssai; // 1 to 8 S-NSSAIs (9.3.1.31)
    UeSecurityCapabilityBits security_capabilities;
    // Security Key (9.3.1.87): KgNB, 256 bits.
    std::array<std::uint8_t, 32> kgnb{};
    // NAS-PDU (9.3.3.4), passed transparently to the UE (8.3.1.2): the Registration Accept.
    std::vector<std::uint8_t> nas_pdu;
    // ADR-0755: PDU Session Resource Setup Request List (9.2.2.1, id 71), one item per PDU session
    // whose user plane is re-activated (TS 23.502 V19.9.0 4.2.3.2 step 12). When it is not empty
    // the UE Aggregate Maximum Bit Rate (id 110, "C-ifPDUsessionResourceSetup") goes with it.
    struct PduSession {
        std::uint8_t pdu_session_id = 0;
        SNssaiBytes s_nssai;
        // The SMF's PDU Session Resource Setup Request Transfer (9.3.4.1), unchanged.
        std::vector<std::uint8_t> setup_request_transfer;
    };
    std::vector<PduSession> pdu_sessions;
    // ADR-0909: UE Radio Capability (9.3.1.74, id 117) and UE Radio Capability ID (9.3.1.142,
    // id 264); left out when empty.
    std::vector<std::uint8_t> radio_capability;
    std::vector<std::uint8_t> radio_capability_id;
    std::optional<long> rfsp;       // ADR-0917: Index to RFSP (9.3.1.61, id 31)
    std::optional<AccessTime> time; // ADR-0921
    V2xForGnb v2x;                  // ADR-0976
    std::string old_amf;            // ADR-0933: Old AMF (9.3.3.21, id 48); left out when empty
};

// Aligned-PER bytes of the whole NGAP-PDU, or empty on an encoding failure.
std::vector<std::uint8_t> encode_initial_context_setup_request(const InitialContextSetupInput& in);

struct InitialContextSetupOutcome {
    bool success = false; // RESPONSE (9.2.2.2) or FAILURE (9.2.2.3)
    long amf_ue_id = -1;
    long ran_ue_id = -1;
    // FAILURE only: the Cause (9.3.1.2) as "<group>/<value>", e.g. "radioNetwork/26".
    std::string cause;
    // ADR-0755: PDU Session Resource Setup Response List (id 72) and Failed to Setup List (id 55;
    // in a FAILURE too), each item's transfer opaque to the AMF and relayed to the SMF.
    std::vector<SetupResponseItem> setup;
    std::vector<SetupResponseItem> failed;
};

// Decodes a whole NGAP-PDU; nullopt unless it is a successful or unsuccessful outcome of
// procedure code 14.
std::optional<InitialContextSetupOutcome>
decode_initial_context_setup_outcome(const std::vector<std::uint8_t>& pdu_bytes);

} // namespace amf::ngap
