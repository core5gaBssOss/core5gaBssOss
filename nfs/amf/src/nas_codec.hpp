#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "access.hpp"
#include "aka_crypto/kdf.hpp"
#include "nssai.hpp"
#include "v2x.hpp"

// Minimal NAS-5GS (TS 24.501) codec -- Stage 2+ of docs/DECISIONS.md's staged NGAP/NAS plan.
// Hand-rolled: NAS-5GS is TLV-encoded, not ASN.1, so no codegen tool applies the way NGAP's PER
// codec does (see ADR-0031 for why "hand-rolled partial parsing" was explicitly rejected for
// NGAP -- that concern doesn't transfer here, since there's no asn1c-equivalent for NAS-5GS to
// generate from in the first place; every real 5GC's NAS layer is hand-written for the same
// reason). Byte layouts below were derived by reading
// simulators/ransim/vendor/UERANSIM/src/lib/nas as a read-only reference oracle (arms-length per
// ADR-0016/ADR-0031 -- never copied, only read to confirm the real wire format against TS 24.501/
// TS 24.007's well-known message structures). Scope is exactly what this build's staged plan
// needs -- RegistrationRequest decode (SUCI extraction only, null protection scheme),
// AuthenticationRequest encode, AuthenticationResponse/AuthenticationFailure decode,
// SecurityModeCommand encode, and SecurityModeComplete decode -- not a general NAS parser.

