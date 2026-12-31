#include "nas_codec.hpp"

#include <algorithm>
#include <array>
#include <cstring>

#include "aka_crypto/hex.hpp"
#include "aka_crypto/nas_security.hpp"
#include "tbcd_core/radio_capability_id.hpp"

namespace amf::nas {

namespace radio_id = tbcd_core::radio_capability_id;

std::uint32_t estimate_uplink_count(std::uint32_t next_expected, std::uint8_t received_sqn) {
    const std::uint32_t estimate = (next_expected & ~std::uint32_t{0xff}) | received_sqn;
    return estimate < next_expected ? estimate + 0x100 : estimate;
}

namespace {

Opened g_opened;

void opened(const std::vector<std::uint8_t>& pdu, const std::vector<std::uint8_t>& plain) {
    if (g_opened) {
        g_opened(pdu, plain);
    }
}

// TS 24.007 §11.2.3.1.1 plain NAS message header (mobility management): Extended Protocol
// Discriminator, Security Header Type, Message Type. Values confirmed against
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp (EExtendedProtocolDiscriminator::
// MOBILITY_MANAGEMENT_MESSAGES, ESecurityHeaderType::NOT_PROTECTED, EMessageType::
// REGISTRATION_REQUEST/AUTHENTICATION_REQUEST) -- not guessed from memory.
constexpr std::uint8_t kEpdMobilityManagement = 0x7E;
constexpr std::uint8_t kSecurityHeaderNotProtected = 0x00;
constexpr std::uint8_t kMessageTypeRegistrationRequest = 0x41;
constexpr std::uint8_t kMessageTypeAuthenticationRequest = 0x56;
constexpr std::uint8_t kMessageTypeAuthenticationResponse = 0x57;
constexpr std::uint8_t kMessageTypeAuthenticationReject = 0x58;
constexpr std::uint8_t kMessageTypeAuthenticationFailure = 0x59;
constexpr std::uint8_t kMessageTypeSecurityModeCommand = 0x5D;
constexpr std::uint8_t kMessageTypeSecurityModeComplete = 0x5E;
constexpr std::uint8_t kMessageTypeRegistrationAccept = 0x42;
// ADR-0278. 0x44, from the same real source every other message type here cites --
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's EMessageType::REGISTRATION_REJECT
// (0b01000100), the file this codec already reads REGISTRATION_ACCEPT = 0x42 from.
constexpr std::uint8_t kMessageTypeRegistrationReject = 0x44;
constexpr std::uint8_t kMessageTypeRegistrationComplete = 0x43;
constexpr std::uint8_t kMessageTypeUlNasTransport = 0x67;
constexpr std::uint8_t kMessageTypeDlNasTransport = 0x68;
// TS 24.501 §9.7 message type values, confirmed against
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's EMessageType (SERVICE_REQUEST=
// 0b01001100, SERVICE_REJECT=0b01001101, SERVICE_ACCEPT=0b01001110) -- not guessed.
constexpr std::uint8_t kMessageTypeServiceRequest = 0x4C;
constexpr std::uint8_t kMessageTypeServiceReject = 0x4D;
constexpr std::uint8_t kMessageTypeServiceAccept = 0x4E;
// ADR-0393. TS 24.501 §9.7 message type values, confirmed against
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's EMessageType
// (DEREGISTRATION_REQUEST_UE_ORIGINATING=0b01000101, DEREGISTRATION_ACCEPT_UE_ORIGINATING=
// 0b01000110) -- not guessed. UE terminated: ADR-0896, TS 24.501 table 9.7.1.
constexpr std::uint8_t kMessageTypeDeregistrationRequestUeOriginating = 0x45;
constexpr std::uint8_t kMessageTypeDeregistrationAcceptUeOriginating = 0x46;
constexpr std::uint8_t kMessageTypeDeregistrationRequestUeTerminated = 0x47;
constexpr std::uint8_t kMessageTypeDeregistrationAcceptUeTerminated = 0x48;
constexpr std::uint8_t kMessageTypeSliceAuthenticationCommand = 0x50; // ADR-0907
constexpr std::uint8_t kMessageTypeSliceAuthenticationComplete = 0x51;
constexpr std::uint8_t kMessageTypeSliceAuthenticationResult = 0x52;
constexpr std::uint8_t kMessageTypeConfigurationUpdateCommand = 0x54;
constexpr std::uint8_t kMessageTypeConfigurationUpdateComplete = 0x55;

// TS 24.501 §9.1.1 security header type values (the byte carried in the outer secured envelope,
// distinct from the inner plaintext message's own header, which always carries
// kSecurityHeaderNotProtected). Confirmed against
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's ESecurityHeaderType.
constexpr std::uint8_t kShtIntegrityProtected = 0x01;
constexpr std::uint8_t kShtIntegrityProtectedAndCiphered = 0x02;
constexpr std::uint8_t kShtIntegrityProtectedWithNewSecurityContext = 0x03;
constexpr std::uint8_t kShtIntegrityProtectedAndCipheredWithNewSecurityContext = 0x04;

// TS 24.501 IEIs, confirmed against UERANSIM's own onBuild registrations (msg.cpp) for
// AuthenticationResponse/AuthenticationFailure, not guessed.
constexpr std::uint8_t kIeiAuthenticationResponseParameter = 0x2D;
constexpr std::uint8_t kIeiEapMessage = 0x78;
constexpr std::uint8_t kIeiAuthenticationFailureParameter = 0x30;
constexpr std::uint8_t kIeiUeSecurityCapability = 0x2E;

// UlNasTransport's optional IEs (TS 24.501 §8.2.10 / msg.cpp's own onBuild order: pduSessionId,
// oldPduSessionId, requestType, sNssai, dnn, additionalInformation).
constexpr std::uint8_t kIeiUlNasPduSessionId = 0x12;
constexpr std::uint8_t kIeiUlNasOldPduSessionId = 0x59;
constexpr std::uint8_t kIeiUlNasSNssai = 0x22;
constexpr std::uint8_t kIeiUlNasDnn = 0x25;
constexpr std::uint8_t kIeiUlNasAdditionalInformation = 0x24;
// requestType is a Type-1 half-octet IE (IENasKeySetIdentifier-style: no length byte, IEI packed
// into the high nibble alongside the value in the low nibble) -- checked via high-nibble match,
// not full-byte equality, unlike the Type-3/4 IEIs above.
constexpr std::uint8_t kIeiNibbleUlNasRequestType = 0x8;

// ServiceRequest's real optional IEs (TS 24.501 §8.2.20 / msg.cpp's own onBuild order:
// uplinkDataStatus, pduSessionStatus, allowedPduSessionStatus, nasMessageContainer) -- confirmed
// against simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.cpp's real
// `ServiceRequest::onBuild`, not guessed. ServiceAccept reuses the same 0x50 pduSessionStatus IEI
// (msg.cpp's own `ServiceAccept::onBuild`) -- the same real IEI value UlNasTransport/UlNasTransport
// never touches, TS 24.501's own IEI namespace is per-message, not global.
constexpr std::uint8_t kIeiServiceUplinkDataStatus = 0x40;
constexpr std::uint8_t kIeiServicePduSessionStatus = 0x50;

// RegistrationAccept's real optional 5G-GUTI IE (TS 24.501 §9.11.3.4, confirmed against
// simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.cpp's own `RegistrationAccept::onBuild`).
constexpr std::uint8_t kIeiRegistrationAcceptGuti = 0x77;
// TS 24.501 §9.11.3.4 Table 9.11.3.4.1's own "Type of identity" field value for 5G-GUTI (010),
// packed into the low 3 bits of a byte whose upper 5 bits are all spare/1 (0xF2 = 1111 0 010,
// confirmed against simulators/ransim/vendor/UERANSIM/src/lib/nas/ie6.cpp's own
// `IE5gsMobileIdentity::Encode`'s GUTI case: `stream.appendOctet(0xf2)`).
constexpr std::uint8_t kGutiIdentityTypeByte = 0xF2;

// This project's own real, disclosed lab PLMN identity -- the SAME fixed MCC=999/MNC=70 already
// used throughout this codebase (e.g. ngap_task.cpp's own kMcc/kMnc for GUAMI), duplicated here
// rather than shared across files, matching this project's existing convention for small,
// NF-local, fixed lab constants (e.g. each NF's own Diameter origin-host constant).
constexpr const char* kGutiMcc = "999";
constexpr const char* kGutiMnc = "70";

// TS 24.501 §9.11.3.5 Payload container type -- Type-1 half-octet, low nibble of its own byte
// (no paired field, so the high nibble is spare/0). Confirmed against
// simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's EPayloadContainerType.
constexpr std::uint8_t kPayloadContainerTypeN1SmInformation = 0x01;
// TS 24.501 §9.11.3.40: "0 0 1 0  SMS" (ADR-0486).
constexpr std::uint8_t kPayloadContainerTypeSms = 0x02;
constexpr std::uint8_t kPayloadContainerTypeUePolicy = 0x05; // table 9.11.3.40.1

constexpr std::uint8_t kDirectionUplink = 0;
constexpr std::uint8_t kDirectionDownlink = 1;

// TS 24.008 §10.5.1.13-style half-octet BCD digit -- '?' marks the 0xF spare/filler nibble
// (odd-length terminator), matching UERANSIM's own DecodeBcdString digit table.
char bcd_digit(std::uint8_t nibble) {
    return (nibble <= 9) ? static_cast<char>('0' + nibble) : '?';
}

// Same real MCC/MNC BCD-packing convention as ngap_task.cpp's own encode_plmn_identity
// (3 octets: mcc2|mcc1, mnc3|mcc3, mnc2|mnc1 -- mnc3=0xF for a real 2-digit MNC, this project's
// own kGutiMnc="70" case), duplicated locally per this file's own "hand-rolled, standalone"
// convention rather than reaching across NF-private files.
void append_plmn(std::vector<std::uint8_t>& out, const char* mcc, const char* mnc) {
    const int mcc1 = mcc[0] - '0';
    const int mcc2 = mcc[1] - '0';
    const int mcc3 = mcc[2] - '0';
    const bool mnc_is_3_digit = std::strlen(mnc) == 3;
    const int mnc1 = mnc[0] - '0';
    const int mnc2 = mnc[1] - '0';
    const int mnc3 = mnc_is_3_digit ? (mnc[2] - '0') : 0xF;
    out.push_back(static_cast<std::uint8_t>((mcc2 << 4) | mcc1));
    out.push_back(static_cast<std::uint8_t>((mnc3 << 4) | mcc3));
    out.push_back(static_cast<std::uint8_t>((mnc2 << 4) | mnc1));
}

// Shared secured-NAS-message envelope logic (TS 24.501 §9.1.1: EPD + SHT + MAC(4) + SeqNo(1) +
// NAS message container), used by every downlink message this AMF sends once a NAS security
// context exists -- SecurityModeCommand (sht=..NewSecurityContext, never ciphered) and
// RegistrationAccept (sht=..AndCiphered, always ciphered) differ only in `sht`/`ciphered`, not in
// how the envelope itself is built.
std::vector<std::uint8_t> encode_secured_downlink(const aka_crypto::NasIntKey& knas_int,
                                                  const aka_crypto::NasEncKey& knas_enc,
                                                  std::uint8_t sht,
                                                  bool ciphered,
                                                  std::uint32_t downlink_count,
                                                  const std::vector<std::uint8_t>& inner_plain) {
    const std::vector<std::uint8_t> wire_inner =
        ciphered ? aka_crypto::nas_cipher(knas_enc,
                                          downlink_count,
                                          knas_enc.nas_connection,
                                          kDirectionDownlink,
                                          inner_plain)
                 : inner_plain;

    // TS 24.501's NAS MAC construction prepends the 1-octet NAS sequence number (COUNT's
    // low-order byte, the same byte transmitted as the envelope's own SeqNo field below) to the
    // transmitted bytes before computing the MAC -- confirmed directly against a real nr-ue build
    // (UERANSIM's nas_enc::ComputeMac: `OctetString::Concat(OctetString::FromOctet(count.sqn),
    // plainMessage)`, applied to the POST-CIPHER bytes). This is NOT something the raw
    // 128-NIA2/EIA2 algorithm itself needs (COUNT is already a separate parameter to EIA2), but a
    // TS 24.501 NAS-security-layer detail -- missed initially (self-consistency tests and a
    // cross-check against the raw EIA2 primitive alone couldn't catch it), found only by
    // instrumenting a real nr-ue build and diffing its internal MAC input against this project's
    // own for the exact same live exchange. See docs/DECISIONS.md ADR-0037.
    std::vector<std::uint8_t> mac_input;
    mac_input.reserve(wire_inner.size() + 1);
    mac_input.push_back(static_cast<std::uint8_t>(downlink_count & 0xff));
    mac_input.insert(mac_input.end(), wire_inner.begin(), wire_inner.end());
    const auto mac = aka_crypto::nas_mac(
        knas_int, downlink_count, knas_int.nas_connection, kDirectionDownlink, mac_input);

    std::vector<std::uint8_t> out;
    out.push_back(kEpdMobilityManagement);
    out.push_back(sht);
    out.push_back(static_cast<std::uint8_t>((mac >> 24) & 0xff));
    out.push_back(static_cast<std::uint8_t>((mac >> 16) & 0xff));
    out.push_back(static_cast<std::uint8_t>((mac >> 8) & 0xff));
    out.push_back(static_cast<std::uint8_t>(mac & 0xff));
    out.push_back(static_cast<std::uint8_t>(downlink_count & 0xff)); // sequence number
    out.insert(out.end(), wire_inner.begin(), wire_inner.end());
    if (ciphered) {
        opened(out, inner_plain);
    }
    return out;
}

// The uplink mirror of encode_secured_downlink -- verifies the MAC (always computed over the
// bytes as transmitted, i.e. still-ciphered when `ciphered`, matching UERANSIM's enc.cpp Decrypt()
// convention, see decode_security_mode_complete's original comment) then deciphers if applicable.
// std::nullopt means the envelope itself doesn't match (wrong EPD, wrong SHT, too short) -- not a
// verification failure, which is instead mac_valid=false on the returned struct (see
// SecurityModeCompleteOutcome-style split, kept consistent for RegistrationComplete below).
struct SecuredUplinkResult {
    bool mac_valid = false;
    std::uint32_t uplink_count = 0;        // the estimated NAS COUNT the MAC was checked with
    std::vector<std::uint8_t> plain_inner; // only meaningful if mac_valid
};

std::optional<SecuredUplinkResult> decode_secured_uplink(const aka_crypto::NasIntKey& knas_int,
                                                         const aka_crypto::NasEncKey& knas_enc,
                                                         std::uint8_t expected_sht,
                                                         bool ciphered,
                                                         std::uint32_t uplink_count,
                                                         const std::vector<std::uint8_t>& p) {
    if (p.size() < 7 || p[0] != kEpdMobilityManagement || p[1] != expected_sht)
        return std::nullopt;

    const std::vector<std::uint8_t> wire_inner(p.begin() + 7, p.end());
    const std::uint32_t received_mac =
        (static_cast<std::uint32_t>(p[2]) << 24) | (static_cast<std::uint32_t>(p[3]) << 16) |
        (static_cast<std::uint32_t>(p[4]) << 8) | static_cast<std::uint32_t>(p[5]);
    // TS 24.501 V19.8.0 4.4.3.3: the MAC covers octets 7 to n (the received sequence number, then
    // the message), checked with the NAS COUNT estimated from that sequence number (4.4.3.1).
    // Until ADR-0749 the AMF used its own counter's low octet instead, so one uplink message it
    // ignored (never counted) failed every later message's check.
    const std::uint8_t received_sqn = p[6];
    const std::uint32_t count = estimate_uplink_count(uplink_count, received_sqn);
    std::vector<std::uint8_t> mac_input;
    mac_input.reserve(wire_inner.size() + 1);
    mac_input.push_back(received_sqn);
    mac_input.insert(mac_input.end(), wire_inner.begin(), wire_inner.end());
    const auto expected_mac =
        aka_crypto::nas_mac(knas_int, count, knas_int.nas_connection, kDirectionUplink, mac_input);

    SecuredUplinkResult result;
    result.uplink_count = count;
    result.mac_valid = (expected_mac == received_mac);
    if (!result.mac_valid)
        return result;

    result.plain_inner =
        ciphered ? aka_crypto::nas_cipher(
                       knas_enc, count, knas_enc.nas_connection, kDirectionUplink, wire_inner)
                 : wire_inner;
    if (ciphered) {
        opened(p, result.plain_inner);
    }
    return result;
}

// ADR-0486 / ADR-0754: walks a plain REGISTRATION REQUEST's optional IEs from `scan` (just past
// the 5GS mobile identity) in the three formats TS 24.501 V19.8.0 table 8.2.6.1.1 uses: Type-1 TV
// (IEI 0x8-..0xC-, one octet), TV 0x52 (Last visited registered TAI, 7 octets), TLV-E (0x7-,
// 2-octet length), everything else TLV. Shared by the SUCI and the 5G-GUTI decoders.
struct RegistrationRequestOptionalIes {
    std::vector<std::uint8_t> ue_security_capability;               // IEI 0x2E
    bool sms_requested = false;                                     // IEI 0x53, octet 3 bit 1
    std::optional<std::uint16_t> uplink_data_status;                // IEI 0x40
    std::optional<std::uint16_t> pdu_session_status;                // IEI 0x50
    std::optional<std::vector<std::uint8_t>> nas_message_container; // IEI 0x71, value part
    std::optional<Nssai> requested_nssai;                           // IEI 0x2F
    bool slice_authentication = false;                              // IEI 0x10, 9.11.3.1
    bool racs = false;                                              // the same
    amf::Pc5Radio pc5;                                              // the same
    bool radio_update_needed = false;                               // IEI 0x53, octet 3 bit 2
    std::string radio_capability_id;                                // IEI 0x67, 9.11.3.68
    bool s1_mode = false;                                           // IEI 0x10, 9.11.3.1
    std::vector<std::uint8_t> s1_ue_network_capability;             // IEI 0x17
    std::vector<std::uint8_t> eps_nas;                              // IEI 0x70
    bool registered_in_eps = false;                                 // IEI 0x2B, 9.11.3.56
    std::vector<std::uint8_t> service_level_aa;                     // IEI 0x72, 9.11.2.10
};

// NSSAI (9.11.3.37): S-NSSAIs coded as in 9.11.2.8 from its length octet on. The length says what
// is there: 1 SST; 2 SST, mapped SST; 4 SST, SD; 5 and 8 also a mapped S-NSSAI, which counts only
// for a roaming UE. nullopt when it is malformed.
std::optional<Nssai> parse_nssai(const std::uint8_t* value, std::size_t len) {
    Nssai out;
    std::size_t off = 0;
    while (off < len) {
        const std::size_t item = value[off++];
        if ((item != 1 && item != 2 && item != 4 && item != 5 && item != 8) || off + item > len) {
            return std::nullopt;
        }
        amf::ngap::SNssaiBytes slice{.sst = value[off], .sd = std::nullopt};
        if (item >= 4) {
            slice.sd = std::array{value[off + 1], value[off + 2], value[off + 3]};
        }
        if (out.size() < kMaxAllowedNssai) {
            out.push_back(slice);
        }
        off += item;
    }
    return out;
}

void push_s_nssai_value(std::vector<std::uint8_t>& out, const amf::ngap::SNssaiBytes& slice) {
    out.push_back(slice.sst);
    if (slice.sd.has_value()) {
        out.insert(out.end(), slice.sd->begin(), slice.sd->end());
    }
}

// An NSSAI information element (9.11.3.37), nothing when it is empty.
void push_nssai(std::vector<std::uint8_t>& out, std::uint8_t iei, const Nssai& nssai) {
    if (nssai.empty()) {
        return;
    }
    out.push_back(iei);
    const auto length_at = out.size();
    out.push_back(0);
    for (const auto& slice : nssai) {
        out.push_back(slice.sd.has_value() ? 4 : 1);
        push_s_nssai_value(out, slice);
    }
    out[length_at] = static_cast<std::uint8_t>(out.size() - length_at - 1);
}

// A Rejected NSSAI information element (9.11.3.46), nothing when it is empty: `nssai` is not
// available in the PLMN, `not_authorized` has failed its slice-specific authentication.
void push_rejected_nssai(std::vector<std::uint8_t>& out,
                         std::uint8_t iei,
                         const Nssai& nssai,
                         const Nssai& not_authorized = {}) {
    constexpr std::uint8_t kNotAvailableInCurrentPlmn = 0b0000, kSliceAuthenticationFailed = 0b0010;
    if (nssai.empty() && not_authorized.empty()) {
        return;
    }
    out.push_back(iei);
    const auto length_at = out.size();
    out.push_back(0);
    std::size_t left = kMaxAllowedNssai; // NOTE 0
    const auto push = [&](const Nssai& slices, std::uint8_t cause) {
        for (const auto& slice : slices) {
            if (left == 0) {
                return;
            }
            --left;
            const std::uint8_t length = slice.sd.has_value() ? 4 : 1;
            out.push_back(static_cast<std::uint8_t>((length << 4) | cause));
            push_s_nssai_value(out, slice);
        }
    };
    push(nssai, kNotAvailableInCurrentPlmn);
    push(not_authorized, kSliceAuthenticationFailed);
    out[length_at] = static_cast<std::uint8_t>(out.size() - length_at - 1);
}

constexpr std::uint8_t kIeiServiceLevelAa = 0x72;

void push_service_level_aa(std::vector<std::uint8_t>& out,
                           std::uint8_t iei,
                           const std::vector<std::uint8_t>& contents) {
    if (contents.empty()) {
        return;
    }
    out.push_back(iei);
    out.push_back(static_cast<std::uint8_t>(contents.size() >> 8));
    out.push_back(static_cast<std::uint8_t>(contents.size()));
    out.insert(out.end(), contents.begin(), contents.end());
}

void push_radio_capability_id(std::vector<std::uint8_t>& out, const std::string& digits) {
    if (!digits.empty()) {
        const auto ie = radio_id::element(digits);
        out.insert(out.end(), ie.begin(), ie.end());
    }
}

RegistrationRequestOptionalIes
walk_registration_request_optional_ies(const std::vector<std::uint8_t>& p, std::size_t scan) {
    constexpr std::uint8_t kIei5gsUpdateType = 0x53;
    constexpr std::uint8_t kIeiLastVisitedTai = 0x52;
    constexpr std::uint8_t kIeiUplinkDataStatus = 0x40;
    constexpr std::uint8_t kIeiPduSessionStatus = 0x50;
    constexpr std::uint8_t kIeiNasMessageContainer = 0x71;
    constexpr std::uint8_t kIeiRequestedNssai = 0x2F;
    constexpr std::uint8_t kIei5gmmCapability = 0x10;
    constexpr std::uint8_t kIeiS1UeNetworkCapability = 0x17;
    constexpr std::uint8_t kIeiUeStatus = 0x2B;
    constexpr std::uint8_t kIeiEpsNasMessageContainer = 0x70;
    RegistrationRequestOptionalIes out;
    while (scan < p.size()) {
        const std::uint8_t iei = p[scan];
        if (iei >= 0x80) { // Type-1: IEI in the high nibble, value in the low nibble
            scan += 1;
            continue;
        }
        if (iei == kIeiLastVisitedTai) {
            scan += 7;
            continue;
        }
        std::size_t len = 0;
        std::size_t header = 0;
        if ((iei & 0xF0) == 0x70) { // TLV-E
            if (scan + 3 > p.size())
                break;
            len = (static_cast<std::size_t>(p[scan + 1]) << 8) | p[scan + 2];
            header = 3;
        } else {
            if (scan + 2 > p.size())
                break;
            len = p[scan + 1];
            header = 2;
        }
        if (scan + header + len > p.size())
            break;
        const auto* value = p.data() + scan + header;
        if (iei == kIeiUeSecurityCapability) {
            out.ue_security_capability.assign(value, value + len);
        } else if (iei == kIei5gsUpdateType && len >= 1) {
            out.sms_requested = (value[0] & 0x01) != 0;
            out.radio_update_needed = (value[0] & 0x02) != 0;
        } else if ((iei == kIeiUplinkDataStatus || iei == kIeiPduSessionStatus) && len >= 2) {
            // PSI(0)-PSI(7) in octet 3, PSI(8)-PSI(15) in octet 4 (9.11.3.57, 9.11.3.44).
            const auto bitmap =
                static_cast<std::uint16_t>((static_cast<std::uint16_t>(value[1]) << 8) | value[0]);
            (iei == kIeiUplinkDataStatus ? out.uplink_data_status : out.pdu_session_status) =
                bitmap;
        } else if (iei == kIeiNasMessageContainer) {
            out.nas_message_container = std::vector<std::uint8_t>(value, value + len);
        } else if (iei == kIeiRequestedNssai) {
            out.requested_nssai = parse_nssai(value, len);
        } else if (iei == kIei5gmmCapability && len >= 1) {
            out.s1_mode = (value[0] & 0x01) != 0;                          // octet 3 bit 1
            out.slice_authentication = len >= 2 && (value[1] & 0x40) != 0; // octet 4 bit 7, NSSAA
            out.racs = len >= 2 && (value[1] & 0x80) != 0;                 // octet 4 bit 8, RACS
            // Octet 4 bits 4 and 5, V2XCEPC5 and V2XCNPC5.
            out.pc5 = {.lte = len >= 2 && (value[1] & 0x08) != 0,
                       .nr = len >= 2 && (value[1] & 0x10) != 0};
        } else if (iei == kIeiS1UeNetworkCapability && len >= 2 && len <= 13) {
            out.s1_ue_network_capability.assign(value, value + len);
        } else if (iei == kIeiEpsNasMessageContainer) {
            out.eps_nas.assign(value, value + len);
        } else if (iei == kIeiUeStatus && len >= 1) {
            out.registered_in_eps = (value[0] & 0x01) != 0;
        } else if (iei == kIeiServiceLevelAa) {
            out.service_level_aa.assign(value, value + len);
        } else if (iei == radio_id::kIei) {
            out.radio_capability_id = radio_id::unpack({value, value + len}).value_or("");
        }
        scan += header + len;
    }
    return out;
}

} // namespace

void on_opened(Opened see) {
    g_opened = std::move(see);
}

static void add_optional_ies(RegistrationRequestInfo& info,
                             const std::vector<std::uint8_t>& p,
                             std::size_t scan) {
    auto ies = walk_registration_request_optional_ies(p, scan);
    info.ue_security_capability = std::move(ies.ue_security_capability);
    info.sms_requested = ies.sms_requested;
    info.slice_authentication = ies.slice_authentication;
    info.racs = ies.racs;
    info.pc5 = ies.pc5;
    info.radio_update_needed = ies.radio_update_needed;
    info.radio_capability_id = ies.radio_capability_id;
    info.message = p;
}

namespace {

bool is_hex(std::string_view text) {
    return !text.empty() && text.size() % 2 == 0 && std::ranges::all_of(text, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
}

// ADR-1017, TS 23.003 V19.8.0 28.7.3: "schid1.hnkey27.ecckey<hex>.cip<hex>.mac<hex>" of profile A
// or B as "1-27-<scheme output>".
std::optional<std::string> concealed_part(std::string_view text) {
    const auto take = [&text](std::string_view label) -> std::optional<std::string_view> {
        if (!text.starts_with(label)) {
            return std::nullopt;
        }
        text.remove_prefix(label.size());
        const auto value = text.substr(0, text.find('.'));
        text.remove_prefix(std::min(value.size() + 1, text.size()));
        return value;
    };
    const auto scheme = take("schid");
    const auto key = scheme ? take("hnkey") : std::nullopt;
    const auto ephemeral = key ? take("ecckey") : std::nullopt;
    const auto cipher = ephemeral ? take("cip") : std::nullopt;
    const auto mac = cipher ? take("mac") : std::nullopt;
    if (!mac || !text.empty() || (*scheme != "1" && *scheme != "2") || key->empty() ||
        key->size() > 3 || std::ranges::any_of(*key, [](char c) { return c < '0' || c > '9'; }) ||
        ephemeral->size() != (*scheme == "1" ? 64U : 66U) || !is_hex(*ephemeral) ||
        !is_hex(*cipher) || mac->size() != 16 || !is_hex(*mac)) {
        return std::nullopt;
    }
    return std::string(*scheme) + "-" + std::string(*key) + "-" + std::string(*ephemeral) +
           std::string(*cipher) + std::string(*mac);
}

} // namespace

// ADR-0908: the SUCI NAI of TS 23.003 V19.8.0 28.7.3 with the null scheme,
// "type1.rid<routing indicator>.schid0.userid<username>@<realm>", as the SBI writes it.
static std::optional<std::string> suci_of_nai(std::string_view nai) {
    constexpr std::string_view kStart = "type1.rid", kNull = ".schid0.userid";
    const auto at = nai.rfind('@');
    if (!nai.starts_with(kStart) || at == std::string_view::npos || at + 1 == nai.size() ||
        nai.size() > 253 || std::ranges::any_of(nai, [](char c) { return c <= ' ' || c > '~'; })) {
        return std::nullopt;
    }
    const auto dot = nai.find('.', kStart.size());
    const auto routing = nai.substr(kStart.size(), dot - kStart.size());
    if (dot == std::string_view::npos || routing.empty() || routing.size() > 4 ||
        std::ranges::any_of(routing, [](char c) { return c < '0' || c > '9'; }) || dot > at) {
        return std::nullopt;
    }
    const auto start = "suci-1-" + std::string(nai.substr(at + 1)) + "-" + std::string(routing);
    if (const auto concealed = concealed_part(nai.substr(dot + 1, at - dot - 1))) {
        return start + "-" + *concealed;
    }
    if (!nai.substr(dot).starts_with(kNull) || dot + kNull.size() > at) {
        return std::nullopt;
    }
    const auto user = nai.substr(dot + kNull.size(), at - dot - kNull.size());
    if (user.contains('@')) {
        return std::nullopt;
    }
    return start + "-0-0-" + std::string(user);
}

std::optional<RegistrationRequestInfo>
decode_registration_request(const std::vector<std::uint8_t>& p) {
    if (p.size() < 4 || p[0] != kEpdMobilityManagement || p[1] != kSecurityHeaderNotProtected ||
        p[2] != kMessageTypeRegistrationRequest) {
        return std::nullopt;
    }

    // byte3: ngKSI (high nibble) | 5GSRegistrationType (low nibble), TS 24.501 §9.11.3.32/§9.11.3.7
    // packed via the "IE1" half-octet convention -- neither value is needed to extract SUPI, so
    // not decoded further this stage.
    std::size_t off = 4;

    // 5GS Mobile Identity (TS 24.501 §9.11.3.4): Type-6 IE, 2-octet big-endian length, then value.
    if (off + 2 > p.size())
        return std::nullopt;
    const std::size_t id_len = (static_cast<std::size_t>(p[off]) << 8) | p[off + 1];
    off += 2;
    if (id_len < 8 || off + id_len > p.size())
        return std::nullopt;

    const std::uint8_t* id = &p[off];
    // byte0: bits0-2 identity type (1=SUCI), bit3 odd/even indicator, bits4-6 SUPI format
    // (0=IMSI, 1=network specific identifier). Everything else (GUTI-based registration, GCI, GLI)
    // is not decoded here.
    if (id[0] == 0x11) { // SUPI format "network specific identifier"
        auto suci = suci_of_nai({reinterpret_cast<const char*>(id) + 1, id_len - 1});
        if (!suci.has_value()) {
            return std::nullopt;
        }
        RegistrationRequestInfo info;
        info.supi = std::move(*suci);
        add_optional_ies(info, p, off + id_len);
        return info;
    }
    if ((id[0] & 0b111) != 0b001 || ((id[0] >> 4) & 0b111) != 0b000) {
        return std::nullopt;
    }

    // PLMN, TS 24.008 §10.5.1.13 half-octet BCD (same convention as
    // ngap_task.cpp's encode_plmn_identity, decode direction).
    const int mcc1 = id[1] & 0xF;
    const int mcc2 = (id[1] >> 4) & 0xF;
    const int mcc3 = id[2] & 0xF;
    const int mnc3_nibble = (id[2] >> 4) & 0xF;
    const int mnc1 = id[3] & 0xF;
    const int mnc2 = (id[3] >> 4) & 0xF;
    const bool long_mnc = mnc3_nibble != 0xF;
    const std::string mcc = {bcd_digit(static_cast<std::uint8_t>(mcc1)),
                             bcd_digit(static_cast<std::uint8_t>(mcc2)),
                             bcd_digit(static_cast<std::uint8_t>(mcc3))};
    const std::string mnc = long_mnc
                                ? std::string{bcd_digit(static_cast<std::uint8_t>(mnc1)),
                                              bcd_digit(static_cast<std::uint8_t>(mnc2)),
                                              bcd_digit(static_cast<std::uint8_t>(mnc3_nibble))}
                                : std::string{bcd_digit(static_cast<std::uint8_t>(mnc1)),
                                              bcd_digit(static_cast<std::uint8_t>(mnc2))};

    // Routing indicator (TS 24.501 table 9.11.3.4.1): two octets for one to four digits, the unused
    // ones at the end are "1111". Nothing here selects by it; it is only checked.
    std::size_t ri_off = 4;
    const std::array<int, 4> routing = {
        id[ri_off] & 0xF, id[ri_off] >> 4, id[ri_off + 1] & 0xF, id[ri_off + 1] >> 4};
    const auto unused = std::find(routing.begin(), routing.end(), 0xF);
    if (unused == routing.begin() ||
        !std::all_of(unused, routing.end(), [](int digit) { return digit == 0xF; }) ||
        !std::all_of(routing.begin(), unused, [](int digit) { return digit <= 9; })) {
        return std::nullopt;
    }
    ri_off += 2;

    // ADR-1017: the SUCI goes to the AUSF as the UE gave it (TS 33.501 6.1.2); only the UDM can say
    // who it is. TS 29.571 SupiOrSuci: "suci-0-<mcc>-<mnc>-<routing indicator>-<scheme>-<key
    // id>-<scheme output>".
    const std::uint8_t protection_scheme_id = id[ri_off] & 0xF;
    std::string suci = "suci-0-" + mcc + "-" + mnc + "-";
    for (auto digit = routing.begin(); digit != unused; ++digit) {
        suci += static_cast<char>('0' + *digit);
    }
    suci += "-" + std::to_string(protection_scheme_id) + "-" + std::to_string(id[ri_off + 1]) + "-";
    ri_off += 2; // protection scheme id octet + home network public key id octet
    if (protection_scheme_id == 1 || protection_scheme_id == 2) {
        // C.3.4: the ephemeral public key, at least one octet of cipher text, the MAC tag.
        const std::size_t least = (protection_scheme_id == 1 ? 32U : 33U) + 1U + 8U;
        if (id_len < ri_off + least) {
            return std::nullopt;
        }
        RegistrationRequestInfo concealed;
        concealed.supi =
            suci + aka_crypto::to_hex(std::vector<std::uint8_t>(id + ri_off, id + id_len));
        add_optional_ies(concealed, p, off + id_len);
        return concealed;
    }
    if (protection_scheme_id != 0) {
        return std::nullopt; // reserved, or a scheme of the operator's own
    }

    // Remaining bytes: BCD-packed MSIN digits, plaintext (protection scheme is null, so the
    // "scheme output" is the MSIN itself, not concealed) -- TS 23.003 §2.2A.2.
    std::string msin;
    for (std::size_t i = ri_off; i < id_len; ++i) {
        const std::uint8_t lo = id[i] & 0xF;
        const std::uint8_t hi = (id[i] >> 4) & 0xF;
        msin += bcd_digit(lo);
        if (hi == 0xF)
            break; // odd-length terminator
        msin += bcd_digit(hi);
    }

    RegistrationRequestInfo info;
    info.supi = suci + msin;

    // Scan the optional IEs that follow the 5GS Mobile Identity for ueSecurityCapability (IEI
    // 0x2E), a generic Type-4 TLV walk (IEI + 1-octet length + value, same shape
    // decode_authentication_outcome already uses). Disclosed limitation: this assumes every
    // optional IE preceding 0x2E in the wire stream is also Type-4-shaped -- true for every real
    // config this project drives (UERANSIM's RegistrationRequest builder,
    // simulators/ransim/vendor/UERANSIM/src/ue/nas/mm/register.cpp, never sets the three Type-1
    // half-octet optional IEs -- nonCurrentNgKsi 0xC, micoIndication 0xB,
    // networkSlicingIndication 0x9 -- that could otherwise appear before it for a fresh
    // INITIAL_REGISTRATION); a Type-1 IE appearing here would desync this walk, not silently
    // misparse past it, since the length byte would then be read from the wrong offset and either
    // the loop bails out (out-of-range) or finds no match -- ue_security_capability stays empty.
    //
    // ADR-0486: the walk now continues past 0x2E to reach the 5GS update type (IEI 0x53), and
    // honours the three IE formats the TS 24.501 §8.2.6.1 table actually uses for a Registration
    // Request's optional IEs, so a UE that sends any of them no longer desyncs it: Type-1 TV
    // (IEI 0x8-/0x9-/0xA-/0xB-/0xC-, one octet), TV 0x52 (Last visited registered TAI, 7 octets),
    // TLV-E (0x70/0x71/0x72/0x74/0x77/0x7B, 2-octet length), everything else TLV.
    add_optional_ies(info, p, off + id_len);

    return info;
}

namespace {

// ADR-0754: the plain REGISTRATION REQUEST's mandatory part when its 5GS mobile identity is a
// 5G-GUTI. Octet 4: ngKSI (bits 5-8) | 5GS registration type (bits 1-4: FOR bit 4, value bits
// 1-3), TS 24.501 V19.8.0 table 8.2.6.1.1 and 9.11.3.7. The 5G-GUTI value (9.11.3.4, figure
// 9.11.3.4.1) is 11 octets: type of identity "010" with the spare bits set (0xF2), MCC/MNC (3),
// AMF Region ID (1), AMF Set ID (10 bits) | AMF Pointer (6 bits) (2), 5G-TMSI (4). Returns the
// offset just past the identity in `offset_after`.
std::optional<GutiRegistrationPeek>
parse_guti_registration_inner(const std::vector<std::uint8_t>& m, std::size_t& offset_after) {
    if (m.size() < 6 || m[0] != kEpdMobilityManagement || m[1] != kSecurityHeaderNotProtected ||
        m[2] != kMessageTypeRegistrationRequest) {
        return std::nullopt;
    }
    GutiRegistrationPeek out;
    out.registration_type = static_cast<std::uint8_t>(m[3] & 0b111);
    out.ngksi = static_cast<std::uint8_t>((m[3] >> 4) & 0x0F);
    const std::size_t id_len = (static_cast<std::size_t>(m[4]) << 8) | m[5];
    constexpr std::size_t kGutiValueLength = 11;
    if (id_len != kGutiValueLength || 6 + id_len > m.size() || (m[6] & 0b111) != 0b010) {
        return std::nullopt;
    }
    const auto* g = m.data() + 6;
    out.plmn = {g[1], g[2], g[3]};
    out.amf_region_id = g[4];
    out.amf_set_id =
        static_cast<std::uint16_t>((static_cast<std::uint16_t>(g[5]) << 2) | (g[6] >> 6));
    out.amf_pointer = static_cast<std::uint8_t>(g[6] & 0b111111);
    out.tmsi = (static_cast<std::uint32_t>(g[7]) << 24) | (static_cast<std::uint32_t>(g[8]) << 16) |
               (static_cast<std::uint32_t>(g[9]) << 8) | static_cast<std::uint32_t>(g[10]);
    offset_after = 6 + id_len;
    return out;
}

} // namespace

std::optional<GutiRegistrationPeek>
peek_guti_registration_request(const std::vector<std::uint8_t>& p) {
    // The outer envelope is security header type 1, integrity protected and not ciphered (TS
    // 24.501 4.4.6 b)), so the cleartext IEs are readable without a key.
    if (p.size() < 7 || p[0] != kEpdMobilityManagement || p[1] != kShtIntegrityProtected)
        return std::nullopt;
    const std::vector<std::uint8_t> plain(p.begin() + 7, p.end());
    std::size_t after = 0;
    return parse_guti_registration_inner(plain, after);
}

std::optional<UnnamedRegistration> peek_unnamed_registration(const std::vector<std::uint8_t>& p) {
    UnnamedRegistration out;
    std::size_t after = 0;
    if (auto plain = parse_guti_registration_inner(p, after)) {
        out.cleartext = *plain;
        out.message = p;
        return out;
    }
    const auto inside = peek_guti_registration_request(p);
    if (!inside.has_value() || inside->registration_type != kRegistrationTypeInitial) {
        return std::nullopt;
    }
    out.cleartext = *inside;
    out.was_protected = true;
    out.message.assign(p.begin() + 7, p.end());
    return out;
}

std::vector<std::uint8_t> encode_identity_request() {
    constexpr std::uint8_t kMessageTypeIdentityRequest = 0x5B;
    constexpr std::uint8_t kIdentityTypeSuci = 0x01; // 9.11.3.3
    return {kEpdMobilityManagement,
            kSecurityHeaderNotProtected,
            kMessageTypeIdentityRequest,
            kIdentityTypeSuci};
}

std::optional<std::vector<std::uint8_t>>
name_registration(const std::vector<std::uint8_t>& unnamed_message,
                  const std::vector<std::uint8_t>& p) {
    constexpr std::uint8_t kMessageTypeIdentityResponse = 0x5C;
    constexpr std::size_t kIdentity = 3; // LV-E, the last IE
    const std::size_t start =
        p.size() > 7 && p[0] == kEpdMobilityManagement && p[1] == kShtIntegrityProtected ? 7 : 0;
    if (p.size() < start + kIdentity + 2 || p[start] != kEpdMobilityManagement ||
        p[start + 1] != kSecurityHeaderNotProtected ||
        p[start + 2] != kMessageTypeIdentityResponse) {
        return std::nullopt;
    }
    const std::size_t length =
        (static_cast<std::size_t>(p[start + kIdentity]) << 8) | p[start + kIdentity + 1];
    std::size_t after = 0;
    if (p.size() < start + kIdentity + 2 + length ||
        !parse_guti_registration_inner(unnamed_message, after).has_value()) {
        return std::nullopt;
    }
    const auto at = [](const std::vector<std::uint8_t>& of, std::size_t offset) {
        return of.begin() + static_cast<std::ptrdiff_t>(offset);
    };
    constexpr std::size_t kBeforeIdentity = 4;
    std::vector<std::uint8_t> out(unnamed_message.begin(), at(unnamed_message, kBeforeIdentity));
    out.insert(out.end(), at(p, start + kIdentity), at(p, start + kIdentity + 2 + length));
    out.insert(out.end(), at(unnamed_message, after), unnamed_message.end());
    return out;
}

std::optional<GutiRegistrationRequestInfo>
decode_guti_registration_request(const aka_crypto::NasIntKey& knas_int,
                                 const aka_crypto::NasEncKey& knas_enc,
                                 std::uint32_t uplink_count,
                                 const std::vector<std::uint8_t>& p) {
    const auto result = decode_secured_uplink(
        knas_int, knas_enc, kShtIntegrityProtected, /*ciphered=*/false, uplink_count, p);
    if (!result.has_value())
        return std::nullopt;
    // Not ciphered, so the transmitted bytes are the plain message whether or not the MAC holds
    // (decode_secured_uplink fills plain_inner only for a valid MAC).
    const std::vector<std::uint8_t> wire_inner(p.begin() + 7, p.end());
    std::size_t after = 0;
    const auto cleartext = parse_guti_registration_inner(wire_inner, after);
    if (!cleartext.has_value())
        return std::nullopt;

    GutiRegistrationRequestInfo out;
    out.mac_valid = result->mac_valid;
    out.uplink_count = result->uplink_count;
    out.cleartext = *cleartext;
    if (!out.mac_valid)
        return out;

    auto ies = walk_registration_request_optional_ies(wire_inner, after);
    if (ies.nas_message_container.has_value()) {
        // TS 24.501 4.4.6: decipher the value part with the NAS COUNT of this message (4.4.3.4)
        // and treat the REGISTRATION REQUEST inside as the message that triggered the procedure.
        out.nas_message_container_present = true;
        const auto inner = aka_crypto::nas_cipher(knas_enc,
                                                  result->uplink_count,
                                                  knas_enc.nas_connection,
                                                  kDirectionUplink,
                                                  *ies.nas_message_container);
        std::size_t inner_after = 0;
        if (!parse_guti_registration_inner(inner, inner_after).has_value()) {
            out.mac_valid = false; // the container does not decipher to a REGISTRATION REQUEST
            return out;
        }
        opened(p, inner);
        ies = walk_registration_request_optional_ies(inner, inner_after);
    }
    out.uplink_data_status = ies.uplink_data_status;
    out.pdu_session_status = ies.pdu_session_status;
    out.ue_security_capability = std::move(ies.ue_security_capability);
    out.requested_nssai = std::move(ies.requested_nssai);
    out.sms_requested = ies.sms_requested;
    out.slice_authentication = ies.slice_authentication;
    out.racs = ies.racs;
    out.pc5 = ies.pc5;
    out.radio_update_needed = ies.radio_update_needed;
    out.radio_capability_id = ies.radio_capability_id;
    out.service_level_aa = std::move(ies.service_level_aa);
    return out;
}

std::optional<FromEpsRequest> read_registration_from_eps(const std::vector<std::uint8_t>& p) {
    if (p.size() < 7 || p[0] != kEpdMobilityManagement ||
        (p[1] != kSecurityHeaderNotProtected && p[1] != kShtIntegrityProtected)) {
        return std::nullopt;
    }
    const auto start = p[1] == kShtIntegrityProtected ? 7 : 0;
    const std::vector<std::uint8_t> plain(p.begin() + start, p.end());
    std::size_t after = 0;
    const auto cleartext = parse_guti_registration_inner(plain, after);
    if (!cleartext.has_value()) {
        return std::nullopt;
    }
    auto ies = walk_registration_request_optional_ies(plain, after);
    if (!ies.registered_in_eps) {
        return std::nullopt;
    }
    return FromEpsRequest{
        *cleartext, std::move(ies.eps_nas), std::move(ies.ue_security_capability)};
}

std::optional<std::uint32_t> verify_eps_request(const aka_crypto::NasIntKey& knas_int,
                                                std::uint32_t next_uplink_count,
                                                std::uint8_t ngksi,
                                                bool attach,
                                                const std::vector<std::uint8_t>& p) {
    // TS 24.301 9.1 to 9.8: security header type 1 and protocol discriminator 7, the MAC, the
    // sequence number; then the plain message, its type and one octet with the eKSI on top.
    constexpr std::uint8_t kIntegrityProtectedEmm = 0x17, kPlainEmm = 0x07;
    constexpr std::uint8_t kAttachRequest = 0x41, kTrackingAreaUpdateRequest = 0x48;
    if (p.size() < 9 || p[0] != kIntegrityProtectedEmm || p[6] != kPlainEmm ||
        p[7] != (attach ? kAttachRequest : kTrackingAreaUpdateRequest) ||
        (p[8] >> 4 & 7) != (ngksi & 7)) {
        return std::nullopt;
    }
    const std::uint32_t received =
        static_cast<std::uint32_t>(p[1]) << 24 | static_cast<std::uint32_t>(p[2]) << 16 |
        static_cast<std::uint32_t>(p[3]) << 8 | static_cast<std::uint32_t>(p[4]);
    const auto count = estimate_uplink_count(next_uplink_count, p[5]);
    const auto expected = aka_crypto::nas_mac(
        knas_int, count, knas_int.nas_connection, kDirectionUplink, {p.begin() + 5, p.end()});
    return expected == received ? std::optional(count) : std::nullopt;
}

std::vector<std::uint8_t> encode_registration_reject_plain(std::uint8_t mm_cause) {
    // Plain 5GS NAS message (TS 24.501 9.1.1, security header type 0) with the one mandatory IE,
    // the 5GMM cause (8.2.8), as encode_service_reject_plain does for SERVICE REJECT.
    return {kEpdMobilityManagement,
            kSecurityHeaderNotProtected,
            kMessageTypeRegistrationReject,
            mm_cause};
}

std::vector<std::uint8_t> encode_authentication_request(const std::array<std::uint8_t, 16>& rand,
                                                        const std::array<std::uint8_t, 16>& autn,
                                                        int ngksi) {
    std::vector<std::uint8_t> out;
    out.push_back(kEpdMobilityManagement);
    out.push_back(kSecurityHeaderNotProtected);
    out.push_back(kMessageTypeAuthenticationRequest);
    out.push_back(static_cast<std::uint8_t>(ngksi & 0xF)); // high nibble spare(0), low nibble ngKSI

    // ABBA (TS 24.501 §9.11.3.10), mandatory, Type-4 IE (1-octet length + value). Default value
    // 0x0000 per TS 33.501 Annex A.7.1 -- this project doesn't negotiate a non-default ABBA.
    out.push_back(0x02);
    out.push_back(0x00);
    out.push_back(0x00);

    // Authentication parameter RAND (TS 24.501 §9.11.3.16), optional TV, IEI 0x21 -- Type-3 IE:
    // fixed 16-octet value, NO length octet (confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/ie3.hpp's IEAuthenticationParameterRand,
    // read-only, after a real nr-ue crashed decoding this project's first attempt, which wrongly
    // gave RAND a length octet like AUTN's genuinely-Type-4 encoding below).
    out.push_back(0x21);
    out.insert(out.end(), rand.begin(), rand.end());

    // Authentication parameter AUTN (TS 24.501 §9.11.3.15), optional TLV, IEI 0x20.
    out.push_back(0x20);
    out.push_back(static_cast<std::uint8_t>(autn.size()));
    out.insert(out.end(), autn.begin(), autn.end());

    return out;
}

namespace {
// EAP message (TS 24.501 9.11.2.2) as an optional IE, TLV-E.
void append_eap(std::vector<std::uint8_t>& out, const std::vector<std::uint8_t>& eap) {
    out.push_back(kIeiEapMessage);
    out.push_back(static_cast<std::uint8_t>(eap.size() >> 8));
    out.push_back(static_cast<std::uint8_t>(eap.size()));
    out.insert(out.end(), eap.begin(), eap.end());
}
} // namespace

std::vector<std::uint8_t> encode_authentication_request(const std::vector<std::uint8_t>& eap,
                                                        int ngksi) {
    std::vector<std::uint8_t> out{kEpdMobilityManagement,
                                  kSecurityHeaderNotProtected,
                                  kMessageTypeAuthenticationRequest,
                                  static_cast<std::uint8_t>(ngksi & 0xF),
                                  0x02, // ABBA 0x0000, as above
                                  0x00,
                                  0x00};
    append_eap(out, eap);
    return out;
}

std::vector<std::uint8_t> encode_authentication_reject(const std::vector<std::uint8_t>& eap) {
    std::vector<std::uint8_t> out{
        kEpdMobilityManagement, kSecurityHeaderNotProtected, kMessageTypeAuthenticationReject};
    if (!eap.empty()) {
        append_eap(out, eap);
    }
    return out;
}

std::optional<AuthenticationOutcome>
decode_authentication_outcome(const std::vector<std::uint8_t>& p) {
    if (p.size() < 3 || p[0] != kEpdMobilityManagement || p[1] != kSecurityHeaderNotProtected) {
        return std::nullopt;
    }

    if (p[2] == kMessageTypeAuthenticationResponse) {
        // AuthenticationResponse (TS 24.501 §8.2.8) has NO mandatory IEs -- just a sequence of
        // optional TLVs (authenticationResponseParameter IEI 0x2D, eapMessage IEI 0x78). Walk
        // them generically (Type-4: IEI + 1-octet length + value), same TLV-skip pattern
        // RegistrationRequest's own optional IEs would need if this project decoded them --
        // stopping as soon as RES* (0x2D) is found.
        std::size_t off = 3;
        while (off < p.size()) {
            if (off + 2 > p.size())
                return std::nullopt;
            const std::uint8_t iei = p[off];
            if (iei == kIeiEapMessage) { // TLV-E, table 8.2.2.1.1
                if (off + 3 > p.size())
                    return std::nullopt;
                const std::size_t size = (static_cast<std::size_t>(p[off + 1]) << 8) | p[off + 2];
                if (size < 4 || size > 1500 || off + 3 + size > p.size())
                    return std::nullopt;
                AuthenticationOutcome out;
                out.success = true;
                const auto start = p.begin() + static_cast<std::ptrdiff_t>(off) + 3;
                out.eap.assign(start, start + static_cast<std::ptrdiff_t>(size));
                return out;
            }
            const std::uint8_t len = p[off + 1];
            if (off + 2 + len > p.size())
                return std::nullopt;
            if (iei == kIeiAuthenticationResponseParameter) {
                if (len != 16)
                    return std::nullopt; // RES* is always 16 octets for 5G-AKA
                AuthenticationOutcome out;
                out.success = true;
                const auto* value = p.data() + off + 2;
                std::copy(value, value + len, out.res_star.begin());
                return out;
            }
            off += 2 + len; // skip an IE we don't need
        }
        return std::nullopt;
    }

    if (p[2] == kMessageTypeAuthenticationFailure) {
        // AuthenticationFailure (TS 24.501 §8.2.7): mandatory 5GMM cause (Type-3, 1 octet, no
        // IEI/length), then an optional authenticationFailureParameter (AUTS, IEI 0x30).
        if (p.size() < 4)
            return std::nullopt;
        AuthenticationOutcome out;
        out.success = false;
        out.mm_cause = p[3];
        std::size_t off = 4;
        if (off < p.size()) {
            if (off + 2 > p.size())
                return std::nullopt;
            const std::uint8_t iei = p[off];
            const std::uint8_t len = p[off + 1];
            if (off + 2 + len > p.size())
                return std::nullopt;
            if (iei == kIeiAuthenticationFailureParameter) {
                if (len != 14)
                    return std::nullopt; // AUTS is always 14 octets (SQN xor AK || MAC-S)
                std::array<std::uint8_t, 14> auts{};
                const auto* value = p.data() + off + 2;
                std::copy(value, value + len, auts.begin());
                out.auts = auts;
            }
        }
        return out;
    }

    return std::nullopt;
}

// 5GS mobile identity of type IMEISV (TS 24.501 9.11.3.4, figure 9.11.3.4.2): the first digit is in
// the high half of the first octet, the last octet ends with the filler 1111.
static std::optional<std::string> imeisv_pei(const std::uint8_t* value, std::size_t length) {
    constexpr std::uint8_t kTypeImeisvEvenDigits = 0x05;
    if (length != 9 || (value[0] & 0x0F) != kTypeImeisvEvenDigits || (value[8] >> 4) != 0x0F) {
        return std::nullopt;
    }
    std::string pei = "imeisv-";
    for (std::size_t half = 1; half <= 16; ++half) {
        const auto digit = half % 2 == 1 ? value[half / 2] >> 4 : value[half / 2] & 0x0F;
        if (digit > 9) {
            return std::nullopt;
        }
        pei.push_back(static_cast<char>('0' + digit));
    }
    return pei;
}

std::vector<std::uint8_t>
encode_security_mode_command(const aka_crypto::NasIntKey& knas_int,
                             const aka_crypto::NasEncKey& knas_enc,
                             const std::vector<std::uint8_t>& ue_security_capability,
                             std::uint32_t downlink_count,
                             bool request_imeisv,
                             const std::vector<std::uint8_t>& eap_success,
                             const SecurityModeExtras& extras) {
    // Inner plaintext message (TS 24.501 §8.2.25): own header (EPD + SHT=NOT_PROTECTED) then
    // mandatory selectedNasSecurityAlgorithms (Type-3, 1 octet: ciphering high nibble | integrity
    // low nibble, confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/ie3.cpp's IENasSecurityAlgorithms::Encode),
    // mandatoryIE1 ngKSI (1 octet, spare high nibble | TSC+KSI low nibble), mandatory Type-4
    // replayedUeSecurityCapabilities (length + the bytes RegistrationRequestInfo captured
    // verbatim, no IEI -- mandatory-position Type-4 IEs never carry one).
    std::vector<std::uint8_t> inner;
    inner.push_back(kEpdMobilityManagement);
    inner.push_back(kSecurityHeaderNotProtected);
    inner.push_back(kMessageTypeSecurityModeCommand);
    inner.push_back(static_cast<std::uint8_t>((knas_enc.algorithm << 4) | knas_int.algorithm));
    inner.push_back(extras.ngksi & 0x0F);
    inner.push_back(static_cast<std::uint8_t>(ue_security_capability.size()));
    inner.insert(inner.end(), ue_security_capability.begin(), ue_security_capability.end());

    if (request_imeisv) {
        inner.push_back(0xE1); // IMEISV request (TV, half octet): IMEISV requested
    }
    if (extras.eps_algorithms.has_value()) {
        inner.insert(inner.end(), {0x57, *extras.eps_algorithms});
    }
    if (extras.whole_request) {
        inner.insert(inner.end(), {0x36, 0x01, 0x02}); // RINMR, 9.11.3.12
    }
    if (!eap_success.empty()) {
        append_eap(inner, eap_success);
        inner.insert(inner.end(), {0x38, 0x02, 0x00, 0x00}); // ABBA 0x0000 (9.11.3.10)
    }
    if (const auto& s1 = extras.s1_ue_network_capability;
        extras.eps_algorithms.has_value() && s1.size() >= 2) {
        // TS 24.301 9.9.3.36 from 9.9.3.34: EEA and EIA, and UEA and UIA when the UE has any.
        const std::uint8_t uea = s1.size() >= 4 ? s1[2] : 0;
        const std::uint8_t uia = s1.size() >= 4 ? s1[3] & 0x7F : 0;
        const bool iu_mode = uea != 0 || uia != 0;
        inner.insert(inner.end(), {0x19, static_cast<std::uint8_t>(iu_mode ? 4 : 2), s1[0], s1[1]});
        if (iu_mode) {
            inner.insert(inner.end(), {uea, uia});
        }
    }

    // SecurityModeCommand is integrity-protected only, never ciphered (see this function's own
    // declaration comment).
    return encode_secured_downlink(knas_int,
                                   knas_enc,
                                   kShtIntegrityProtectedWithNewSecurityContext,
                                   /*ciphered=*/false,
                                   downlink_count,
                                   inner);
}

namespace {

// False when `request` is no REGISTRATION REQUEST.
bool read_whole_request(const std::vector<std::uint8_t>& request,
                        SecurityModeCompleteOutcome& out) {
    if (request.size() < 6 || request[0] != kEpdMobilityManagement ||
        request[2] != kMessageTypeRegistrationRequest) {
        return false;
    }
    const std::size_t identity = (static_cast<std::size_t>(request[4]) << 8) | request[5];
    const auto ies = walk_registration_request_optional_ies(request, 6 + identity);
    out.requested_nssai = ies.requested_nssai;
    if (ies.s1_mode) {
        out.s1_ue_network_capability = ies.s1_ue_network_capability;
    }
    out.sms_requested = ies.sms_requested;
    out.slice_authentication = ies.slice_authentication;
    out.racs = ies.racs;
    out.pc5 = ies.pc5;
    out.radio_update_needed = ies.radio_update_needed;
    out.radio_capability_id = ies.radio_capability_id;
    out.service_level_aa = ies.service_level_aa;
    out.request = request;
    return true;
}

} // namespace

std::optional<SecurityModeCompleteOutcome>
read_whole_registration_request(const std::vector<std::uint8_t>& request) {
    SecurityModeCompleteOutcome out;
    out.mac_valid = true;
    if (!read_whole_request(request, out)) {
        return std::nullopt;
    }
    return out;
}

std::optional<SecurityModeCompleteOutcome>
decode_security_mode_complete(const aka_crypto::NasIntKey& knas_int,
                              const aka_crypto::NasEncKey& knas_enc,
                              std::uint32_t uplink_count,
                              const std::vector<std::uint8_t>& p) {
    const auto result =
        decode_secured_uplink(knas_int,
                              knas_enc,
                              kShtIntegrityProtectedAndCipheredWithNewSecurityContext,
                              /*ciphered=*/true,
                              uplink_count,
                              p);
    if (!result.has_value())
        return std::nullopt;

    SecurityModeCompleteOutcome out;
    out.mac_valid = result->mac_valid;
    out.uplink_count = result->uplink_count;
    if (!out.mac_valid)
        return out;

    // A valid MAC on a message that doesn't decipher to a SecurityModeComplete header is not
    // realistically reachable (that would need an AES-128-CMAC collision against a
    // different plaintext), but checked anyway rather than assumed -- costs nothing here.
    const auto& plain_inner = result->plain_inner;
    if (plain_inner.size() < 3 || plain_inner[0] != kEpdMobilityManagement ||
        plain_inner[2] != kMessageTypeSecurityModeComplete) {
        out.mac_valid = false;
        return out;
    }
    // Table 8.2.26.1.1: every optional IE of this message is a TLV-E. The container's value is
    // not ciphered on its own: the message around it already is (4.4.6).
    for (std::size_t off = 3; off + 3 <= plain_inner.size();) {
        const std::size_t len =
            (static_cast<std::size_t>(plain_inner[off + 1]) << 8) | plain_inner[off + 2];
        if (off + 3 + len > plain_inner.size()) {
            break;
        }
        if (plain_inner[off] == 0x71 /* NAS message container */) {
            const auto begin = plain_inner.begin() + static_cast<std::ptrdiff_t>(off + 3);
            const std::vector<std::uint8_t> request(begin,
                                                    begin + static_cast<std::ptrdiff_t>(len));
            read_whole_request(request, out);
        }
        if (plain_inner[off] == 0x77 /* IMEISV */) {
            out.pei = imeisv_pei(plain_inner.data() + off + 3, len);
        }
        off += 3 + len;
    }
    return out;
}

std::vector<std::uint8_t> encode_registration_accept(const aka_crypto::NasIntKey& knas_int,
                                                     const aka_crypto::NasEncKey& knas_enc,
                                                     std::uint32_t downlink_count,
                                                     std::uint32_t tmsi,
                                                     std::uint8_t amf_region_id,
                                                     std::uint16_t amf_set_id,
                                                     std::uint8_t amf_pointer,
                                                     bool sms_allowed,
                                                     const RegistrationAcceptExtras& extras) {
    // Inner plaintext message (TS 24.501 §8.2.7): own header, then the ONLY mandatory IE,
    // registrationResult (Type-4, 1 octet: smsOverNasAllowed bit3 | registrationResult bits0-2,
    // confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/ie4.cpp's IE5gsRegistrationResult::Encode).
    // The access of this NAS connection: 9.11.3.6 has the same numbers, 001 and 010. SMS allowed
    // (octet 3 bit 4, TS 24.501 §9.11.3.6) is set only when the SMSF confirmed activation
    // (ADR-0486, §5.5.1.2.4: "after the SMSF has confirmed that the activation of the SMS service
    // was successful").
    const std::uint8_t sms_allowed_bit = sms_allowed ? 1 : 0;
    std::vector<std::uint8_t> inner;
    inner.push_back(kEpdMobilityManagement);
    inner.push_back(kSecurityHeaderNotProtected);
    inner.push_back(kMessageTypeRegistrationAccept);
    inner.push_back(0x01); // registrationResult IE length
    // "NSSAA to be performed" (octet 3 bit 5): no slice is allowed before its own authentication.
    const std::uint8_t slices_wait = !extras.pending_nssai.empty() && extras.allowed_nssai.empty();
    inner.push_back(static_cast<std::uint8_t>((slices_wait << 4) | (sms_allowed_bit << 3) |
                                              knas_int.nas_connection));

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075): real optional 5G-GUTI IE
    // -- see this function's own header comment for why this was a real, load-bearing
    // prerequisite for ServiceRequest, not an independent addition. Type-6 IE: IEI, 2-octet
    // big-endian length, then value (same TLV shape decode_registration_request's own SUCI
    // parsing already uses, just in the encode direction). Value layout confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/ie6.cpp's real
    // `IE5gsMobileIdentity::Encode`'s GUTI case: identity-type byte, PLMN (3 octets), AMF Region
    // ID (1 octet), AMF Set ID (10 bits) + AMF Pointer (6 bits) packed into 2 octets, then the
    // 5G-TMSI (4 octets).
    std::vector<std::uint8_t> guti_value;
    guti_value.push_back(kGutiIdentityTypeByte);
    append_plmn(guti_value, kGutiMcc, kGutiMnc);
    guti_value.push_back(amf_region_id);
    guti_value.push_back(static_cast<std::uint8_t>((amf_set_id >> 2) & 0xFF));
    guti_value.push_back(
        static_cast<std::uint8_t>(((amf_set_id & 0b11) << 6) | (amf_pointer & 0b111111)));
    guti_value.push_back(static_cast<std::uint8_t>((tmsi >> 24) & 0xFF));
    guti_value.push_back(static_cast<std::uint8_t>((tmsi >> 16) & 0xFF));
    guti_value.push_back(static_cast<std::uint8_t>((tmsi >> 8) & 0xFF));
    guti_value.push_back(static_cast<std::uint8_t>(tmsi & 0xFF));