namespace amf::nas {

// ADR-0749, TS 24.501 V19.8.0 4.4.3.1: the estimated uplink NAS COUNT of a received message. Its
// sequence number part is the received sequence number; the overflow counter is chosen so the
// estimate is not below `next_expected` (the stored NAS COUNT + 1), because this AMF cannot
// guarantee a lower one was never accepted. A message whose estimate is not the UE's real COUNT
// fails its MAC check, so a replayed message is rejected (4.4.3.2).
std::uint32_t estimate_uplink_count(std::uint32_t next_expected, std::uint8_t received_sqn);

// ADR-1050: sees each message that goes out ciphered, and each ciphered one that came in and passed
// its MAC check: `pdu` as on the wire and what is in it, or in its ciphered NAS message container.
// Set it before the first message; it is called on any thread and must not throw.
using Opened = std::function<void(const std::vector<std::uint8_t>& pdu,
                                  const std::vector<std::uint8_t>& plain)>;
void on_opened(Opened see);

struct RegistrationRequestInfo {
    // ADR-1017: the SUCI of TS 29.571 SupiOrSuci, with the null scheme, profile A or profile B:
    // "suci-0-<mcc>-<mnc>-<routing indicator>-<scheme>-<key id>-<scheme output>" for an IMSI and
    // "suci-1-<realm>-..." for a NAI (ADR-0908). The UDM decides who it is.
    std::string supi;
    // Raw TLV *value* bytes (NOT including the 0x2E IEI byte) of the UE Security Capability IE
    // (TS 24.501 §9.11.3.54), captured verbatim so Stage 4's SecurityModeCommand can replay it
    // unmodified -- the UE rejects SMC with UE_SECURITY_CAP_MISMATCH otherwise (TS 24.501 §5.4.2,
    // the anti-bidding-down-attack check), confirmed against
    // simulators/ransim/vendor/UERANSIM/src/ue/nas/mm/security.cpp's own
    // `DeepEqualsIe(msg.replayedUeSecurityCapabilities, createSecurityCapabilityIe())`. This
    // project doesn't need to interpret the bitmap (which algorithms the UE supports) since it
    // always selects the same fixed pair (128-NEA2/128-NIA2, see aka_crypto/nas_security.hpp) --
    // byte-exact replay is all TS 24.501 requires here. Empty if the IE wasn't present (out of
    // scope: no real UE config in this project ever omits it, see
    // simulators/ransim/vendor/UERANSIM/src/ue/nas/mm/register.cpp's unconditional
    // `request->ueSecurityCapability = createSecurityCapabilityIe()`).
    std::vector<std::uint8_t> ue_security_capability;
    // ADR-0486: 5GS update type IE (IEI 0x53, TS 24.501 §9.11.3.9A) octet 3 bit 1, "SMS over NAS
    // supported" -- false when the IE is absent (§5.5.1.2.4 treats absent as not requested).
    bool sms_requested = false;
    bool slice_authentication = false; // ADR-0907: 5GMM capability (9.11.3.1), "NSSAA"
    bool racs = false;                 // ADR-0909: 5GMM capability, "RACS"
    amf::Pc5Radio pc5;                 // ADR-0976: 5GMM capability, V2X over PC5
    // ADR-0909: 5GS update type, "UE radio capability update needed", and the UE Radio Capability
    // ID (9.11.3.68) as digits; empty without a usable one.
    bool radio_update_needed = false;
    std::string radio_capability_id;
    std::vector<std::uint8_t> message; // ADR-0933: the message as it came
};

// Returns std::nullopt (the caller logs why) if the NAS-PDU isn't a plain, unprotected
// RegistrationRequest carrying a SUCI of an IMSI or a NAI (null scheme, profile A or B) --
// every other case (ciphered NAS, GUTI-based registration, another protection scheme) is
// explicitly out of scope for this stage, not silently misparsed.
std::optional<RegistrationRequestInfo>
decode_registration_request(const std::vector<std::uint8_t>& nas_pdu);

// ADR-0754: the mobility and periodic registration update (TS 24.501 V19.8.0 5.5.1.3, TS 23.502
// V19.9.0 4.2.2.2.2). A registered UE sends a REGISTRATION REQUEST identifying itself with its
// 5G-GUTI, integrity protected with its current 5G NAS security context and not ciphered (TS
// 24.501 4.4.6 b)); any non-cleartext IEs travel inside a NAS message container IE whose value
// part is ciphered (4.4.6 b) 1), 4.4.3.4).
//
// 5GS registration type values, TS 24.501 table 9.11.3.7.1 (bits 1 to 3).
inline constexpr std::uint8_t kRegistrationTypeInitial = 0b001;
inline constexpr std::uint8_t kRegistrationTypeMobilityUpdating = 0b010;
inline constexpr std::uint8_t kRegistrationTypePeriodicUpdating = 0b011;

// Step 1: the cleartext part, read before any key is known (the 5G-GUTI says which security
// context to verify with). nullopt unless the NAS-PDU is an integrity protected (security header
// type 1) REGISTRATION REQUEST whose 5GS mobile identity is a 5G-GUTI (TS 24.501 9.11.3.4). No MAC
// is checked, so this alone never authenticates the UE.
struct GutiRegistrationPeek {
    std::uint8_t registration_type = 0; // 5GS registration type value, bits 1-3
    std::uint8_t ngksi = 0;             // NAS key set identifier, TS 24.501 9.11.3.32
    std::array<std::uint8_t, 3> plmn{}; // the 5G-GUTI's MCC/MNC octets, as encoded
    std::uint8_t amf_region_id = 0;
    std::uint16_t amf_set_id = 0;
    std::uint8_t amf_pointer = 0;
    std::uint32_t tmsi = 0;
};
std::optional<GutiRegistrationPeek>
peek_guti_registration_request(const std::vector<std::uint8_t>& nas_pdu);

// ADR-0960: a REGISTRATION REQUEST that names its UE by a 5G-GUTI only, and that no security
// context can vouch for: one without security protection, or an initial registration. The message
// without its protection.
struct UnnamedRegistration {
    GutiRegistrationPeek cleartext;
    bool was_protected = false;
    std::vector<std::uint8_t> message;
};
std::optional<UnnamedRegistration>
peek_unnamed_registration(const std::vector<std::uint8_t>& nas_pdu);

// IDENTITY REQUEST for the SUCI (TS 24.501 V19.8.0 8.2.21).
std::vector<std::uint8_t> encode_identity_request();

// The registration request with the 5GS mobile identity of an IDENTITY RESPONSE (8.2.22) in place
// of its 5G-GUTI. An integrity protected response is taken without a check (4.4.4.3). Nothing when
// `nas_pdu` is not an IDENTITY RESPONSE.
std::optional<std::vector<std::uint8_t>>
name_registration(const std::vector<std::uint8_t>& unnamed_message,
                  const std::vector<std::uint8_t>& nas_pdu);

struct GutiRegistrationRequestInfo {
    bool mac_valid = false;
    // The uplink NAS COUNT estimated from the sequence number (TS 24.501 4.4.3.1), used for the
    // MAC check and to decipher the NAS message container.
    std::uint32_t uplink_count = 0;
    GutiRegistrationPeek cleartext;
    // From the NAS message container when the UE sent one (it then holds the entire REGISTRATION
    // REQUEST, which TS 24.501 4.4.6 makes the message that triggered the procedure), otherwise
    // from the cleartext message. Bitmaps as in ServiceRequestInfo: bit N is PSI(N).
    std::optional<std::uint16_t> uplink_data_status; // TS 24.501 9.11.3.57, IEI 0x40
    std::optional<std::uint16_t> pdu_session_status; // TS 24.501 9.11.3.44, IEI 0x50
    std::vector<std::uint8_t> ue_security_capability;
    std::optional<Nssai> requested_nssai; // TS 24.501 9.11.3.37, IEI 0x2F
    bool sms_requested = false;           // ADR-0890: 5GS update type (9.11.3.9A), IEI 0x53
    bool slice_authentication = false;    // ADR-0907: 5GMM capability (9.11.3.1), "NSSAA"
    bool racs = false;                    // ADR-0909: 5GMM capability, "RACS"
    amf::Pc5Radio pc5;                    // ADR-0976: 5GMM capability, V2X over PC5
    // ADR-0909: 5GS update type, "UE radio capability update needed", and the UE Radio Capability
    // ID (9.11.3.68) as digits; empty without a usable one.
    bool radio_update_needed = false;
    std::string radio_capability_id;
    bool nas_message_container_present = false;
    std::vector<std::uint8_t> service_level_aa; // 9.11.2.10, IEI 0x72: its contents
};

// Step 2: verifies the MAC with the context the caller found for the peeked 5G-TMSI, then
// deciphers the NAS message container if present. nullopt when the envelope is not a
// GUTI-identified REGISTRATION REQUEST at all; mac_valid=false when it is but does not verify
// (or its deciphered container is not a REGISTRATION REQUEST).
std::optional<GutiRegistrationRequestInfo>
decode_guti_registration_request(const aka_crypto::NasIntKey& knas_int,
                                 const aka_crypto::NasEncKey& knas_enc,
                                 std::uint32_t uplink_count,
                                 const std::vector<std::uint8_t>& nas_pdu);

// ADR-0930, TS 24.501 5.5.1.3.2 and 4.4.6: the REGISTRATION REQUEST of a UE that comes from 4G. Its
// 5G-GUTI is one mapped from the GUTI that the MME gave it. It is plain, or protected with a 5G
// security context of before; the MME is who can verify the TRACKING AREA UPDATE REQUEST inside.
struct FromEpsRequest {
    GutiRegistrationPeek cleartext;
    std::vector<std::uint8_t> eps_nas; // 9.11.3.24
    std::vector<std::uint8_t> ue_security_capability;
};
// nullopt unless its UE status (9.11.3.56) says that it is registered in 4G.
std::optional<FromEpsRequest> read_registration_from_eps(const std::vector<std::uint8_t>& nas_pdu);

// TS 33.501 8.5.2 step 4: a TRACKING AREA UPDATE REQUEST or ATTACH REQUEST
// (TS 24.301 8.2.29, 8.2.4) of a UE that has gone to 4G, protected with its 5G security context.
// Its uplink NAS COUNT, when the MAC and the key set identifier are right.
std::optional<std::uint32_t> verify_eps_request(const aka_crypto::NasIntKey& knas_int,
                                                std::uint32_t next_uplink_count,
                                                std::uint8_t ngksi,
                                                bool attach,
                                                const std::vector<std::uint8_t>& nas_pdu);

// A tracking area identity as NGAP and NAS carry it: PLMN identity (3 octets, TS 24.008
// 10.5.1.13 BCD) and TAC (3 octets).
struct TrackingAreaIdentity {
    std::array<std::uint8_t, 3> plmn{};
    std::array<std::uint8_t, 3> tac{};
};

// The optional REGISTRATION ACCEPT IEs ADR-0754 adds (TS 24.501 V19.8.0 table 8.2.7.1.1), encoded
// in the table's order after the 5G-GUTI.
struct RegistrationAcceptExtras {
    // TAI list, IEI 0x54 (9.11.3.9): one partial list of type "00" with this one TAI.
    std::optional<TrackingAreaIdentity> tai;
    // ADR-0818: 5GS network feature support, IEI 0x21 (9.11.3.5), with IMS-VoPS-3GPP set. Left out
    // when false: the UE reads an absent IE as all bits zero (8.2.7.8).
    bool ims_vops_3gpp = false;
    // PDU session status, IEI 0x50 (9.11.3.44).
    std::optional<std::uint16_t> pdu_session_status;
    // PDU session reactivation result, IEI 0x26 (9.11.3.42): bit PSI(N)=1 means the UE asked for
    // the user plane of PDU session N in its Uplink data status and it was not re-established.
    std::optional<std::uint16_t> pdu_session_reactivation_result;
    // ADR-0960: T3512 value, IEI 0x5E (9.11.2.5), only over 3GPP access (8.2.7.16).
    std::optional<std::uint8_t> t3512;
    // ADR-0871: IEI 0x15, 0x11 and 0x31 (9.11.3.37, 9.11.3.46). An empty one is left out.
    Nssai allowed_nssai;
    Nssai rejected_nssai;
    Nssai configured_nssai;
    // ADR-0907: slices that wait for their own authentication, and those that failed it.
    Nssai pending_nssai;
    Nssai not_authorized_nssai;
    // ADR-0909: UE Radio Capability ID (0x67) for the UE to keep, or that it shall delete those of
    // this network (0xE-).
    std::string radio_capability_id;
    bool delete_radio_capability_ids = false;
    std::vector<std::uint8_t> service_level_aa; // IEI 0x7B: its contents
};

// ngksi: 0-6, a fresh key set identifier this AMF is allocating for this authentication run (no
// prior security context exists yet, so any fresh value is correct; this lab's single-UE-at-a-time
// scope, see ADR-0031, makes a fixed value 0 unambiguous -- disclosed, not a spec-mandated value).
std::vector<std::uint8_t> encode_authentication_request(const std::array<std::uint8_t, 16>& rand,
                                                        const std::array<std::uint8_t, 16>& autn,
                                                        int ngksi);
// ADR-0908: with an EAP request in place of RAND and AUTN (TS 24.501 V19.8.0 5.4.1.2.4.2).
std::vector<std::uint8_t> encode_authentication_request(const std::vector<std::uint8_t>& eap,
                                                        int ngksi);
// 8.2.5; `eap`: the EAP failure, left out when empty.
std::vector<std::uint8_t> encode_authentication_reject(const std::vector<std::uint8_t>& eap);

// Result of decoding a NAS-PDU carried in UplinkNASTransport in response to a Stage 2
// AuthenticationRequest -- TS 24.501 defines exactly two real outcomes here,
// AuthenticationResponse (success, carries RES*) or AuthenticationFailure (carries a
// cause and, for a SQN synchronization failure specifically, AUTS). Both are decoded here --
// not just the success path -- because a real UE talking to this project's currently-seeded test
// subscriber (see docs/DECISIONS.md ADR-0032) *always* hits the failure path on first contact
// (UDM's seeded SQN is TS 35.207 Test Set 1's fixed, large value, which legitimately exceeds any
// fresh UE's SQN-MS=0), so decoding it correctly (not crashing, not misparsing) matters in
// practice, not just in theory.
struct AuthenticationOutcome {
    bool success = false;
    // Valid iff success. TS 24.501 §9.11.3.17 AuthenticationResponseParameter -- RES*, 16 octets.
    std::array<std::uint8_t, 16> res_star{};
    // Or the UE's EAP response (ADR-0908); empty in 5G AKA.
    std::vector<std::uint8_t> eap;
    // Valid iff !success. TS 24.501 §9.11.3.28 5GMM cause -- e.g. 0x14 MAC_FAILURE,
    // 0x15 SYNCH_FAILURE (numeric values confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's EMmCause, not guessed).
    std::uint8_t mm_cause = 0;
    // Valid iff !success and the UE included one (TS 24.501 §9.11.3.1
    // AuthenticationFailureParameter) -- present for SYNCH_FAILURE, absent otherwise. 14 octets:
    // SQN xor AK (6) || MAC-S (8), confirmed against
    // simulators/ransim/vendor/UERANSIM/src/ue/nas/keys.cpp's CalculateAuts, not assumed from
    // general AKA knowledge alone.
    //
    // STALE COMMENT CORRECTED (ADR-0265): this used to read "Resynchronization ... is NOT
    // implemented -- disclosed gap, see ADR-0032". That stopped being true at ADR-0037, which
    // implemented AMF-side SQN resynchronisation (see ngap_task.cpp's own `sqn_resync_attempted`
    // and the `resync_info` it passes to AUSF). This field is decoded, surfaced, and now really
    // acted on. Corrected rather than left to justify current behaviour with an obsolete reason --
    // the same discipline ADR-0250/0256/0257/0258 applied elsewhere.
    std::optional<std::array<std::uint8_t, 14>> auts;
};

// Returns std::nullopt (the caller logs why) for anything other than a plain, unprotected
// AuthenticationResponse carrying authenticationResponseParameter (RES*) or an EAP message, or a
// plain AuthenticationFailure.
std::optional<AuthenticationOutcome>
decode_authentication_outcome(const std::vector<std::uint8_t>& nas_pdu);

// Encodes a SecurityModeCommand (TS 24.501 §8.2.25, network->UE), integrity-protected only (never
// ciphered -- the UE cannot yet be assumed to trust the new KNASenc when it first receives this
// message, confirmed against
// simulators/ransim/vendor/UERANSIM/src/ue/nas/enc.cpp's own MakeSecurityHeaderType always
// returning INTEGRITY_PROTECTED_WITH_NEW_SECURITY_CONTEXT for this message type regardless of the
// selected ciphering algorithm), secured with 128-NIA2 over knas_int. Only the mandatory IEs this
// stage's single-UE, single-algorithm-pair happy path needs are encoded --
// selectedNasSecurityAlgorithms (fixed to 128-NEA2/128-NIA2, this project's only implemented pair),
// a fresh ngKSI=0, and ue_security_capability replayed verbatim (see RegistrationRequestInfo's own
// comment). Optional IEs (EPS algorithms, additional5GSecurityInformation,
// replayedS1UeNetworkCapability) are out of scope -- disclosed simplification,
// not silently dropped support for a case this build actually hits.
//
// downlink_count: this association's NAS downlink COUNT for this message. This project's
// single-registration-per-association scope (ADR-0031) means this is always the first secured
// downlink message, so callers always pass 0 -- kept as an explicit parameter (not hardcoded)
// so a future multi-message-per-association stage doesn't need a signature change.
// ADR-0930: what the SECURITY MODE COMMAND has beside the algorithms (8.2.25).
struct SecurityModeExtras {
    std::uint8_t ngksi = 0;
    // Selected EPS NAS security algorithms (8.2.25.4): EEA in bits 5 to 7, EIA in bits 1 to 3; and
    // the S1 UE network capability its replayed S1 UE security capabilities are from (8.2.25.8).
    std::optional<std::uint8_t> eps_algorithms;
    std::vector<std::uint8_t> s1_ue_network_capability;
    bool whole_request = false; // "Retransmission of the initial NAS message requested" (8.2.25.5)
};
std::vector<std::uint8_t>
encode_security_mode_command(const aka_crypto::NasIntKey& knas_int,
                             const aka_crypto::NasEncKey& knas_enc,
                             const std::vector<std::uint8_t>& ue_security_capability,
                             std::uint32_t downlink_count,
                             bool request_imeisv = false, // ADR-0894, 8.2.25.2
                             // ADR-0908: the EAP success; the ABBA goes with it (8.2.25.7, .8).
                             const std::vector<std::uint8_t>& eap_success = {},
                             const SecurityModeExtras& extras = {});

struct SecurityModeCompleteOutcome {
    // False means the MAC genuinely didn't verify (wrong keys, a tampered/replayed message, or a
    // NAS COUNT desync) -- a real, caller-visible outcome, not a decode failure. A decode failure
    // (message too short/wrong EPD/wrong security header type to even be a candidate) is instead
    // std::nullopt from decode_security_mode_complete itself, so the two are never conflated.
    bool mac_valid = false;
    // ADR-0749: the uplink NAS COUNT estimated from the message's sequence number (TS 24.501
    // 4.4.3.1); after a valid MAC the caller stores uplink_count + 1 as its next expected COUNT.
    std::uint32_t uplink_count = 0;
    // ADR-0871: the requested NSSAI of the whole REGISTRATION REQUEST in the NAS message container.
    // It is no cleartext IE (TS 24.501 4.4.6), so a UE without a security context sends it here.
    std::optional<Nssai> requested_nssai;
    // ADR-0890: "SMS requested" of that whole request, which is no cleartext IE either; absent
    // without a container. False when the request has no 5GS update type.
    std::optional<bool> sms_requested;
    // ADR-0894: the IMEISV IE as a Pei of TS 29.571, "imeisv-" and 16 digits. Absent when the UE
    // sent none, or one that is no IMEISV.
    std::optional<std::string> pei;
    std::vector<std::uint8_t> request; // ADR-0933: that whole request; empty without a container
    // ADR-0930: the S1 UE network capability of a UE whose 5GMM capability says "S1 mode
    // supported".
    std::vector<std::uint8_t> s1_ue_network_capability;
    bool slice_authentication = false; // ADR-0907: 5GMM capability (9.11.3.1), "NSSAA"
    bool racs = false;                 // ADR-0909: 5GMM capability, "RACS"
    amf::Pc5Radio pc5;                 // ADR-0976: 5GMM capability, V2X over PC5
    // ADR-0909: 5GS update type, "UE radio capability update needed", and the UE Radio Capability
    // ID (9.11.3.68) as digits; empty without a usable one.
    bool radio_update_needed = false;
    std::string radio_capability_id;
    std::vector<std::uint8_t> service_level_aa; // 9.11.2.10, IEI 0x72: its contents
};

// Verifies MAC (128-NIA2) and deciphers (128-NEA2) a NAS-PDU carried in UplinkNASTransport,
// expected to be a SecurityModeComplete (TS 24.501 §8.2.26) responding to
// encode_security_mode_command's output. uplink_count mirrors downlink_count's own doc comment --
// always 0 in this project's current scope.
std::optional<SecurityModeCompleteOutcome>
decode_security_mode_complete(const aka_crypto::NasIntKey& knas_int,
                              const aka_crypto::NasEncKey& knas_enc,
                              std::uint32_t uplink_count,
                              const std::vector<std::uint8_t>& nas_pdu);

// ADR-0933: the same from a whole REGISTRATION REQUEST in clear, that another AMF has checked.
// nullopt when it is none.
std::optional<SecurityModeCompleteOutcome>
read_whole_registration_request(const std::vector<std::uint8_t>& request);

// Encodes a RegistrationAccept (TS 24.501 §8.2.7, network->UE), integrity-protected AND ciphered
// (the normal secured-message case, not SecurityModeCommand's "new security context" variant --
// by this point the NAS security context is established and confirmed, not being bootstrapped).
// Encodes the one mandatory IE (registrationResult) plus, as of the ServiceRequest gap-closure
// (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075), the real optional 5G-GUTI IE (TS 24.501
// §9.11.3.4, IEI 0x77, confirmed against
// simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.cpp's own RegistrationAccept::onBuild) --
// without a GUTI, a UE has no TMSI to identify itself with on a later ServiceRequest, so this was
// a real, load-bearing prerequisite, not an independent nice-to-have. Still-disclosed IEs left
// out: allowed NSSAI, etc. -- out of this project's scope. ADR-0818 added 5GS network feature
// support (IMS voice over PS only). ADR-0754 added the TAI list, PDU session status and PDU session
// reactivation result (`extras`).
//
// tmsi: the fresh 5G-TMSI this AMF is assigning (allocated by the caller, e.g. via a Redis INCR --
// see ngap_task.cpp -- so it's unique across this AMF instance's own lifetime, matching
// ChargingDataStore's own real ID-allocation precedent). amf_region_id/amf_set_id/amf_pointer:
// this AMF instance's own real, disclosed lab identity (TS 24.501 §9.11.3.4's own GUTI structure
// needs all three to let a UE's later ServiceRequest be routed back to the AMF that issued the
// GUTI -- this project's own single-AMF-instance lab scope means these are fixed, disclosed
// constants, not a real multi-AMF-set deployment's dynamically-assigned values).
//
// downlink_count: this association's second secured downlink message (the first was
// SecurityModeCommand's downlink_count=0) -- callers always pass 1 in this project's current
// single-registration-per-association scope, kept explicit for the same reason
// encode_security_mode_command's downlink_count parameter is.
std::vector<std::uint8_t> encode_registration_accept(const aka_crypto::NasIntKey& knas_int,
                                                     const aka_crypto::NasEncKey& knas_enc,
                                                     std::uint32_t downlink_count,
                                                     std::uint32_t tmsi,
                                                     std::uint8_t amf_region_id,
                                                     std::uint16_t amf_set_id,
                                                     std::uint8_t amf_pointer,
                                                     bool sms_allowed = false,
                                                     const RegistrationAcceptExtras& extras = {});

// ADR-0754: REGISTRATION REJECT without NAS security protection, for a registration update whose
// 5G-GUTI has no security context here or whose integrity check fails -- there is no context to
// protect it with. TS 24.501 4.4.4.2 e) has the UE accept it unprotected (cause not #76, #78, #81
// or #82). With cause #9 "UE identity cannot be derived by the network" the UE deletes its
// 5G-GUTI and TAI list and starts an initial registration (5.5.1.3.5).
std::vector<std::uint8_t> encode_registration_reject_plain(std::uint8_t mm_cause);

// RegistrationReject (TS 24.501 §8.2.8) -- ADR-0278, sent when Network Slice Admission Control
// refuses the UE's slice. SECURED, because this is only reachable after SecurityModeComplete has
// succeeded and a NAS security context therefore exists (contrast encode_service_reject_plain,
// whose plain form exists precisely for the case where there is none).
//
// mm_cause: TS 24.501 §9.11.3.2 5GMM cause. The NSAC case is 0x45
// INSUFFICIENT_RESOURCES_FOR_SLICE, read from
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's EMmCause, the same real source this
// file's other cause values cite.
//
// rejected_nssai: IEI 0x69, with cause #62 "No network slices available" (5.5.1.2.5, ADR-0871).
//
// downlink_count: 1 -- it replaces RegistrationAccept, which is this association's second secured
// downlink message (SecurityModeCommand was 0). A rejected UE never receives both.
std::vector<std::uint8_t> encode_registration_reject(const aka_crypto::NasIntKey& knas_int,
                                                     const aka_crypto::NasEncKey& knas_enc,
                                                     std::uint32_t downlink_count,
                                                     std::uint8_t mm_cause,
                                                     const Nssai& rejected_nssai = {});

struct RegistrationCompleteOutcome {
    // Same split as SecurityModeCompleteOutcome::mac_valid -- see that struct's own comment.
    bool mac_valid = false;
    // ADR-0749: the uplink NAS COUNT estimated from the message's sequence number (TS 24.501
    // 4.4.3.1); after a valid MAC the caller stores uplink_count + 1 as its next expected COUNT.
    std::uint32_t uplink_count = 0;
};

// Verifies MAC and deciphers a NAS-PDU carried in UplinkNASTransport, expected to be a
// RegistrationComplete (TS 24.501 §8.2.6) responding to encode_registration_accept's output --
// the final message of the registration procedure this project's staged NGAP/NAS plan targets.
// uplink_count: this association's second secured uplink message (the first was
// SecurityModeComplete's uplink_count=0) -- callers always pass 1 in this project's current scope.
//
// CORRECTED (ADR-0267): this comment used to say "NOT CURRENTLY CALLED ... unreachable in
// practice", on the reasoning that a real UE only sends RegistrationComplete if
// RegistrationAccept carried a 5G-GUTI, an NSSCI=CHANGED indication, or a configuredNSSAI
// (UERANSIM's own receiveInitialRegistrationAccept,
// simulators/ransim/vendor/UERANSIM/src/ue/nas/mm/register.cpp:346-426) -- and that
// encode_registration_accept sends none of those. The second half stopped being true when
// ADR-0075 added a real 5G-GUTI to encode_registration_accept, so a real UE now genuinely owes a
// RegistrationComplete. It is called: handle_uplink_nas_transport_registration_complete in
// nfs/amf/src/ngap_task.cpp, on the AwaitingRegistrationComplete phase, and ADR-0267's test drives
// it end to end.
// ADR-0754: uplink_count is now whatever COUNT the caller expects next (1 after an initial
// registration; the stored context's next value after a registration update).
std::optional<RegistrationCompleteOutcome>
decode_registration_complete(const aka_crypto::NasIntKey& knas_int,
                             const aka_crypto::NasEncKey& knas_enc,
                             std::uint32_t uplink_count,
                             const std::vector<std::uint8_t>& nas_pdu);

struct UlNasTransportInfo {
    // Same split as SecurityModeCompleteOutcome::mac_valid -- see that struct's own comment.
    bool mac_valid = false;
    // ADR-0749: the uplink NAS COUNT estimated from the message's sequence number (TS 24.501
    // 4.4.3.1); after a valid MAC the caller stores uplink_count + 1 as its next expected COUNT.
    std::uint32_t uplink_count = 0;
    // Valid iff mac_valid. TS 24.501 §9.11.3.41 5GS PDU Session Identity 2. 0 (never a valid
    // assigned value, TS 24.501 range is 1-15) means the UE didn't include it -- out of scope:
    // this project's only implemented SM procedure (PDU Session Establishment) always includes
    // it, per simulators/ransim/vendor/UERANSIM/src/ue/nas/sm/transport.cpp's own unconditional
    // `ulTransport.pduSessionId = ...`.
    std::uint8_t pdu_session_id = 0;
    // TS 24.501 §9.11.2.1a (DNN), decoded from TS 23.003 §9.1's label-length-prefixed APN
    // encoding back into a dotted string (e.g. "internet"), confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/utils.cpp's own DnnFromApn (the exact inverse
    // operation). std::nullopt if the UE didn't include it.
    std::optional<std::string> dnn;
    // TS 24.501 §9.11.2.8 (S-NSSAI) -- only the SST(+SD) case is decoded (this project's only
    // configured S-NSSAI shape, sst=1/sd=1, see simulators/ransim/config/gnb.yaml); the
    // mapped-HPLMN-S-NSSAI length variants (TS 24.501's own IESNssai::Decode has five, this
    // decodes one) are out of scope, disclosed rather than silently misparsed -- an S-NSSAI with
    // a different length just leaves these std::nullopt.
    std::optional<std::uint8_t> snssai_sst;
    std::optional<std::array<std::uint8_t, 3>> snssai_sd;
    // The opaque 5GSM payload container bytes (the PDU Session Establishment Request itself), NOT
    // decoded here (see this function's own comment for why) but captured verbatim so the caller
    // can forward them to SMF as SmContextCreateData.n1SmMsg, TS 29.502's real mechanism for
    // getting the actual 5GSM content to the NF that's allowed to understand it. Added by
    // docs/DECISIONS.md ADR-0038 -- previously this project discarded these bytes entirely.
    std::vector<std::uint8_t> payload_container;
    // ADR-0486: TS 24.501 §9.11.3.40 payload container type -- 1 (N1 SM information) or 2 (SMS);
    // every other type still decodes as "not a message this function decodes" (mac_valid=false).
    std::uint8_t payload_container_type = 0;
    // ADR-0523: TS 24.501 9.11.3.47 Request type (Type-1, IEI 0x8-), the low 3 bits. Absent for a
    // 5GSM message that is not a PDU SESSION ESTABLISHMENT REQUEST (TS 24.501 5.4.5.2.2), which
    // the AMF then forwards to the SMF holding that PDU session.
    std::optional<std::uint8_t> request_type;
};

// Verifies MAC and deciphers a NAS-PDU carried in UplinkNASTransport, expected to be a
// UlNasTransport (TS 24.501 §8.2.10) wrapping N1 SM information (payloadContainerType=1) -- this
// project's only implemented post-registration NAS procedure, PDU Session Establishment
// (TS 23.502 §4.3.2.2.1). The actual 5GSM payload container bytes (the PDU Session Establishment
// Request itself) are NOT decoded here -- TS 24.501's whole point of the payload-container
// mechanism is that AMF routes SM messages without understanding their contents; only SMF decodes
// real 5GSM content. The container bytes are still captured verbatim (UlNasTransportInfo::
// payload_container, ADR-0038) so the caller can forward them to SMF unmodified, matching the real
// mechanism: AMF stays opaque to the content, SMF is the only NF that parses it. The
// transport-level optional IEs that determine WHERE to route the request (PDU session ID, S-NSSAI,
// DNN) are additionally extracted; requestType/oldPduSessionId/additionalInformation are walked
// past (skipped) to reach them but not surfaced -- unused by SMF's current CreateSMContext handler.
//
// uplink_count: this association's THIRD secured uplink message -- SecurityModeComplete=0,
// RegistrationComplete=1, so this UlNasTransport is 2. CORRECTED (ADR-0267): this comment said
// "second ... no RegistrationComplete is ever sent ... callers pass 1", which was already
// contradicted by the caller (handle_uplink_nas_transport_pdu_session_establishment passes 2, and
// says why in its own comment) after ADR-0075 gave RegistrationAccept a real 5G-GUTI. The code was
// right and this comment was stale; ADR-0267's test drives a real UE through both counts.
std::optional<UlNasTransportInfo> decode_ul_nas_transport(const aka_crypto::NasIntKey& knas_int,
                                                          const aka_crypto::NasEncKey& knas_enc,
                                                          std::uint32_t uplink_count,
                                                          const std::vector<std::uint8_t>& nas_pdu);

// Encodes a secured DlNasTransport (TS 24.501 §8.2.9) wrapping opaque N1 SM information
// (payloadContainerType=1) -- AMF's delivery vehicle for the PDU Session Establishment Accept SMF
// builds and sends via Namf_Communication's N1N2MessageTransfer (ADR-0038). AMF does not decode
// n1_sm_container -- same opaque-payload-container discipline as decode_ul_nas_transport's own
// comment, just in the downlink direction. Byte layout confirmed against UERANSIM's real
// DlNasTransport::onBuild (simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.cpp): mandatory
// payloadContainerType (Type-1) + payloadContainer (Type-6 LV-E) + optional pduSessionId
// (Type-3 TV, IEI 0x12 -- same IEI value UlNasTransport uses for the same IE).
//
// downlink_count: this association's second secured downlink message (SecurityModeCommand=0,
// RegistrationAccept=1) -- callers pass 2 in this project's current single-PDU-session scope.
std::vector<std::uint8_t> encode_dl_nas_transport(const aka_crypto::NasIntKey& knas_int,
                                                  const aka_crypto::NasEncKey& knas_enc,
                                                  std::uint32_t downlink_count,
                                                  std::uint8_t pdu_session_id,
                                                  const std::vector<std::uint8_t>& n1_sm_container,
                                                  std::optional<std::uint8_t> mm_cause = {});

// ADR-0486: a secured DlNasTransport (TS 24.501 §8.2.9) carrying an SMS payload container
// (payload container type 2, §9.11.3.40) -- the SMSF's CP-ACK / CP-DATA arriving over
// N1N2MessageTransfer with n1MessageClass SMS. No PDU session ID IE (it applies to N1 SM only).
std::vector<std::uint8_t> encode_dl_nas_transport_sms(const aka_crypto::NasIntKey& knas_int,
                                                      const aka_crypto::NasEncKey& knas_enc,
                                                      std::uint32_t downlink_count,
                                                      const std::vector<std::uint8_t>& sms);

// ADR-0976, TS 24.501 5.4.5.3.2 g): the UE policy container of the PCF, unchanged.
std::vector<std::uint8_t>
encode_dl_nas_transport_ue_policy(const aka_crypto::NasIntKey& knas_int,
                                  const aka_crypto::NasEncKey& knas_enc,
                                  std::uint32_t downlink_count,
                                  const std::vector<std::uint8_t>& container);

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075): ServiceRequest (TS 24.501
// §8.2.20/§5.6.1), the real, dominant CM-IDLE->CM-CONNECTED NAS procedure this project never
// implemented. Real, load-bearing protocol property confirmed against
// simulators/ransim/vendor/UERANSIM/src/ue/nas/mm/... call sites and TS 24.501 §4.4.4.3:
// ServiceRequest is sent "integrity protected" but NEVER ciphered (security header type 0x01),
// specifically so the network can read the plaintext 5G-TMSI IT CARRIES to look up which UE's
// security context to verify the MAC against -- solving the real chicken-and-egg problem of
// "we don't know who this is until we decrypt it, but we can't decrypt it until we know who this
// is." This is why decode is split into two real steps below rather than one function taking a
// pre-known knas_int the way every other decode_* in this file does.

// Step 1: reads the 5G-TMSI directly from the message's own plaintext region (real per the
// non-ciphered property above -- this is not "peeking before decryption succeeds", it's reading
// bytes TS 24.501 itself never encrypts). Returns std::nullopt if the envelope doesn't even match
// ServiceRequest's own shape (wrong EPD/security-header-type/message-type) -- no MAC is checked
// yet, so this alone must never be treated as authenticating the UE.
std::optional<std::uint32_t> peek_service_request_tmsi(const std::vector<std::uint8_t>& nas_pdu);

// A SERVICE REQUEST without security protection: there is nothing to verify.
bool is_plain_service_request(const std::vector<std::uint8_t>& nas_pdu);

struct ServiceRequestInfo {
    // False means the MAC genuinely didn't verify against the security context the caller looked
    // up using peek_service_request_tmsi's own result -- same real, caller-visible-outcome split
    // as SecurityModeCompleteOutcome::mac_valid. A wrong TMSI (no matching persisted context) is
    // the caller's own problem, handled before this function is even called.
    bool mac_valid = false;
    // ADR-0749: the uplink NAS COUNT estimated from the message's sequence number (TS 24.501
    // 4.4.3.1); after a valid MAC the caller stores uplink_count + 1 as its next expected COUNT.
    std::uint32_t uplink_count = 0;
    // TS 24.501 §9.11.3.32, the ngKSI the UE believes is current -- checked by the caller against
    // UeSecurityContext::ngksi (a real mismatch is TS 24.501's own security-context-desync case).
    std::uint8_t ngksi = 0;
    // TS 24.501 §9.11.3.50, real values 0=SIGNALLING/1=DATA/2=MOBILE_TERMINATED_SERVICES/
    // 3=EMERGENCY_SERVICES/4=EMERGENCY_SERVICES_FALLBACK/5=HIGH_PRIORITY_ACCESS/
    // 6=ELEVATED_SIGNALLING (confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's EServiceType, not guessed).
    std::uint8_t service_type = 0;
    // TS 24.501 §9.11.3.57 Uplink data status -- a real bitmap of which PDU session IDs (1-15,
    // bit N-1 for PDU session N) have uplink data pending, the real signal that drives N2 PDU
    // session resource setup as part of this same procedure (TS 23.502 §4.2.3.2). Only present
    // (and only meaningfully non-empty) for serviceType=DATA. std::nullopt if the UE didn't
    // include the optional IE.
    std::optional<std::uint16_t> uplink_data_status;
    // TS 24.501 §9.11.3.44 PDU session status -- same real bitmap shape as uplink_data_status,
    // reporting which PDU sessions the UE itself still considers active (lets AMF/SMF detect and
    // clean up a session the UE already silently dropped). std::nullopt if absent.
    std::optional<std::uint16_t> pdu_session_status;
    // ADR-0755: the two bitmaps above came from the deciphered NAS message container (IEI 0x71,
    // TS 24.501 V19.8.0 4.4.6), where a UE with a security context puts its non-cleartext IEs.
    bool nas_message_container_present = false;
};

// Step 2: called once the caller has looked up a UeSecurityContext for peek_service_request_tmsi's
// own returned TMSI -- verifies the MAC (never deciphers, see this section's own header comment)
// using that context's knas_int and the NEXT expected uplink_count
// (UeSecurityContextStore::next_uplink_count's own return value for this same TMSI).
// ADR-0755: knas_enc deciphers a NAS message container (TS 24.501 V19.8.0 4.4.6, 8.2.16.5); a
// container that does not decipher to a SERVICE REQUEST gives mac_valid=false.
std::optional<ServiceRequestInfo> decode_service_request(const aka_crypto::NasIntKey& knas_int,
                                                         const aka_crypto::NasEncKey& knas_enc,
                                                         std::uint32_t uplink_count,
                                                         const std::vector<std::uint8_t>& nas_pdu);

// Encodes a ServiceAccept (TS 24.501 V19.8.0 8.2.17, network->UE) responding to a real
// ServiceRequest -- integrity-protected AND ciphered (TS 24.501 §4.4.4.3: unlike the request
// itself, the network's response uses full protection since by this point the existing security
// context is already confirmed valid, the same "normal secured message" case RegistrationAccept
// uses). Encoded optional IEs: PDU session status (0x50) and, ADR-0755, PDU session reactivation
// result (0x26); the reactivation result error cause, EAP message and the rest of table
// 8.2.17.1.1 are not, disclosed. pdu_session_status: the sessions this AMF has, when the
// SERVICE REQUEST carried the IE.
// ADR-0755: pdu_session_reactivation_result (9.11.3.42, IEI 0x26) is sent when set -- TS 24.501
// V19.8.0 8.2.17.3 requires it whenever the SERVICE REQUEST carried an Uplink data status.
std::vector<std::uint8_t>
encode_service_accept(const aka_crypto::NasIntKey& knas_int,
                      const aka_crypto::NasEncKey& knas_enc,
                      std::uint32_t downlink_count,
                      std::optional<std::uint16_t> pdu_session_status,
                      std::optional<std::uint16_t> pdu_session_reactivation_result = std::nullopt);

// Encodes a PLAIN (unprotected) ServiceReject (TS 24.501 §8.2.21, network->UE) -- real, disclosed
// scope: only the plain/unprotected case is encoded (used for the real "no matching persisted
// security context for this TMSI" reject case, TS 24.501 §5.6.1's own "if the UE... is not known"
// outcome, where a network doesn't have a security context to protect the reject WITH in the
// first place). A real security-context-mismatch reject (known TMSI, wrong ngKSI/failed MAC)
// would use the SECURED form instead -- not implemented this pass, disclosed rather than silently
// sent unprotected when a real context does exist.
// mm_cause: TS 24.501 §9.11.3.2 5GMM cause -- e.g. 0x03 ILLEGAL_UE, 0x09
// UE_IDENTITY_CANNOT_BE_DERIVED_FROM_NETWORK (confirmed against
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's EMmCause, same real source this
// file's other cause values already cite).
std::vector<std::uint8_t> encode_service_reject_plain(std::uint8_t mm_cause);

// ADR-0393: UE-originating 5GMM Deregistration (TS 23.502 §4.2.2.3, TS 24.501 §8.2.12/§5.5.2.2).
// Byte layout confirmed against simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.cpp's real
// DeRegistrationRequestUeOriginating::onBuild (`b.mandatoryIE1(&ngKSI, &deRegistrationType);
// b.mandatoryIE(&mobileIdentity);`) and ie1.cpp's IEDeRegistrationType::Decode
// (`bits::Bmp4Dec112(val, &switchOff, &reRegistrationRequired, &accessType)` -- switchOff is bit3,
// reRegistrationRequired bit2 (spare in the UE->network direction per that struct's own comment,
// not decoded), accessType bits0-1).
//
// The 5GS Mobile Identity IE (mandatory, Type-6 LV-E) is walked past by its own length -- not
// decoded. A real UE sends its assigned 5G-GUTI here (TS 24.501 §5.5.2.2.1), but this AMF already
// knows which UE this is from the association's own UeAuthState (this is the SAME association
// registration ran on, never a fresh one -- unlike ServiceRequest, which genuinely needs identity
// from the wire to find a security context in the first place). Decoding a specific identity kind
// here would add real parsing work with no caller who needs the result; skipping the TLV via its
// own length field is correct regardless of what identity type it carries.
struct DeregistrationRequestOutcome {
    bool mac_valid = false;
    // ADR-0749: the uplink NAS COUNT estimated from the message's sequence number (TS 24.501
    // 4.4.3.1); after a valid MAC the caller stores uplink_count + 1 as its next expected COUNT.
    std::uint32_t uplink_count = 0;
    // TS 24.501 §5.5.2.2's "switch off" bit -- true means the UE is powering off and TS 24.501
    // requires the network NOT send DEREGISTRATION ACCEPT for it (clause 6.2.2.2.3's own two
    // distinct UE-initiated trigger bullets for the LI record make the same split); false is the
    // ordinary case, where the network's own ACCEPT is what completes the procedure.
    bool switch_off = false;
};

// ADR-0960: as the first message of a connection it is integrity protected and not ciphered (TS
// 24.501 V19.8.0 4.4.6), so the 5G-GUTI in it names the security context to check it with.
struct InitialDeregistration {
    std::uint32_t tmsi = 0;
    std::uint8_t amf_region_id = 0;
    std::uint16_t amf_set_id = 0;
    std::uint8_t amf_pointer = 0;
};
std::optional<InitialDeregistration>
peek_deregistration_request(const std::vector<std::uint8_t>& nas_pdu);

// Takes it ciphered or, as a first message, not ciphered.
std::optional<DeregistrationRequestOutcome>
decode_deregistration_request(const aka_crypto::NasIntKey& knas_int,
                              const aka_crypto::NasEncKey& knas_enc,
                              std::uint32_t uplink_count,
                              const std::vector<std::uint8_t>& nas_pdu);

// Encodes DeregistrationAccept (TS 24.501 §8.2.11/§5.5.2.2.2) -- header and message type only, no
// IEs at all (confirmed against UERANSIM's own DeRegistrationAcceptUeOriginating::onBuild, an
// EMPTY body). Integrity protected AND ciphered (security header type 0x02), the same "ordinary
// secured message" protection every post-SecurityModeComplete downlink in this file uses. Not
// sent at all when the request's own switch_off was true -- see DeregistrationRequestOutcome's
// own comment; the caller is responsible for that branch, this function only builds the bytes.
std::vector<std::uint8_t> encode_deregistration_accept(const aka_crypto::NasIntKey& knas_int,
                                                       const aka_crypto::NasEncKey& knas_enc,
                                                       std::uint32_t downlink_count);

// ADR-0896: DEREGISTRATION REQUEST (UE terminated), TS 24.501 8.2.14: the de-registration type
// (9.11.3.20) in the low half octet, its access type and "re-registration required" bit. The
// optional 5GMM cause is not sent.
std::vector<std::uint8_t> encode_deregistration_request(const aka_crypto::NasIntKey& knas_int,
                                                        const aka_crypto::NasEncKey& knas_enc,
                                                        std::uint32_t downlink_count,
                                                        Access access,
                                                        bool re_registration_required,
                                                        const Nssai& not_authorized = {},
                                                        bool uas_not_allowed = false); // cause #79

// DEREGISTRATION ACCEPT (UE terminated), 8.2.15. The uplink NAS COUNT it came with, or nothing when
// the message is not one or does not verify.
std::optional<std::uint32_t> decode_deregistration_accept(const aka_crypto::NasIntKey& knas_int,
                                                          const aka_crypto::NasEncKey& knas_enc,
                                                          std::uint32_t uplink_count,
                                                          const std::vector<std::uint8_t>& nas_pdu);

// ADR-0907. A plain message, protected for sending with the next downlink COUNT.
std::vector<std::uint8_t> protect_downlink(const aka_crypto::NasIntKey& knas_int,
                                           const aka_crypto::NasEncKey& knas_enc,
                                           std::uint32_t downlink_count,
                                           const std::vector<std::uint8_t>& message);

// Plain NETWORK SLICE-SPECIFIC AUTHENTICATION COMMAND or, with `result`, RESULT (TS 24.501 8.2.31,
// 8.2.33).
std::vector<std::uint8_t> slice_authentication_message(bool result,
                                                       const amf::ngap::SNssaiBytes& slice,
                                                       const std::vector<std::uint8_t>& eap);

// Plain CONFIGURATION UPDATE COMMAND (8.2.19) with new slices; the UE has to acknowledge it.
std::vector<std::uint8_t> configuration_update_command(const Nssai& allowed,
                                                       const Nssai& not_authorized,
                                                       const Nssai& not_available);
// The same with a UE Radio Capability ID (ADR-0909).
std::vector<std::uint8_t> configuration_update_command(const std::string& radio_capability_id);

// UUAA, TS 24.501 5.4.4 and 5.4.5: plain DL NAS TRANSPORT and CONFIGURATION UPDATE COMMAND, which
// the UE has to acknowledge, with the contents of a Service-level-AA container.
std::vector<std::uint8_t> service_level_aa_transport(const std::vector<std::uint8_t>& contents);
std::vector<std::uint8_t> service_level_aa_update(const std::vector<std::uint8_t>& contents);

// UL NAS TRANSPORT with a Service-level-AA container or, without `contents`, CONFIGURATION UPDATE
// COMPLETE. nullopt: another message.
struct ServiceLevelAaUplink {
    std::uint32_t uplink_count = 0;
    std::optional<std::vector<std::uint8_t>> contents;
};
std::optional<ServiceLevelAaUplink>
decode_service_level_aa_uplink(const aka_crypto::NasIntKey& knas_int,
                               const aka_crypto::NasEncKey& knas_enc,
                               std::uint32_t uplink_count,
                               const std::vector<std::uint8_t>& nas_pdu);

// NETWORK SLICE-SPECIFIC AUTHENTICATION COMPLETE (8.2.32) or CONFIGURATION UPDATE COMPLETE
// (8.2.20). nullopt: another message.
struct SliceUplink {
    enum class What { Malformed, Authentication, ConfigurationUpdated };
    What what = What::Malformed;
    std::uint32_t uplink_count = 0;
    amf::ngap::SNssaiBytes slice;
    std::vector<std::uint8_t> eap;
};
std::optional<SliceUplink> decode_slice_uplink(const aka_crypto::NasIntKey& knas_int,
                                               const aka_crypto::NasEncKey& knas_enc,
                                               std::uint32_t uplink_count,
                                               const std::vector<std::uint8_t>& nas_pdu);

} // namespace amf::nas