    inner.push_back(kIeiRegistrationAcceptGuti);
    inner.push_back(static_cast<std::uint8_t>((guti_value.size() >> 8) & 0xFF));
    inner.push_back(static_cast<std::uint8_t>(guti_value.size() & 0xFF));
    inner.insert(inner.end(), guti_value.begin(), guti_value.end());

    // ADR-0754: TS 24.501 V19.8.0 table 8.2.7.1.1 order -- TAI list (0x54), 5GS network
    // feature support (0x21, ADR-0818), then PDU session status (0x50), then PDU session
    // reactivation result (0x26).
    if (extras.tai.has_value()) {
        // 9.11.3.9: one partial list, octet 1 = spare 0 | type of list "00" (non-consecutive TACs
        // of one PLMN) | number of elements 0 0 0 0 0 (one element); then MCC/MNC, then the TAC.
        constexpr std::uint8_t kIeiTaiList = 0x54;
        inner.push_back(kIeiTaiList);
        inner.push_back(7);
        inner.push_back(0x00);
        inner.insert(inner.end(), extras.tai->plmn.begin(), extras.tai->plmn.end());
        inner.insert(inner.end(), extras.tai->tac.begin(), extras.tai->tac.end());
    }
    push_nssai(inner, 0x15, extras.allowed_nssai);
    push_rejected_nssai(inner, 0x11, extras.rejected_nssai, extras.not_authorized_nssai);
    push_nssai(inner, 0x31, extras.configured_nssai);
    if (extras.ims_vops_3gpp) {
        // 9.11.3.5 octet 3: IMS-VoPS-3GPP is bit 1; every other feature bit stays 0 (not
        // supported).
        constexpr std::uint8_t kIeiNetworkFeatureSupport = 0x21;
        constexpr std::uint8_t kImsVops3gpp = 0x01;
        inner.push_back(kIeiNetworkFeatureSupport);
        inner.push_back(1);
        inner.push_back(kImsVops3gpp);
    }
    const auto push_psi_bitmap = [&inner](std::uint8_t iei, std::uint16_t bitmap) {
        // PSI(0)-PSI(7) in octet 3 (PSI(0) spare, zero), PSI(8)-PSI(15) in octet 4.
        inner.push_back(iei);
        inner.push_back(2);
        inner.push_back(static_cast<std::uint8_t>(bitmap & 0xFE));
        inner.push_back(static_cast<std::uint8_t>((bitmap >> 8) & 0xFF));
    };
    if (extras.pdu_session_status.has_value())
        push_psi_bitmap(kIeiServicePduSessionStatus, *extras.pdu_session_status);
    if (extras.pdu_session_reactivation_result.has_value()) {
        constexpr std::uint8_t kIeiPduSessionReactivationResult = 0x26;
        push_psi_bitmap(kIeiPduSessionReactivationResult, *extras.pdu_session_reactivation_result);
    }
    if (extras.t3512.has_value()) {
        constexpr std::uint8_t kIeiT3512 = 0x5E;
        inner.push_back(kIeiT3512);
        inner.push_back(1);
        inner.push_back(*extras.t3512);
    }
    push_nssai(inner, 0x39, extras.pending_nssai);
    push_radio_capability_id(inner, extras.radio_capability_id);
    if (extras.delete_radio_capability_ids) {
        inner.push_back(0xE1); // 9.11.3.69, "Network-assigned UE radio capability IDs deletion ..."
    }
    push_service_level_aa(inner, 0x7B, extras.service_level_aa);

    return encode_secured_downlink(knas_int,
                                   knas_enc,
                                   kShtIntegrityProtectedAndCiphered,
                                   /*ciphered=*/true,
                                   downlink_count,
                                   inner);
}

std::vector<std::uint8_t> encode_registration_reject(const aka_crypto::NasIntKey& knas_int,
                                                     const aka_crypto::NasEncKey& knas_enc,
                                                     std::uint32_t downlink_count,
                                                     std::uint8_t mm_cause,
                                                     const Nssai& rejected_nssai) {
    // Inner plaintext message (TS 24.501 §8.2.8): own header, then the ONE mandatory IE --
    // 5GMM cause, a Type-3 single octet with no length prefix, exactly as
    // encode_service_reject_plain already encodes it for ServiceReject. T3346/T3502 are optional
    // and not sent.
    std::vector<std::uint8_t> inner;
    inner.push_back(kEpdMobilityManagement);
    inner.push_back(kSecurityHeaderNotProtected);
    inner.push_back(kMessageTypeRegistrationReject);
    inner.push_back(mm_cause);
    push_rejected_nssai(inner, 0x69, rejected_nssai);

    // SECURED, unlike encode_service_reject_plain. The difference is real, not stylistic: this
    // reject is only ever sent after SecurityModeComplete has succeeded, so a NAS security context
    // exists and TS 24.501 §4.4.4.2 has the message protected with it. The plain form exists for
    // the case where there is no context to protect WITH (see encode_service_reject_plain's own
    // comment); using it here would throw away protection the network already has.
    return encode_secured_downlink(knas_int,
                                   knas_enc,
                                   kShtIntegrityProtectedAndCiphered,
                                   /*ciphered=*/true,
                                   downlink_count,
                                   inner);
}

std::optional<RegistrationCompleteOutcome>
decode_registration_complete(const aka_crypto::NasIntKey& knas_int,
                             const aka_crypto::NasEncKey& knas_enc,
                             std::uint32_t uplink_count,
                             const std::vector<std::uint8_t>& p) {
    const auto result = decode_secured_uplink(knas_int,
                                              knas_enc,
                                              kShtIntegrityProtectedAndCiphered,
                                              /*ciphered=*/true,
                                              uplink_count,
                                              p);
    if (!result.has_value())
        return std::nullopt;

    RegistrationCompleteOutcome out;
    out.mac_valid = result->mac_valid;
    out.uplink_count = result->uplink_count;
    if (!out.mac_valid)
        return out;

    // RegistrationComplete (TS 24.501 §8.2.5) has no mandatory IEs -- just header + message type,
    // matching simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.cpp's own onBuild (only one
    // optional IE, sorTransparentContainer, which this project's UE config never triggers).
    const auto& plain_inner = result->plain_inner;
    if (plain_inner.size() < 3 || plain_inner[0] != kEpdMobilityManagement ||
        plain_inner[2] != kMessageTypeRegistrationComplete) {
        out.mac_valid = false;
    }
    return out;
}

std::optional<UlNasTransportInfo> decode_ul_nas_transport(const aka_crypto::NasIntKey& knas_int,
                                                          const aka_crypto::NasEncKey& knas_enc,
                                                          std::uint32_t uplink_count,
                                                          const std::vector<std::uint8_t>& p) {
    const auto result = decode_secured_uplink(knas_int,
                                              knas_enc,
                                              kShtIntegrityProtectedAndCiphered,
                                              /*ciphered=*/true,
                                              uplink_count,
                                              p);
    if (!result.has_value())
        return std::nullopt;

    UlNasTransportInfo out;
    out.mac_valid = result->mac_valid;
    out.uplink_count = result->uplink_count;
    if (!out.mac_valid)
        return out;

    const auto& inner = result->plain_inner;
    // header(3) + payloadContainerType(1) + payloadContainer length(2) = 6 bytes minimum, even for
    // a zero-length payload container.
    if (inner.size() < 6 || inner[0] != kEpdMobilityManagement ||
        inner[2] != kMessageTypeUlNasTransport) {
        out.mac_valid = false; // not a message this function decodes
        return out;
    }
    out.payload_container_type = inner[3] & 0x0F;
    if (out.payload_container_type != kPayloadContainerTypeN1SmInformation &&
        out.payload_container_type != kPayloadContainerTypeSms &&
        out.payload_container_type != kPayloadContainerTypeUePolicy) {
        out.mac_valid = false; // LPP etc. -- out of scope
        return out;
    }

    std::size_t off = 4;
    const std::size_t container_len = (static_cast<std::size_t>(inner[off]) << 8) | inner[off + 1];
    off += 2;
    if (off + container_len > inner.size()) {
        out.mac_valid = false;
        return out;
    }
    // The payload container itself is opaque -- see this function's own declaration comment for
    // why it's intentionally not decoded further -- but is captured verbatim (ADR-0038) so the
    // caller can forward it to SMF unmodified.
    out.payload_container.assign(inner.begin() + static_cast<std::ptrdiff_t>(off),
                                 inner.begin() + static_cast<std::ptrdiff_t>(off + container_len));
    off += container_len;

    // Walk the optional IEs that follow for pduSessionId/sNssai/dnn, skipping the others (Type-3
    // TV for oldPduSessionId, Type-1 half-octet for requestType, Type-4 TLV for
    // additionalInformation) to stay in sync rather than stopping early -- UERANSIM's real UE
    // sends pduSessionId, requestType, sNssai, and dnn all in one message for PDU Session
    // Establishment (simulators/ransim/vendor/UERANSIM/src/ue/nas/sm/transport.cpp), so requestType
    // sitting between pduSessionId and sNssai/dnn must be skippable, not treated as "unknown,
    // stop."
    while (off < inner.size()) {
        const std::uint8_t tag = inner[off];
        if (tag == kIeiUlNasPduSessionId) {
            if (off + 2 > inner.size())
                break;
            out.pdu_session_id = inner[off + 1];
            off += 2;
        } else if (tag == kIeiUlNasOldPduSessionId) {
            if (off + 2 > inner.size())
                break;
            off += 2;
        } else if (tag == kIeiUlNasSNssai) {
            if (off + 2 > inner.size())
                break;
            const std::uint8_t len = inner[off + 1];
            if (off + 2 + len > inner.size())
                break;
            if (len >= 1)
                out.snssai_sst = inner[off + 2];
            if (len >= 4) {
                std::array<std::uint8_t, 3> sd{};
                sd[0] = inner[off + 3];
                sd[1] = inner[off + 4];
                sd[2] = inner[off + 5];
                out.snssai_sd = sd;
            }
            off += 2 + len;
        } else if (tag == kIeiUlNasDnn) {
            if (off + 2 > inner.size())
                break;
            const std::uint8_t len = inner[off + 1];
            if (off + 2 + len > inner.size())
                break;
            // TS 23.003 §9.1 label encoding: [1-octet label length][ascii label]..., concatenated
            // with no separators -- reconstruct the dotted string by joining labels with '.'.
            std::string dnn;
            std::size_t label_off = off + 2;
            const std::size_t label_end = off + 2 + len;
            while (label_off < label_end) {
                const std::uint8_t label_len = inner[label_off];
                if (label_off + 1 + label_len > label_end)
                    break;
                if (!dnn.empty())
                    dnn += '.';
                dnn.append(reinterpret_cast<const char*>(&inner[label_off + 1]), label_len);
                label_off += 1 + label_len;
            }
            out.dnn = dnn;
            off += 2 + len;
        } else if (tag == kIeiUlNasAdditionalInformation) {
            if (off + 2 > inner.size())
                break;
            const std::uint8_t len = inner[off + 1];
            if (off + 2 + len > inner.size())
                break;
            off += 2 + len;
        } else if ((tag >> 4) == kIeiNibbleUlNasRequestType) {
            out.request_type = static_cast<std::uint8_t>(tag & 0x07);
            off += 1;
        } else {
            break; // unknown optional IE -- stop rather than misparse, disclosed limitation
        }
    }

    return out;
}

std::vector<std::uint8_t> encode_dl_nas_transport(const aka_crypto::NasIntKey& knas_int,
                                                  const aka_crypto::NasEncKey& knas_enc,
                                                  std::uint32_t downlink_count,
                                                  std::uint8_t pdu_session_id,
                                                  const std::vector<std::uint8_t>& n1_sm_container,
                                                  std::optional<std::uint8_t> mm_cause) {
    // Inner plaintext message (TS 24.501 §8.2.9): own header, then mandatory
    // payloadContainerType (Type-1, low nibble of its own byte) + payloadContainer (Type-6 LV-E),
    // then optional pduSessionId (Type-3 TV, IEI 0x12 -- confirmed against
    // DlNasTransport::onBuild's `b.optionalIE(0x12, &pduSessionId)`, same IEI value UlNasTransport
    // uses).
    std::vector<std::uint8_t> inner;
    inner.push_back(kEpdMobilityManagement);
    inner.push_back(kSecurityHeaderNotProtected);
    inner.push_back(kMessageTypeDlNasTransport);
    inner.push_back(kPayloadContainerTypeN1SmInformation);
    const auto container_len = static_cast<std::uint16_t>(n1_sm_container.size());
    inner.push_back(static_cast<std::uint8_t>(container_len >> 8));
    inner.push_back(static_cast<std::uint8_t>(container_len & 0xFF));
    inner.insert(inner.end(), n1_sm_container.begin(), n1_sm_container.end());
    inner.push_back(kIeiUlNasPduSessionId);
    inner.push_back(pdu_session_id);
    if (mm_cause.has_value()) {
        inner.push_back(0x58); // 5GMM cause, TV (TS 24.501 table 8.2.11.1.1)
        inner.push_back(*mm_cause);
    }

    return encode_secured_downlink(knas_int,
                                   knas_enc,
                                   kShtIntegrityProtectedAndCiphered,
                                   /*ciphered=*/true,
                                   downlink_count,
                                   inner);
}

namespace {

// DL NAS TRANSPORT (TS 24.501 8.2.11) with a payload container alone.
std::vector<std::uint8_t> dl_nas_transport_of(std::uint8_t type,
                                              const aka_crypto::NasIntKey& knas_int,
                                              const aka_crypto::NasEncKey& knas_enc,
                                              std::uint32_t downlink_count,
                                              const std::vector<std::uint8_t>& container) {
    std::vector<std::uint8_t> inner;
    inner.push_back(kEpdMobilityManagement);
    inner.push_back(kSecurityHeaderNotProtected);
    inner.push_back(kMessageTypeDlNasTransport);
    inner.push_back(type);
    const auto container_len = static_cast<std::uint16_t>(container.size());
    inner.push_back(static_cast<std::uint8_t>(container_len >> 8));
    inner.push_back(static_cast<std::uint8_t>(container_len & 0xFF));
    inner.insert(inner.end(), container.begin(), container.end());
    return encode_secured_downlink(knas_int,
                                   knas_enc,
                                   kShtIntegrityProtectedAndCiphered,
                                   /*ciphered=*/true,
                                   downlink_count,
                                   inner);
}

} // namespace

std::vector<std::uint8_t> encode_dl_nas_transport_sms(const aka_crypto::NasIntKey& knas_int,
                                                      const aka_crypto::NasEncKey& knas_enc,
                                                      std::uint32_t downlink_count,
                                                      const std::vector<std::uint8_t>& sms) {
    return dl_nas_transport_of(kPayloadContainerTypeSms, knas_int, knas_enc, downlink_count, sms);
}

std::vector<std::uint8_t>
encode_dl_nas_transport_ue_policy(const aka_crypto::NasIntKey& knas_int,
                                  const aka_crypto::NasEncKey& knas_enc,
                                  std::uint32_t downlink_count,
                                  const std::vector<std::uint8_t>& container) {
    return dl_nas_transport_of(
        kPayloadContainerTypeUePolicy, knas_int, knas_enc, downlink_count, container);
}

namespace {

// Shared by peek_service_request_tmsi and decode_service_request -- both need to walk the SAME
// real plaintext structure (inner header + byte3 serviceType/ngKSI + Type-6 TMSI IE), just at
// different points (before vs. after MAC verification is even possible). Returns std::nullopt if
// the bytes don't even match ServiceRequest's own inner shape.
struct ParsedServiceRequestInner {
    std::uint8_t ngksi = 0;
    std::uint8_t service_type = 0;
    std::uint32_t tmsi = 0;
    std::size_t offset_after_tmsi = 0;
};

std::optional<ParsedServiceRequestInner>
parse_service_request_inner(const std::vector<std::uint8_t>& plain_inner) {
    if (plain_inner.size() < 4 || plain_inner[0] != kEpdMobilityManagement ||
        plain_inner[1] != kSecurityHeaderNotProtected ||
        plain_inner[2] != kMessageTypeServiceRequest) {
        return std::nullopt;
    }

    ParsedServiceRequestInner out;
    // byte3: serviceType (high nibble) | ngKSI (low nibble) -- TS 24.501's own "IE1" half-octet
    // convention, confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.hpp's own mandatoryIE1(ptr1, ptr2)
    // template: `*ptr1 = T::Decode((octet >> 4) & 0xF); *ptr2 = U::Decode(octet & 0xF)` where
    // ptr1=serviceType, ptr2=ngKSI (matching msg.cpp's own
    // `b.mandatoryIE1(&serviceType, &ngKSI)`).
    out.service_type = static_cast<std::uint8_t>((plain_inner[3] >> 4) & 0x0F);
    out.ngksi = static_cast<std::uint8_t>(plain_inner[3] & 0x0F);

    // Mandatory TMSI (TS 24.501 §9.11.3.4, real 5GSMobileIdentity Type-6 IE: 2-octet big-endian
    // length then value). A real UE's ServiceRequest always encodes this in the SHORT "TMSI" form
    // (identity-type byte 0xf4, no PLMN/AMF-Region prefix -- confirmed against
    // simulators/ransim/vendor/UERANSIM/src/ue/nas/mm/service.cpp's own
    // `request->tmsi.type = nas::EIdentityType::TMSI`, the real UE-side construction, not the
    // longer GUTI form RegistrationAccept's own encode_registration_accept sends). Value layout:
    // identity-type byte, AMF Set ID (10 bits) + AMF Pointer (6 bits) packed into 2 octets, then
    // the 5G-TMSI itself (4 octets) -- this project only needs the TMSI to look up a persisted
    // UeSecurityContext, so AMF Set ID/Pointer are walked past, not surfaced (this project's own
    // single-AMF-instance lab scope, same disclosed-narrowing precedent every other optional/
    // multi-variant IE in this file already uses).
    std::size_t off = 4;
    if (off + 2 > plain_inner.size())
        return std::nullopt;
    const std::size_t tmsi_ie_len =
        (static_cast<std::size_t>(plain_inner[off]) << 8) | plain_inner[off + 1];
    off += 2;
    // Real bug found and fixed via this file's own unit test: the short TMSI-form value is 7
    // bytes (identity-type byte + amfSetId-high + packed amfSetId-low|amfPointer + 4-octet
    // 5G-TMSI = 1+1+1+4), confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/ie6.cpp's real `IE5gsMobileIdentity::Encode`
    // TMSI case -- an earlier version assumed 6, one short.
    if (tmsi_ie_len != 7 || off + tmsi_ie_len > plain_inner.size() ||
        plain_inner[off] != 0xF4 /* identity type: TMSI */) {
        return std::nullopt;
    }
    // Real bug found and fixed via this file's own unit test
    // (PeekServiceRequestTmsiExtractsTmsiWithoutAnyKey): off+0=identity-type byte,
    // off+1=amfSetId>>2, off+2=packed(amfSetId-low|amfPointer), off+3..off+6=the real 5G-TMSI --
    // an earlier version read off+2..off+5 (one byte too early, folding the packed
    // amfSetId/pointer byte into the TMSI's own high byte and silently dropping the real last
    // TMSI byte). Never reached this project's own real interop verification (UERANSIM's
    // RegistrationAccept-with-GUTI path only exercises the ENCODE side of this IE shape, not this
    // DECODE side -- exactly why this needed its own unit test, not just live interop).
    out.tmsi = (static_cast<std::uint32_t>(plain_inner[off + 3]) << 24) |
               (static_cast<std::uint32_t>(plain_inner[off + 4]) << 16) |
               (static_cast<std::uint32_t>(plain_inner[off + 5]) << 8) |
               static_cast<std::uint32_t>(plain_inner[off + 6]);
    off += tmsi_ie_len;
    out.offset_after_tmsi = off;
    return out;
}

} // namespace

bool is_plain_service_request(const std::vector<std::uint8_t>& nas_pdu) {
    return parse_service_request_inner(nas_pdu).has_value();
}

std::optional<std::uint32_t> peek_service_request_tmsi(const std::vector<std::uint8_t>& p) {
    // Real, load-bearing property this function relies on (see this section's own header
    // comment): ServiceRequest's outer envelope is ALWAYS security-header-type 0x01
    // (integrity-protected, never ciphered, TS 24.501 §4.4.4.3), so wire_inner == plain_inner --
    // no decryption is needed (or possible without a key this function deliberately doesn't take)
    // to reach the real plaintext bytes below.
    if (p.size() < 7 || p[0] != kEpdMobilityManagement || p[1] != kShtIntegrityProtected)
        return std::nullopt;

    const std::vector<std::uint8_t> plain_inner(p.begin() + 7, p.end());
    const auto parsed = parse_service_request_inner(plain_inner);
    if (!parsed.has_value())
        return std::nullopt;
    return parsed->tmsi;
}

namespace {

// TS 24.501 V19.8.0 table 8.2.16.1.1: the SERVICE REQUEST's optional IEs after the 5G-S-TMSI.
// Uplink data status (0x40) and PDU session status (0x50) are TLV with one length octet; the NAS
// message container (0x71, 9.11.3.33) is TLV-E with two.
struct ServiceRequestOptionalIes {
    std::optional<std::uint16_t> uplink_data_status;
    std::optional<std::uint16_t> pdu_session_status;
    std::optional<std::vector<std::uint8_t>> nas_message_container;
};

ServiceRequestOptionalIes walk_service_request_optional_ies(const std::vector<std::uint8_t>& m,
                                                            std::size_t off) {
    constexpr std::uint8_t kIeiServiceNasMessageContainer = 0x71;
    ServiceRequestOptionalIes out;
    while (off + 2 <= m.size()) {
        const std::uint8_t iei = m[off];
        if (iei == kIeiServiceNasMessageContainer) {
            if (off + 3 > m.size())
                break;
            const std::size_t len = (static_cast<std::size_t>(m[off + 1]) << 8) | m[off + 2];
            if (off + 3 + len > m.size())
                break;
            out.nas_message_container.emplace(m.begin() + static_cast<std::ptrdiff_t>(off + 3),
                                              m.begin() +
                                                  static_cast<std::ptrdiff_t>(off + 3 + len));
            off += 3 + len;
            continue;
        }
        const std::uint8_t len = m[off + 1];
        if (off + 2 + len > m.size())
            break;
        if ((iei == kIeiServiceUplinkDataStatus || iei == kIeiServicePduSessionStatus) &&
            len == 2) {
            const std::uint16_t bitmap = static_cast<std::uint16_t>(
                (static_cast<std::uint16_t>(m[off + 3]) << 8) | m[off + 2]);
            if (iei == kIeiServiceUplinkDataStatus)
                out.uplink_data_status = bitmap;
            else
                out.pdu_session_status = bitmap;
        }
        off += 2 + len;
    }
    return out;
}

} // namespace

std::optional<ServiceRequestInfo> decode_service_request(const aka_crypto::NasIntKey& knas_int,
                                                         const aka_crypto::NasEncKey& knas_enc,
                                                         std::uint32_t uplink_count,
                                                         const std::vector<std::uint8_t>& p) {
    const auto result = decode_secured_uplink(
        knas_int, {}, kShtIntegrityProtected, /*ciphered=*/false, uplink_count, p);
    if (!result.has_value())
        return std::nullopt;

    ServiceRequestInfo out;
    out.mac_valid = result->mac_valid;
    out.uplink_count = result->uplink_count;
    if (!out.mac_valid)
        return out;

    const auto parsed = parse_service_request_inner(result->plain_inner);
    if (!parsed.has_value()) {
        out.mac_valid = false;
        return out;
    }
    out.ngksi = parsed->ngksi;
    out.service_type = parsed->service_type;

    auto ies = walk_service_request_optional_ies(result->plain_inner, parsed->offset_after_tmsi);
    if (ies.nas_message_container.has_value()) {
        // ADR-0755, TS 24.501 V19.8.0 4.4.6: Uplink data status and PDU session status are not
        // cleartext IEs, so a UE with a security context sends them in the NAS message container,
        // whose value part is ciphered with this message's NAS COUNT (4.4.3.4). The SERVICE
        // REQUEST inside it is the message that triggered the procedure.
        out.nas_message_container_present = true;
        const auto inner = aka_crypto::nas_cipher(knas_enc,
                                                  result->uplink_count,
                                                  knas_enc.nas_connection,
                                                  kDirectionUplink,
                                                  *ies.nas_message_container);
        const auto inner_parsed = parse_service_request_inner(inner);
        if (!inner_parsed.has_value()) {
            out.mac_valid = false; // the container does not decipher to a SERVICE REQUEST
            return out;
        }
        opened(p, inner);
        ies = walk_service_request_optional_ies(inner, inner_parsed->offset_after_tmsi);
    }
    out.uplink_data_status = ies.uplink_data_status;
    out.pdu_session_status = ies.pdu_session_status;
    return out;
}

std::vector<std::uint8_t>
encode_service_accept(const aka_crypto::NasIntKey& knas_int,
                      const aka_crypto::NasEncKey& knas_enc,
                      std::uint32_t downlink_count,
                      std::optional<std::uint16_t> pdu_session_status,
                      std::optional<std::uint16_t> pdu_session_reactivation_result) {
    // Inner plaintext message (TS 24.501 §8.2.19): own header, no mandatory IEs (ServiceAccept
    // has none -- confirmed against
    // simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.hpp's own `struct ServiceAccept` having
    // no non-optional members), then the real optional pduSessionStatus IE (Type-4, IEI 0x50,
    // same 2-octet bitmap layout ServiceRequest's own uplinkDataStatus/pduSessionStatus use --
    // confirmed against ie4.cpp's real IEPduSessionStatus::Encode).
    std::vector<std::uint8_t> inner;
    inner.push_back(kEpdMobilityManagement);
    inner.push_back(kSecurityHeaderNotProtected);
    inner.push_back(kMessageTypeServiceAccept);
    if (pdu_session_status.has_value()) {
        inner.push_back(kIeiServicePduSessionStatus);
        inner.push_back(0x02); // length
        inner.push_back(static_cast<std::uint8_t>(*pdu_session_status & 0xFF));
        inner.push_back(static_cast<std::uint8_t>((*pdu_session_status >> 8) & 0xFF));
    }
    // ADR-0755, TS 24.501 V19.8.0 8.2.17.3: included when the SERVICE REQUEST carried an Uplink
    // data status (table 8.2.17.1.1, IEI 0x26). 9.11.3.42: a bit set to 1 means user-plane
    // resources of that PDU session were requested but could not be re-established.
    if (pdu_session_reactivation_result.has_value()) {
        constexpr std::uint8_t kIeiServicePduSessionReactivationResult = 0x26;
        inner.push_back(kIeiServicePduSessionReactivationResult);
        inner.push_back(0x02);
        inner.push_back(static_cast<std::uint8_t>(*pdu_session_reactivation_result & 0xFE));
        inner.push_back(static_cast<std::uint8_t>((*pdu_session_reactivation_result >> 8) & 0xFF));
    }

    return encode_secured_downlink(knas_int,
                                   knas_enc,
                                   kShtIntegrityProtectedAndCiphered,
                                   /*ciphered=*/true,
                                   downlink_count,
                                   inner);
}

std::vector<std::uint8_t> encode_service_reject_plain(std::uint8_t mm_cause) {
    // Plain NAS message (TS 24.501 §8.2.21): own header, then the one mandatory IE, 5GMM cause
    // (Type-3, 1 octet, no IEI at mandatory position -- same convention every other mandatory
    // Type-3/4 IE in this file already uses).
    std::vector<std::uint8_t> out;
    out.push_back(kEpdMobilityManagement);
    out.push_back(kSecurityHeaderNotProtected);
    out.push_back(kMessageTypeServiceReject);
    out.push_back(mm_cause);
    return out;
}

std::optional<InitialDeregistration>
peek_deregistration_request(const std::vector<std::uint8_t>& p) {
    constexpr std::size_t kInner = 7;
    constexpr std::size_t kGutiValueLength = 11;
    if (p.size() < kInner + 6 + kGutiValueLength || p[0] != kEpdMobilityManagement ||
        p[1] != kShtIntegrityProtected || p[kInner] != kEpdMobilityManagement ||
        p[kInner + 1] != kSecurityHeaderNotProtected ||
        p[kInner + 2] != kMessageTypeDeregistrationRequestUeOriginating) {
        return std::nullopt;
    }
    const std::size_t id_len = (static_cast<std::size_t>(p[kInner + 4]) << 8) | p[kInner + 5];
    const auto* g = p.data() + kInner + 6;
    if (id_len != kGutiValueLength || (g[0] & 0b111) != 0b010) {
        return std::nullopt;
    }
    InitialDeregistration out;
    out.amf_region_id = g[4];
    out.amf_set_id =
        static_cast<std::uint16_t>((static_cast<std::uint16_t>(g[5]) << 2) | (g[6] >> 6));
    out.amf_pointer = static_cast<std::uint8_t>(g[6] & 0b111111);
    out.tmsi = (static_cast<std::uint32_t>(g[7]) << 24) | (static_cast<std::uint32_t>(g[8]) << 16) |
               (static_cast<std::uint32_t>(g[9]) << 8) | static_cast<std::uint32_t>(g[10]);
    return out;
}

std::optional<DeregistrationRequestOutcome>
decode_deregistration_request(const aka_crypto::NasIntKey& knas_int,
                              const aka_crypto::NasEncKey& knas_enc,
                              std::uint32_t uplink_count,
                              const std::vector<std::uint8_t>& p) {
    // On a connection that is there already it has the ordinary envelope, integrity protected and
    // ciphered. As a first message it is not ciphered (ADR-0960).
    const bool ciphered = !peek_deregistration_request(p).has_value();
    const auto result =
        decode_secured_uplink(knas_int,
                              knas_enc,
                              ciphered ? kShtIntegrityProtectedAndCiphered : kShtIntegrityProtected,
                              ciphered,
                              uplink_count,
                              p);
    if (!result.has_value())
        return std::nullopt;

    DeregistrationRequestOutcome out;
    out.mac_valid = result->mac_valid;
    out.uplink_count = result->uplink_count;
    if (!out.mac_valid)
        return out;

    const auto& inner = result->plain_inner;
    // header(3) + ngKSI/deregistrationType packed byte(1) + mobileIdentity length(2) = 6 bytes
    // minimum, even for a zero-length mobile identity (which never happens in practice, but the
    // length field itself is always present).
    if (inner.size() < 6 || inner[0] != kEpdMobilityManagement ||
        inner[2] != kMessageTypeDeregistrationRequestUeOriginating) {
        out.mac_valid = false; // not a message this function decodes
        return out;
    }

    // mandatoryIE1(&ngKSI, &deRegistrationType) packs ngKSI into the high nibble and
    // deRegistrationType into the low nibble (confirmed against decode_registration_request's own
    // analogous byte, ngKSI-high/registrationType-low -- the same packing convention, not a
    // separate guess). deRegistrationType's own value is itself Bmp4Enc112(switchOff,
    // reRegistrationRequired, accessType): switchOff is bit3 of that nibble (bit3 of the whole
    // byte), matching ie1.cpp's Bmp4Dec112(val, &switchOff, &reRegistrationRequired, &accessType)
    // -- reRegistrationRequired (bit2) and accessType (bits0-1) are not read; this build has
    // exactly one AMF, one gNB and one access type in scope (ADR-0031), so nothing branches on
    // them.
    out.switch_off = (inner[3] & 0b1000) != 0;

    // 5GS Mobile Identity (TS 24.501 §9.11.3.4): Type-6 IE, 2-octet big-endian length, then value
    // -- walked past by its own length field, not decoded (see this function's own declaration
    // comment in nas_codec.hpp for why no caller needs the result).
    const std::size_t id_len = (static_cast<std::size_t>(inner[4]) << 8) | inner[5];
    if (6 + id_len > inner.size()) {
        out.mac_valid = false;
        return out;
    }

    return out;
}

std::vector<std::uint8_t> encode_deregistration_accept(const aka_crypto::NasIntKey& knas_int,
                                                       const aka_crypto::NasEncKey& knas_enc,
                                                       std::uint32_t downlink_count) {
    // Inner plaintext message (TS 24.501 §8.2.11): header and message type only -- confirmed
    // against simulators/ransim/vendor/UERANSIM/src/lib/nas/msg.cpp's own
    // DeRegistrationAcceptUeOriginating::onBuild, an EMPTY body (no IEs at all, mandatory or
    // optional).
    const std::vector<std::uint8_t> inner{kEpdMobilityManagement,
                                          kSecurityHeaderNotProtected,
                                          kMessageTypeDeregistrationAcceptUeOriginating};
    return encode_secured_downlink(knas_int,
                                   knas_enc,
                                   kShtIntegrityProtectedAndCiphered,
                                   /*ciphered=*/true,
                                   downlink_count,
                                   inner);
}

std::vector<std::uint8_t> encode_deregistration_request(const aka_crypto::NasIntKey& knas_int,
                                                        const aka_crypto::NasEncKey& knas_enc,
                                                        std::uint32_t downlink_count,
                                                        Access access,
                                                        bool re_registration_required,
                                                        const Nssai& not_authorized,
                                                        bool uas_not_allowed) {
    const std::uint8_t type = static_cast<std::uint8_t>(access) |
                              static_cast<std::uint8_t>(re_registration_required ? 0b0100 : 0);
    std::vector<std::uint8_t> inner{kEpdMobilityManagement,
                                    kSecurityHeaderNotProtected,
                                    kMessageTypeDeregistrationRequestUeTerminated,
                                    type};
    constexpr std::uint8_t kIei5gmmCause = 0x58;
    if (uas_not_allowed) { // TS 24.501 5.5.2.3.1
        constexpr std::uint8_t kUasServicesNotAllowed = 79;
        inner.push_back(kIei5gmmCause);
        inner.push_back(kUasServicesNotAllowed);
    } else if (!not_authorized.empty()) {
        constexpr std::uint8_t kIeiRejectedNssai = 0x6D;
        constexpr std::uint8_t kNoNetworkSlicesAvailable = 62;
        inner.push_back(kIei5gmmCause);
        inner.push_back(kNoNetworkSlicesAvailable);
        push_rejected_nssai(inner, kIeiRejectedNssai, {}, not_authorized);
    }
    return encode_secured_downlink(knas_int,
                                   knas_enc,
                                   kShtIntegrityProtectedAndCiphered,
                                   /*ciphered=*/true,
                                   downlink_count,
                                   inner);
}

std::optional<std::uint32_t>
decode_deregistration_accept(const aka_crypto::NasIntKey& knas_int,
                             const aka_crypto::NasEncKey& knas_enc,
                             std::uint32_t uplink_count,
                             const std::vector<std::uint8_t>& nas_pdu) {
    const auto message = decode_secured_uplink(knas_int,
                                               knas_enc,
                                               kShtIntegrityProtectedAndCiphered,
                                               /*ciphered=*/true,
                                               uplink_count,
                                               nas_pdu);
    if (!message.has_value() || !message->mac_valid || message->plain_inner.size() < 3 ||
        message->plain_inner[0] != kEpdMobilityManagement ||
        message->plain_inner[2] != kMessageTypeDeregistrationAcceptUeTerminated) {
        return std::nullopt;
    }
    return message->uplink_count;
}

std::vector<std::uint8_t> protect_downlink(const aka_crypto::NasIntKey& knas_int,
                                           const aka_crypto::NasEncKey& knas_enc,
                                           std::uint32_t downlink_count,
                                           const std::vector<std::uint8_t>& message) {
    return encode_secured_downlink(knas_int,
                                   knas_enc,
                                   kShtIntegrityProtectedAndCiphered,
                                   /*ciphered=*/true,
                                   downlink_count,
                                   message);
}

std::vector<std::uint8_t> slice_authentication_message(bool result,
                                                       const amf::ngap::SNssaiBytes& slice,
                                                       const std::vector<std::uint8_t>& eap) {
    std::vector<std::uint8_t> out{kEpdMobilityManagement,
                                  kSecurityHeaderNotProtected,
                                  result ? kMessageTypeSliceAuthenticationResult
                                         : kMessageTypeSliceAuthenticationCommand};
    out.push_back(slice.sd.has_value() ? 4 : 1);
    push_s_nssai_value(out, slice);
    out.push_back(static_cast<std::uint8_t>(eap.size() >> 8));
    out.push_back(static_cast<std::uint8_t>(eap.size()));
    out.insert(out.end(), eap.begin(), eap.end());
    return out;
}

std::vector<std::uint8_t> configuration_update_command(const Nssai& allowed,
                                                       const Nssai& not_authorized,
                                                       const Nssai& not_available) {
    constexpr std::uint8_t kAcknowledgementRequested = 0xD1; // 9.11.3.18
    std::vector<std::uint8_t> out{kEpdMobilityManagement,
                                  kSecurityHeaderNotProtected,
                                  kMessageTypeConfigurationUpdateCommand,
                                  kAcknowledgementRequested};
    push_nssai(out, 0x15, allowed);
    push_rejected_nssai(out, 0x11, not_available, not_authorized);
    return out;
}

std::vector<std::uint8_t> configuration_update_command(const std::string& radio_capability_id) {
    auto out = configuration_update_command(Nssai{}, Nssai{}, Nssai{});
    push_radio_capability_id(out, radio_capability_id);
    return out;
}

namespace {
constexpr std::uint8_t kPayloadContainerTypeServiceLevelAa = 9; // table 9.11.3.40.1
}

std::vector<std::uint8_t> service_level_aa_transport(const std::vector<std::uint8_t>& contents) {
    std::vector<std::uint8_t> out{kEpdMobilityManagement,
                                  kSecurityHeaderNotProtected,
                                  kMessageTypeDlNasTransport,
                                  kPayloadContainerTypeServiceLevelAa,
                                  static_cast<std::uint8_t>(contents.size() >> 8),
                                  static_cast<std::uint8_t>(contents.size())};
    out.insert(out.end(), contents.begin(), contents.end());
    return out;
}

std::vector<std::uint8_t> service_level_aa_update(const std::vector<std::uint8_t>& contents) {
    auto out = configuration_update_command(Nssai{}, Nssai{}, Nssai{});
    push_service_level_aa(out, kIeiServiceLevelAa, contents);
    return out;
}

std::optional<ServiceLevelAaUplink>
decode_service_level_aa_uplink(const aka_crypto::NasIntKey& knas_int,
                               const aka_crypto::NasEncKey& knas_enc,
                               std::uint32_t uplink_count,
                               const std::vector<std::uint8_t>& nas_pdu) {
    const auto message = decode_secured_uplink(knas_int,
                                               knas_enc,
                                               kShtIntegrityProtectedAndCiphered,
                                               /*ciphered=*/true,
                                               uplink_count,
                                               nas_pdu);
    if (!message.has_value() || !message->mac_valid || message->plain_inner.size() < 3 ||
        message->plain_inner[0] != kEpdMobilityManagement) {
        return std::nullopt;
    }
    const auto& p = message->plain_inner;
    ServiceLevelAaUplink out{.uplink_count = message->uplink_count, .contents = std::nullopt};
    if (p[2] == kMessageTypeConfigurationUpdateComplete) {
        return out;
    }
    if (p[2] != kMessageTypeUlNasTransport || p.size() < 6 ||
        (p[3] & 0x0F) != kPayloadContainerTypeServiceLevelAa) {
        return std::nullopt;
    }
    const std::size_t size = (static_cast<std::size_t>(p[4]) << 8) | p[5];
    out.contents.emplace();
    if (p.size() >= 6 + size) { // else empty: no answer that could be used
        out.contents->assign(p.begin() + 6, p.begin() + 6 + static_cast<std::ptrdiff_t>(size));
    }
    return out;
}

std::optional<SliceUplink> decode_slice_uplink(const aka_crypto::NasIntKey& knas_int,
                                               const aka_crypto::NasEncKey& knas_enc,
                                               std::uint32_t uplink_count,
                                               const std::vector<std::uint8_t>& nas_pdu) {
    const auto message = decode_secured_uplink(knas_int,
                                               knas_enc,
                                               kShtIntegrityProtectedAndCiphered,
                                               /*ciphered=*/true,
                                               uplink_count,
                                               nas_pdu);
    if (!message.has_value() || !message->mac_valid || message->plain_inner.size() < 3 ||
        message->plain_inner[0] != kEpdMobilityManagement) {
        return std::nullopt;
    }
    const auto& p = message->plain_inner;
    SliceUplink out;
    out.uplink_count = message->uplink_count;
    if (p[2] == kMessageTypeConfigurationUpdateComplete) {
        out.what = SliceUplink::What::ConfigurationUpdated;
        return out;
    }
    if (p[2] != kMessageTypeSliceAuthenticationComplete) {
        return std::nullopt;
    }
    // Table 8.2.32.1.1: S-NSSAI (LV), EAP message (LV-E).
    const std::size_t slice_size = p.size() > 3 ? p[3] : 0;
    const std::size_t eap_at = 4 + slice_size;
    if (slice_size == 0 || p.size() < eap_at + 2) {
        return out;
    }
    const auto slice = parse_nssai(p.data() + 3, 1 + slice_size);
    const std::size_t eap_size = (static_cast<std::size_t>(p[eap_at]) << 8) | p[eap_at + 1];
    if (!slice.has_value() || p.size() != eap_at + 2 + eap_size) {
        return out;
    }
    out.slice = slice->front();
    out.eap.assign(p.begin() + static_cast<std::ptrdiff_t>(eap_at) + 2, p.end());
    out.what = SliceUplink::What::Authentication;
    return out;
}

} // namespace amf::nas
