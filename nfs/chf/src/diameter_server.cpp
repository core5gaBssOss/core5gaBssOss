#include "diameter_server.hpp"

#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <spdlog/spdlog.h>

#include <sys/socket.h>

#include "diameter_core/avp.hpp"
#include "diameter_core/dictionary.hpp"
#include "diameter_core/header.hpp"
#include "protocol_attributes.hpp"
#include "rating_evidence.hpp"

namespace chf {

namespace {

using namespace diameter_core;

// This project's own lab-internal Diameter identity -- disclosed, project-internal convention
// (no real IANA-assigned enterprise number, no real registered DNS realm), matching the same
// per-NF-name convention already used for TLS cert CNs (scripts/gen-lab-pki.sh's `-subj
// "/O=5gc-r19 Lab/CN=${nf}"`).
constexpr std::uint32_t kNoVendorId = 0;

std::vector<std::uint8_t> build_cea(const Header& request_header,
                                    const std::string& origin_host,
                                    const std::string& origin_realm,
                                    std::int32_t result_code) {
    std::vector<std::uint8_t> avps_bytes;

    Avp result_code_avp;
    result_code_avp.code = dictionary::Avp::kResultCode;
    result_code_avp.flags = AvpFlag::kMandatory;
    result_code_avp.data = encode_integer32(result_code);
    encode_avp(avps_bytes, result_code_avp);

    Avp origin_host_avp;
    origin_host_avp.code = dictionary::Avp::kOriginHost;
    origin_host_avp.flags = AvpFlag::kMandatory;
    origin_host_avp.data = encode_octet_string(origin_host);
    encode_avp(avps_bytes, origin_host_avp);

    Avp origin_realm_avp;
    origin_realm_avp.code = dictionary::Avp::kOriginRealm;
    origin_realm_avp.flags = AvpFlag::kMandatory;
    origin_realm_avp.data = encode_octet_string(origin_realm);
    encode_avp(avps_bytes, origin_realm_avp);

    // Host-IP-Address is real-spec-REQUIRED (1*) in a real CEA -- this project's own lab
    // convention is loopback-only (every NF binds 0.0.0.0/connects via 127.0.0.1, e.g. CHF's own
    // HTTP/2 listener), so 127.0.0.1 is sent, not a placeholder.
    Avp host_ip_avp;
    host_ip_avp.code = dictionary::Avp::kHostIpAddress;
    host_ip_avp.flags = AvpFlag::kMandatory;
    host_ip_avp.data = encode_address_ipv4((127u << 24) | 1u);
    encode_avp(avps_bytes, host_ip_avp);

    Avp vendor_id_avp;
    vendor_id_avp.code = dictionary::Avp::kVendorId;
    vendor_id_avp.flags = AvpFlag::kMandatory;
    vendor_id_avp.data = encode_unsigned32(kNoVendorId);
    encode_avp(avps_bytes, vendor_id_avp);

    Avp product_name_avp;
    product_name_avp.code = dictionary::Avp::kProductName;
    product_name_avp.flags =
        0; // real spec: Product-Name is NOT flagged Mandatory (dict_base_proto.c)
    product_name_avp.data = encode_octet_string("5gc-r19-chf");
    encode_avp(avps_bytes, product_name_avp);

    // Auth-Application-Id=4: real RFC 4006 Diameter Credit-Control Application ID (real Gy CCR/
    // CCA, ADR-0059 Stage 3).
    Avp auth_app_id_avp;
    auth_app_id_avp.code = dictionary::Avp::kAuthApplicationId;
    auth_app_id_avp.flags = AvpFlag::kMandatory;
    auth_app_id_avp.data = encode_unsigned32(dictionary::Dcc::kApplicationId);
    encode_avp(avps_bytes, auth_app_id_avp);

    // Acct-Application-Id=3: real RFC 6733 "Diameter Base Accounting" application ID (real Rf
    // ACR/ACA, ADR-0059 Stage 4) -- a real, distinct capability from Auth-Application-Id above,
    // both genuinely advertised since this CHF process accepts both.
    Avp acct_app_id_avp;
    acct_app_id_avp.code = dictionary::Avp::kAcctApplicationId;
    acct_app_id_avp.flags = AvpFlag::kMandatory;
    acct_app_id_avp.data = encode_unsigned32(dictionary::BaseAccounting::kApplicationId);
    encode_avp(avps_bytes, acct_app_id_avp);

    // TS 29.219 §5.1.5 (real Sy, ADR-0059 Stage 4 Sy half): a real vendor-specific application is
    // advertised differently from Gy/Rf's plain Auth-/Acct-Application-Id above -- Supported-
    // Vendor-Id (3GPP=10415) at the top level, plus a Vendor-Specific-Application-Id grouped AVP
    // ({ Vendor-Id=10415 } [ Auth-Application-Id=16777302 ]), exactly as the real spec text
    // requires.
    Avp supported_vendor_id_avp;
    supported_vendor_id_avp.code = dictionary::Avp::kSupportedVendorId;
    supported_vendor_id_avp.flags = AvpFlag::kMandatory;
    supported_vendor_id_avp.data = encode_unsigned32(dictionary::Sy::kVendorId);
    encode_avp(avps_bytes, supported_vendor_id_avp);

    std::vector<std::uint8_t> vsai_bytes;
    Avp vsai_vendor_id_avp;
    vsai_vendor_id_avp.code = dictionary::Avp::kVendorId;
    vsai_vendor_id_avp.flags = AvpFlag::kMandatory;
    vsai_vendor_id_avp.data = encode_unsigned32(dictionary::Sy::kVendorId);
    encode_avp(vsai_bytes, vsai_vendor_id_avp);
    Avp vsai_auth_app_id_avp;
    vsai_auth_app_id_avp.code = dictionary::Avp::kAuthApplicationId;
    vsai_auth_app_id_avp.flags = AvpFlag::kMandatory;
    vsai_auth_app_id_avp.data = encode_unsigned32(dictionary::Sy::kApplicationId);
    encode_avp(vsai_bytes, vsai_auth_app_id_avp);
    Avp vsai_avp;
    vsai_avp.code = dictionary::Avp::kVendorSpecificApplicationId;
    vsai_avp.flags = AvpFlag::kMandatory;
    vsai_avp.data = vsai_bytes;
    encode_avp(avps_bytes, vsai_avp);

    Header answer_header;
    answer_header.flags = 0; // R bit cleared: this is an Answer, not a Request
    answer_header.command_code = dictionary::Command::kCapabilitiesExchange;
    answer_header.application_id = 0; // CER/CEA itself always uses Application-Id 0
    answer_header.hop_by_hop_id = request_header.hop_by_hop_id; // real spec: echoed from request
    answer_header.end_to_end_id = request_header.end_to_end_id; // real spec: echoed from request

    auto message = encode_header(answer_header, static_cast<std::uint32_t>(avps_bytes.size()));
    message.insert(message.end(), avps_bytes.begin(), avps_bytes.end());
    return message;
}

// The DWA (RFC 6733 5.5.2) or DPA (5.4.2) for a request of the base protocol.
std::vector<std::uint8_t> build_base_answer(const diameter_core::Header& request_header,
                                            const std::string& origin_host,
                                            const std::string& origin_realm) {
    using namespace diameter_core;
    std::vector<std::uint8_t> avps_bytes;
    const auto add = [&avps_bytes](std::uint32_t code, std::vector<std::uint8_t> data) {
        Avp avp;
        avp.code = code;
        avp.flags = AvpFlag::kMandatory;
        avp.data = std::move(data);
        encode_avp(avps_bytes, avp);
    };
    add(dictionary::Avp::kResultCode, encode_integer32(dictionary::ResultCode::kDiameterSuccess));
    add(dictionary::Avp::kOriginHost, encode_octet_string(origin_host));
    add(dictionary::Avp::kOriginRealm, encode_octet_string(origin_realm));
    Header answer_header;
    answer_header.flags = 0;
    answer_header.command_code = request_header.command_code;
    answer_header.application_id = 0;
    answer_header.hop_by_hop_id = request_header.hop_by_hop_id;
    answer_header.end_to_end_id = request_header.end_to_end_id;
    auto message = encode_header(answer_header, static_cast<std::uint32_t>(avps_bytes.size()));
    message.insert(message.end(), avps_bytes.begin(), avps_bytes.end());
    return message;
}

// ADR-0447 (increment 2 of ADR-0445/0446): the real RAR (RFC 6733 §8.3.1, dict_base_proto.c:2859 --
// quoted in full in dictionary.hpp's own comment). This is CHF's first OUTGOING Diameter REQUEST --
// every other message CHF builds is an Answer echoing a request's hop-by-hop/end-to-end
// identifiers; a request CHF originates must generate its own, per RFC 6733 §3's "set by the
// originator" rule. Destination-Host/Destination-Realm are the PEER's own Origin-Host/Origin-Realm
// learned from that peer's real CER (the only real, correct way to address an RAR back to the
// specific access device that opened this session -- inventing a destination would misaddress it).
// Re-Auth-Request-Type is always AUTHORIZE_ONLY: CHF wants the PCEF to report current usage and
// re-request a grant, not to re-run authentication, which Gy sessions have no concept of.
std::vector<std::uint8_t> build_rar(const std::string& session_id,
                                    const std::string& origin_host,
                                    const std::string& origin_realm,
                                    const std::string& destination_host,
                                    const std::string& destination_realm,
                                    std::uint32_t hop_by_hop_id,
                                    std::uint32_t end_to_end_id) {
    std::vector<std::uint8_t> avps_bytes;

    Avp session_id_avp;
    session_id_avp.code = dictionary::Avp::kSessionId;
    session_id_avp.flags = AvpFlag::kMandatory;
    session_id_avp.data = encode_octet_string(session_id);
    encode_avp(avps_bytes, session_id_avp);

    Avp origin_host_avp;
    origin_host_avp.code = dictionary::Avp::kOriginHost;
    origin_host_avp.flags = AvpFlag::kMandatory;
    origin_host_avp.data = encode_octet_string(origin_host);
    encode_avp(avps_bytes, origin_host_avp);

    Avp origin_realm_avp;
    origin_realm_avp.code = dictionary::Avp::kOriginRealm;
    origin_realm_avp.flags = AvpFlag::kMandatory;
    origin_realm_avp.data = encode_octet_string(origin_realm);
    encode_avp(avps_bytes, origin_realm_avp);

    Avp destination_realm_avp;
    destination_realm_avp.code = dictionary::Avp::kDestinationRealm;
    destination_realm_avp.flags = AvpFlag::kMandatory;
    destination_realm_avp.data = encode_octet_string(destination_realm);
    encode_avp(avps_bytes, destination_realm_avp);

    Avp destination_host_avp;
    destination_host_avp.code = dictionary::Avp::kDestinationHost;
    destination_host_avp.flags = AvpFlag::kMandatory;
    destination_host_avp.data = encode_octet_string(destination_host);
    encode_avp(avps_bytes, destination_host_avp);

    Avp auth_app_id_avp;
    auth_app_id_avp.code = dictionary::Avp::kAuthApplicationId;
    auth_app_id_avp.flags = AvpFlag::kMandatory;
    auth_app_id_avp.data = encode_unsigned32(dictionary::Dcc::kApplicationId);
    encode_avp(avps_bytes, auth_app_id_avp);

    Avp reauth_type_avp;
    reauth_type_avp.code = dictionary::Avp::kReAuthRequestType;
    reauth_type_avp.flags = AvpFlag::kMandatory;
    reauth_type_avp.data = encode_integer32(dictionary::ReAuthRequestType::kAuthorizeOnly);
    encode_avp(avps_bytes, reauth_type_avp);

    Header request_header;
    request_header.flags = CommandFlag::kRequest | CommandFlag::kProxiable;
    request_header.command_code = dictionary::Command::kReAuth;
    request_header.application_id = dictionary::Dcc::kApplicationId;
    request_header.hop_by_hop_id = hop_by_hop_id;
    request_header.end_to_end_id = end_to_end_id;

    auto message = encode_header(request_header, static_cast<std::uint32_t>(avps_bytes.size()));
    message.insert(message.end(), avps_bytes.begin(), avps_bytes.end());
    return message;
}

// P4.5/ADR-0060 Stage 3: real CCR decode (RFC 4006). Only the fields this project's charging
// engine (charging_engine.hpp) actually consumes are extracted -- Session-Id, CC-Request-Type,
// CC-Request-Number (all mandatory per dict_dcca.c:1360-1367), an optional Subscription-Id (0+,
// dict_dcca.c:1374 RULE_OPTIONAL) used to build a SUPI when its Subscription-Id-Type is
// END_USER_IMSI, and 0+ Multiple-Services-Credit-Control groups, each carrying a Rating-Group and
// an optional Used-Service-Unit -> CC-Total-Octets (the "volume already consumed" figure
// TS 32.291's own usedUnitContainer[].totalVolume carries on the 5G/HTTP side).
struct DecodedMscc {
    std::uint32_t rating_group = 0;
    std::optional<std::uint64_t> used_total_octets;
    // ADR-0839: CC-Time (RFC 4006 8.21, seconds) in Used-Service-Unit and Requested-Service-Unit,
    // what TS 32.299 6.4.2 / 6.4.3 use for time on Ro (IMS voice, SCUR).
    std::optional<std::uint32_t> used_time_s;
    std::optional<std::uint32_t> requested_time_s;
};

// ADR-0839: a Requested-Service-Unit with CC-Time asks for time, as requestedUnit.time does on
// Nchf (TS 32.291 RequestedUnit).
void add_requested_time(sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage,
                        const DecodedMscc& mscc) {
    if (mscc.requested_time_s.has_value()) {
        sbi_gen::RequestedUnit requested{};
        requested.time = *mscc.requested_time_s;
        usage.requestedUnit = requested;
    }
}

// What one Multiple-Services-Credit-Control reports used, for its rating group and in all.
void add_reported(chf::UsedUnits& used, const DecodedMscc& mscc) {
    for (chf::Units* units : {static_cast<chf::Units*>(&used),
                              &used.groups[static_cast<std::int64_t>(mscc.rating_group)]}) {
        units->volume += static_cast<std::int64_t>(mscc.used_total_octets.value_or(0));
        units->time += static_cast<std::int64_t>(mscc.used_time_s.value_or(0));
    }
}

struct DecodedCcr {
    std::string session_id;
    std::int32_t cc_request_type = 0;
    std::uint32_t cc_request_number = 0;
    std::string supi; // "" if no Subscription-Id (or none of Subscription-Id-Type END_USER_IMSI)
    std::vector<DecodedMscc> mscc;
    std::string service_context_id; // ADR-0839: "" when absent
};

std::optional<DecodedCcr> decode_ccr(const std::vector<Avp>& avps) {
    const auto* session_id_avp = find_avp(avps, dictionary::Avp::kSessionId);
    const auto* cc_request_type_avp = find_avp(avps, dictionary::Dcc::kCcRequestType);
    const auto* cc_request_number_avp = find_avp(avps, dictionary::Dcc::kCcRequestNumber);
    if (session_id_avp == nullptr || cc_request_type_avp == nullptr ||
        cc_request_number_avp == nullptr) {
        return std::nullopt;
    }
    const auto session_id = decode_octet_string(session_id_avp->data);
    const auto cc_request_type = decode_integer32(cc_request_type_avp->data);
    const auto cc_request_number = decode_unsigned32(cc_request_number_avp->data);
    if (!session_id.has_value() || !cc_request_type.has_value() || !cc_request_number.has_value()) {
        return std::nullopt;
    }

    DecodedCcr out;
    out.session_id = *session_id;
    out.cc_request_type = *cc_request_type;
    out.cc_request_number = *cc_request_number;
    if (const auto* context_avp = find_avp(avps, dictionary::Dcc::kServiceContextId);
        context_avp != nullptr) {
        out.service_context_id = decode_octet_string(context_avp->data).value_or("");
    }

    // Subscription-Id (Grouped, 0+ per dict_dcca.c:1374) -- first END_USER_IMSI instance wins,
    // mapped onto this project's own real "imsi-<digits>" SUPI convention (already used
    // throughout, e.g. nfs/udm/src/main.cpp's seeded subscribers).
    for (const auto& avp : avps) {
        if (avp.code != dictionary::Dcc::kSubscriptionId) {
            continue;
        }
        const auto sub_avps = decode_avps(avp.data);
        if (!sub_avps.has_value()) {
            continue;
        }
        const auto* type_avp = find_avp(*sub_avps, dictionary::Dcc::kSubscriptionIdType);
        const auto* data_avp = find_avp(*sub_avps, dictionary::Dcc::kSubscriptionIdData);
        if (type_avp == nullptr || data_avp == nullptr) {
            continue;
        }
        const auto type = decode_integer32(type_avp->data);
        const auto data = decode_octet_string(data_avp->data);
        if (!type.has_value() || !data.has_value()) {
            continue;
        }
        if (*type == dictionary::Dcc::SubscriptionIdType::kEndUserImsi) {
            out.supi = "imsi-" + *data;
            break;
        }
    }

    // Multiple-Services-Credit-Control (Grouped, 0+ per dict_dcca.c:1227/1374).
    for (const auto& avp : avps) {
        if (avp.code != dictionary::Dcc::kMultipleServicesCreditControl) {
            continue;
        }
        const auto mscc_avps = decode_avps(avp.data);
        if (!mscc_avps.has_value()) {
            continue;
        }
        DecodedMscc mscc;
        if (const auto* rg_avp = find_avp(*mscc_avps, dictionary::Dcc::kRatingGroup);
            rg_avp != nullptr) {
            if (const auto rg = decode_unsigned32(rg_avp->data); rg.has_value()) {
                mscc.rating_group = *rg;
            }
        }
        if (const auto* usu_avp = find_avp(*mscc_avps, dictionary::Dcc::kUsedServiceUnit);
            usu_avp != nullptr) {
            const auto usu_avps = decode_avps(usu_avp->data);
            if (usu_avps.has_value()) {
                if (const auto* octets_avp = find_avp(*usu_avps, dictionary::Dcc::kCcTotalOctets);
                    octets_avp != nullptr) {
                    mscc.used_total_octets = decode_unsigned64(octets_avp->data);
                }
                if (const auto* time_avp = find_avp(*usu_avps, dictionary::Dcc::kCcTime);
                    time_avp != nullptr) {
                    mscc.used_time_s = decode_unsigned32(time_avp->data); // ADR-0839
                }
            }
        }
        if (const auto* rsu_avp = find_avp(*mscc_avps, dictionary::Dcc::kRequestedServiceUnit);
            rsu_avp != nullptr) {
            if (const auto rsu_avps = decode_avps(rsu_avp->data); rsu_avps.has_value()) {
                if (const auto* time_avp = find_avp(*rsu_avps, dictionary::Dcc::kCcTime);
                    time_avp != nullptr) {
                    mscc.requested_time_s = decode_unsigned32(time_avp->data); // ADR-0839
                }
            }
        }
        out.mscc.push_back(mscc);
    }

    return out;
}

// P4.5/ADR-0060 Stage 3: real CCA encode. `granted_per_group` carries one (Rating-Group, optional
// GrantedUnit) pair per input Multiple-Services-Credit-Control -- a GrantedUnit only becomes a
// real Granted-Service-Unit AVP when charge_one_usage actually granted+reserved something (empty
// otherwise, mirroring the HTTP path's own "grantedUnit omitted when nothing was rated/reserved"
// shape, MultipleUnitInformation in main.cpp's Create/Update handlers).
std::vector<std::uint8_t>
build_cca(const Header& request_header,
          const std::string& origin_host,
          const std::string& origin_realm,
          const std::string& session_id,
          std::int32_t cc_request_type,
          std::uint32_t cc_request_number,
          std::int32_t result_code,
          const std::vector<std::pair<std::uint32_t, std::optional<sbi_gen::GrantedUnit>>>&
              granted_per_group,
          // ADR-0839: Rating-Groups whose MSCC answers DIAMETER_CREDIT_LIMIT_REACHED (TS 32.299
          // 7.1.9 and 7.1.11): the balance cannot cover the service, so the IMS node ends it.
          const std::map<std::uint32_t, std::int32_t>& refused_groups = {},
          // ADR-0955: Validity-Time (RFC 8506 8.33) of each granted group; 0 = not sent.
          const std::map<std::uint32_t, std::int64_t>& validity_of = {}) {
    std::vector<std::uint8_t> avps_bytes;

    Avp session_id_avp;
    session_id_avp.code = dictionary::Avp::kSessionId;
    session_id_avp.flags = AvpFlag::kMandatory;
    session_id_avp.data = encode_octet_string(session_id);
    encode_avp(avps_bytes, session_id_avp);

    Avp result_code_avp;
    result_code_avp.code = dictionary::Avp::kResultCode;
    result_code_avp.flags = AvpFlag::kMandatory;
    result_code_avp.data = encode_integer32(result_code);
    encode_avp(avps_bytes, result_code_avp);

    Avp origin_host_avp;
    origin_host_avp.code = dictionary::Avp::kOriginHost;
    origin_host_avp.flags = AvpFlag::kMandatory;
    origin_host_avp.data = encode_octet_string(origin_host);
    encode_avp(avps_bytes, origin_host_avp);

    Avp origin_realm_avp;
    origin_realm_avp.code = dictionary::Avp::kOriginRealm;
    origin_realm_avp.flags = AvpFlag::kMandatory;
    origin_realm_avp.data = encode_octet_string(origin_realm);
    encode_avp(avps_bytes, origin_realm_avp);

    Avp cc_request_type_avp;
    cc_request_type_avp.code = dictionary::Dcc::kCcRequestType;
    cc_request_type_avp.flags = AvpFlag::kMandatory;
    cc_request_type_avp.data = encode_integer32(cc_request_type);
    encode_avp(avps_bytes, cc_request_type_avp);

    Avp cc_request_number_avp;
    cc_request_number_avp.code = dictionary::Dcc::kCcRequestNumber;
    cc_request_number_avp.flags = AvpFlag::kMandatory;
    cc_request_number_avp.data = encode_unsigned32(cc_request_number);
    encode_avp(avps_bytes, cc_request_number_avp);

    for (const auto& [rating_group, grant] : granted_per_group) {
        std::vector<std::uint8_t> mscc_bytes;

        Avp rg_avp;
        rg_avp.code = dictionary::Dcc::kRatingGroup;
        rg_avp.flags = AvpFlag::kMandatory;
        rg_avp.data = encode_unsigned32(rating_group);
        encode_avp(mscc_bytes, rg_avp);

        if (grant.has_value()) {
            std::vector<std::uint8_t> gsu_bytes;
            // ADR-0839: a time grant (per-minute voice) is CC-Time (RFC 4006 8.21).
            if (grant->time.has_value()) {
                Avp time_avp;
                time_avp.code = dictionary::Dcc::kCcTime;
                time_avp.flags = AvpFlag::kMandatory;
                time_avp.data = encode_unsigned32(static_cast<std::uint32_t>(*grant->time));
                encode_avp(gsu_bytes, time_avp);
            }
            // Same real, narrow unit-conversion choice charging_engine.cpp's build_rating_grant
            // already made: a totalVolume grant maps to CC-Total-Octets, otherwise
            // serviceSpecificUnits maps to CC-Service-Specific-Units.
            if (grant->totalVolume.has_value()) {
                Avp octets_avp;
                octets_avp.code = dictionary::Dcc::kCcTotalOctets;
                octets_avp.flags = AvpFlag::kMandatory;
                octets_avp.data =
                    encode_unsigned64(static_cast<std::uint64_t>(*grant->totalVolume));
                encode_avp(gsu_bytes, octets_avp);
            } else if (grant->serviceSpecificUnits.has_value()) {
                Avp units_avp;
                units_avp.code = dictionary::Dcc::kCcServiceSpecificUnits;
                units_avp.flags = AvpFlag::kMandatory;
                units_avp.data =
                    encode_unsigned64(static_cast<std::uint64_t>(*grant->serviceSpecificUnits));
                encode_avp(gsu_bytes, units_avp);
            }
            if (!gsu_bytes.empty()) {
                Avp gsu_avp;
                gsu_avp.code = dictionary::Dcc::kGrantedServiceUnit;
                gsu_avp.flags = AvpFlag::kMandatory;
                gsu_avp.data = gsu_bytes;
                encode_avp(mscc_bytes, gsu_avp);
            }
            if (const auto valid = validity_of.find(rating_group);
                valid != validity_of.end() && valid->second > 0) {
                Avp validity_avp;
                validity_avp.code = dictionary::Dcc::kValidityTime;
                validity_avp.flags = AvpFlag::kMandatory;
                validity_avp.data = encode_unsigned32(static_cast<std::uint32_t>(valid->second));
                encode_avp(mscc_bytes, validity_avp);
            }
        }
        if (const auto refused = refused_groups.find(rating_group);
            refused != refused_groups.end()) {
            Avp mscc_result;
            mscc_result.code = dictionary::Avp::kResultCode;
            mscc_result.flags = AvpFlag::kMandatory;
            mscc_result.data = encode_integer32(refused->second);
            encode_avp(mscc_bytes, mscc_result);
        }

        Avp mscc_avp;
        mscc_avp.code = dictionary::Dcc::kMultipleServicesCreditControl;
        mscc_avp.flags = AvpFlag::kMandatory;
        mscc_avp.data = mscc_bytes;
        encode_avp(avps_bytes, mscc_avp);
    }

    Header answer_header;
    answer_header.flags = 0; // R bit cleared: this is an Answer, not a Request
    answer_header.command_code = dictionary::Command::kCreditControl;
    answer_header.application_id = request_header.application_id;
    answer_header.hop_by_hop_id = request_header.hop_by_hop_id; // real spec: echoed from request
    answer_header.end_to_end_id = request_header.end_to_end_id; // real spec: echoed from request

    auto message = encode_header(answer_header, static_cast<std::uint32_t>(avps_bytes.size()));
    message.insert(message.end(), avps_bytes.begin(), avps_bytes.end());
    return message;
}

// P4.5/ADR-0059 Stage 4 (Rf half): real ACR decode (RFC 6733 §9.3, dict_base_proto.c:3212-3230).
// Only Session-Id, Accounting-Record-Type, Accounting-Record-Number are extracted -- the mandatory
// fields this project's `Nchf_OfflineOnlyCharging` normalize path actually consumes (no rating
// engine, no per-usage AVPs the way Gy's own MSCC carries -- `Nchf_OfflineOnlyCharging`'s real
// schema has no `multipleUnitInformation`/grant field at all, see main.cpp's own header).
struct DecodedAcr {
    std::string session_id;
    std::int32_t accounting_record_type = 0;
    std::uint32_t accounting_record_number = 0;
};

std::optional<DecodedAcr> decode_acr(const std::vector<Avp>& avps) {
    const auto* session_id_avp = find_avp(avps, dictionary::Avp::kSessionId);
    const auto* record_type_avp = find_avp(avps, dictionary::Avp::kAccountingRecordType);
    const auto* record_number_avp = find_avp(avps, dictionary::Avp::kAccountingRecordNumber);
    if (session_id_avp == nullptr || record_type_avp == nullptr || record_number_avp == nullptr) {
        return std::nullopt;
    }
    const auto session_id = decode_octet_string(session_id_avp->data);
    const auto record_type = decode_integer32(record_type_avp->data);
    const auto record_number = decode_unsigned32(record_number_avp->data);
    if (!session_id.has_value() || !record_type.has_value() || !record_number.has_value()) {
        return std::nullopt;
    }
    return DecodedAcr{*session_id, *record_type, *record_number};
}

// P4.5/ADR-0059 Stage 4 (Rf half): real ACA encode (RFC 6733 §9.3, dict_base_proto.c:3291-3316).
std::vector<std::uint8_t> build_aca(const Header& request_header,
                                    const std::string& origin_host,
                                    const std::string& origin_realm,
                                    const std::string& session_id,
                                    std::int32_t accounting_record_type,
                                    std::uint32_t accounting_record_number,
                                    std::int32_t result_code) {
    std::vector<std::uint8_t> avps_bytes;

    Avp session_id_avp;
    session_id_avp.code = dictionary::Avp::kSessionId;
    session_id_avp.flags = AvpFlag::kMandatory;
    session_id_avp.data = encode_octet_string(session_id);
    encode_avp(avps_bytes, session_id_avp);

    Avp result_code_avp;
    result_code_avp.code = dictionary::Avp::kResultCode;
    result_code_avp.flags = AvpFlag::kMandatory;
    result_code_avp.data = encode_integer32(result_code);
    encode_avp(avps_bytes, result_code_avp);

    Avp origin_host_avp;
    origin_host_avp.code = dictionary::Avp::kOriginHost;
    origin_host_avp.flags = AvpFlag::kMandatory;
    origin_host_avp.data = encode_octet_string(origin_host);
    encode_avp(avps_bytes, origin_host_avp);

    Avp origin_realm_avp;
    origin_realm_avp.code = dictionary::Avp::kOriginRealm;
    origin_realm_avp.flags = AvpFlag::kMandatory;
    origin_realm_avp.data = encode_octet_string(origin_realm);
    encode_avp(avps_bytes, origin_realm_avp);

    Avp record_type_avp;
    record_type_avp.code = dictionary::Avp::kAccountingRecordType;
    record_type_avp.flags = AvpFlag::kMandatory;
    record_type_avp.data = encode_integer32(accounting_record_type);
    encode_avp(avps_bytes, record_type_avp);

    Avp record_number_avp;
    record_number_avp.code = dictionary::Avp::kAccountingRecordNumber;
    record_number_avp.flags = AvpFlag::kMandatory;
    record_number_avp.data = encode_unsigned32(accounting_record_number);
    encode_avp(avps_bytes, record_number_avp);

    Header answer_header;
    answer_header.flags = 0; // R bit cleared: this is an Answer, not a Request
    answer_header.command_code = dictionary::Command::kAccounting;
    answer_header.application_id = request_header.application_id;
    answer_header.hop_by_hop_id = request_header.hop_by_hop_id; // real spec: echoed from request
    answer_header.end_to_end_id = request_header.end_to_end_id; // real spec: echoed from request

    auto message = encode_header(answer_header, static_cast<std::uint32_t>(avps_bytes.size()));
    message.insert(message.end(), avps_bytes.begin(), avps_bytes.end());
    return message;
}

// P4.5/ADR-0059 Stage 4 (Sy half): real SLR decode (TS 29.219 §5.6.2). Session-Id and SL-Request-
// Type are mandatory; Subscription-Id (reused from RFC 4006, 0+, same decode as CCR's own) and
// Policy-Counter-Identifier (0+, real scalar UTF8String -- unlike Gy's own grouped MSCC) are both
// real-spec-optional.
struct DecodedSlr {
    std::string session_id;
    std::int32_t sl_request_type = 0;
    std::string supi; // "" if no Subscription-Id (or none of Subscription-Id-Type END_USER_IMSI)
    std::vector<std::string> policy_counter_ids;
};

std::optional<DecodedSlr> decode_slr(const std::vector<Avp>& avps) {
    const auto* session_id_avp = find_avp(avps, dictionary::Avp::kSessionId);
    const auto* sl_request_type_avp = find_avp(avps, dictionary::Sy::kSlRequestType);
    if (session_id_avp == nullptr || sl_request_type_avp == nullptr) {
        return std::nullopt;
    }
    const auto session_id = decode_octet_string(session_id_avp->data);
    const auto sl_request_type = decode_integer32(sl_request_type_avp->data);
    if (!session_id.has_value() || !sl_request_type.has_value()) {
        return std::nullopt;
    }

    DecodedSlr out;
    out.session_id = *session_id;
    out.sl_request_type = *sl_request_type;

    // Subscription-Id (Grouped, RFC 4006 AVP reused by TS 29.219 §5.4's own "Sy re-used AVPs"
    // table) -- same real END_USER_IMSI-wins decode as decode_ccr's own.
    for (const auto& avp : avps) {
        if (avp.code != dictionary::Dcc::kSubscriptionId) {
            continue;
        }
        const auto sub_avps = decode_avps(avp.data);
        if (!sub_avps.has_value()) {
            continue;
        }
        const auto* type_avp = find_avp(*sub_avps, dictionary::Dcc::kSubscriptionIdType);
        const auto* data_avp = find_avp(*sub_avps, dictionary::Dcc::kSubscriptionIdData);
        if (type_avp == nullptr || data_avp == nullptr) {
            continue;
        }
        const auto type = decode_integer32(type_avp->data);
        const auto data = decode_octet_string(data_avp->data);
        if (!type.has_value() || !data.has_value()) {
            continue;
        }
        if (*type == dictionary::Dcc::SubscriptionIdType::kEndUserImsi) {
            out.supi = "imsi-" + *data;
            break;
        }
    }

    for (const auto& avp : avps) {
        if (avp.code == dictionary::Sy::kPolicyCounterIdentifier) {
            if (const auto id = decode_octet_string(avp.data); id.has_value()) {
                out.policy_counter_ids.push_back(*id);
            }
        }
    }

    return out;
}

// P4.5/ADR-0059 Stage 4 (Sy half): real SLA encode (TS 29.219 §5.6.3). `policy_counter_status`
// carries one (Policy-Counter-Identifier, Policy-Counter-Status) pair per real Policy-Counter-
// Status-Report AVP -- built from the exact same `build_spending_limit_status` function main.cpp's
// HTTP Subscribe/Update handlers already call (the single-code-path property for Sy, same as
// Gy/Rf's own shared-function calls).
std::vector<std::uint8_t>
build_sla(const Header& request_header,
          const std::string& origin_host,
          const std::string& origin_realm,
          const std::string& session_id,
          std::int32_t result_code,
          const std::vector<std::pair<std::string, std::string>>& policy_counter_status) {
    std::vector<std::uint8_t> avps_bytes;

    Avp session_id_avp;
    session_id_avp.code = dictionary::Avp::kSessionId;
    session_id_avp.flags = AvpFlag::kMandatory;
    session_id_avp.data = encode_octet_string(session_id);
    encode_avp(avps_bytes, session_id_avp);

    Avp result_code_avp;
    result_code_avp.code = dictionary::Avp::kResultCode;
    result_code_avp.flags = AvpFlag::kMandatory;
    result_code_avp.data = encode_integer32(result_code);
    encode_avp(avps_bytes, result_code_avp);

    Avp origin_host_avp;
    origin_host_avp.code = dictionary::Avp::kOriginHost;
    origin_host_avp.flags = AvpFlag::kMandatory;
    origin_host_avp.data = encode_octet_string(origin_host);
    encode_avp(avps_bytes, origin_host_avp);

    Avp origin_realm_avp;
    origin_realm_avp.code = dictionary::Avp::kOriginRealm;
    origin_realm_avp.flags = AvpFlag::kMandatory;
    origin_realm_avp.data = encode_octet_string(origin_realm);
    encode_avp(avps_bytes, origin_realm_avp);

    Avp auth_app_id_avp;
    auth_app_id_avp.code = dictionary::Avp::kAuthApplicationId;
    auth_app_id_avp.flags = AvpFlag::kMandatory;
    auth_app_id_avp.data = encode_unsigned32(dictionary::Sy::kApplicationId);
    encode_avp(avps_bytes, auth_app_id_avp);

    for (const auto& [counter_id, status] : policy_counter_status) {
        std::vector<std::uint8_t> report_bytes;

        Avp id_avp;
        id_avp.code = dictionary::Sy::kPolicyCounterIdentifier;
        id_avp.flags = AvpFlag::kVendor | AvpFlag::kMandatory;
        id_avp.vendor_id = dictionary::Sy::kVendorId;
        id_avp.data = encode_octet_string(counter_id);
        encode_avp(report_bytes, id_avp);

        Avp status_avp;
        status_avp.code = dictionary::Sy::kPolicyCounterStatus;
        status_avp.flags = AvpFlag::kVendor | AvpFlag::kMandatory;
        status_avp.vendor_id = dictionary::Sy::kVendorId;
        status_avp.data = encode_octet_string(status);
        encode_avp(report_bytes, status_avp);

        Avp report_avp;
        report_avp.code = dictionary::Sy::kPolicyCounterStatusReport;
        report_avp.flags = AvpFlag::kVendor | AvpFlag::kMandatory;
        report_avp.vendor_id = dictionary::Sy::kVendorId;
        report_avp.data = report_bytes;
        encode_avp(avps_bytes, report_avp);
    }

    Header answer_header;
    answer_header.flags = 0; // R bit cleared: this is an Answer, not a Request
    answer_header.command_code = dictionary::Command::kSpendingLimit;
    answer_header.application_id = request_header.application_id;
    answer_header.hop_by_hop_id = request_header.hop_by_hop_id; // real spec: echoed from request
    answer_header.end_to_end_id = request_header.end_to_end_id; // real spec: echoed from request

    auto message = encode_header(answer_header, static_cast<std::uint32_t>(avps_bytes.size()));
    message.insert(message.end(), avps_bytes.begin(), avps_bytes.end());
    return message;
}

// P4.5/ADR-0059 Stage 4 (Sy half): real STR decode (RFC 6733, reused per TS 29.219 §4.5.3.1 for
// the Final Spending Limit Report Request -- Sy's own real Unsubscribe trigger).
struct DecodedStr {
    std::string session_id;
    std::int32_t termination_cause = 0;
};

std::optional<DecodedStr> decode_str(const std::vector<Avp>& avps) {
    const auto* session_id_avp = find_avp(avps, dictionary::Avp::kSessionId);
    const auto* cause_avp = find_avp(avps, dictionary::Avp::kTerminationCause);
    if (session_id_avp == nullptr || cause_avp == nullptr) {
        return std::nullopt;
    }
    const auto session_id = decode_octet_string(session_id_avp->data);
    const auto cause = decode_integer32(cause_avp->data);
    if (!session_id.has_value() || !cause.has_value()) {
        return std::nullopt;
    }
    return DecodedStr{*session_id, *cause};
}

// P4.5/ADR-0059 Stage 4 (Sy half): real STA encode (RFC 6733 §8.5.2, dict_base_proto.c:3040-3060).
std::vector<std::uint8_t> build_sta(const Header& request_header,
                                    const std::string& origin_host,
                                    const std::string& origin_realm,
                                    const std::string& session_id,
                                    std::int32_t result_code) {
    std::vector<std::uint8_t> avps_bytes;

    Avp session_id_avp;
    session_id_avp.code = dictionary::Avp::kSessionId;
    session_id_avp.flags = AvpFlag::kMandatory;
    session_id_avp.data = encode_octet_string(session_id);
    encode_avp(avps_bytes, session_id_avp);

    Avp result_code_avp;
    result_code_avp.code = dictionary::Avp::kResultCode;
    result_code_avp.flags = AvpFlag::kMandatory;
    result_code_avp.data = encode_integer32(result_code);
    encode_avp(avps_bytes, result_code_avp);

    Avp origin_host_avp;
    origin_host_avp.code = dictionary::Avp::kOriginHost;
    origin_host_avp.flags = AvpFlag::kMandatory;
    origin_host_avp.data = encode_octet_string(origin_host);
    encode_avp(avps_bytes, origin_host_avp);

    Avp origin_realm_avp;
    origin_realm_avp.code = dictionary::Avp::kOriginRealm;
    origin_realm_avp.flags = AvpFlag::kMandatory;
    origin_realm_avp.data = encode_octet_string(origin_realm);
    encode_avp(avps_bytes, origin_realm_avp);

    Header answer_header;
    answer_header.flags = 0; // R bit cleared: this is an Answer, not a Request
    answer_header.command_code = dictionary::Command::kSessionTermination;
    answer_header.application_id = request_header.application_id;
    answer_header.hop_by_hop_id = request_header.hop_by_hop_id; // real spec: echoed from request
    answer_header.end_to_end_id = request_header.end_to_end_id; // real spec: echoed from request

    auto message = encode_header(answer_header, static_cast<std::uint32_t>(avps_bytes.size()));
    message.insert(message.end(), avps_bytes.begin(), avps_bytes.end());
    return message;
}

} // namespace

DiameterServer::DiameterServer(
    std::uint16_t port,
    std::string origin_host,
    std::string origin_realm,
    sbi_core::http2::TlsConfig client_tls,
    ChargingDataStore& charging_data_store,
    CreditSessions& credit_sessions,
    CdrWriter& cdr_writer,
    RatingDecisionStore& rating_decision_store,
    OfflineChargingDataStore& offline_charging_data_store,
    SpendingLimitSubscriptionStore& spending_limit_store,
    PolicyCounterConfigStore& policy_counter_config_store,
    CatalogSnapshot& catalog_snapshot,
    opentelemetry::metrics::Counter<std::uint64_t>* grant_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* reserve_rejected_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* ccr_initial_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* ccr_update_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* ccr_termination_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* acr_event_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* acr_start_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* acr_interim_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* acr_stop_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* slr_initial_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* slr_intermediate_counter,
    opentelemetry::metrics::Counter<std::uint64_t>* str_counter)
    : next_request_id_(
          static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                         std::chrono::system_clock::now().time_since_epoch())
                                         .count())),
      ioc_(), acceptor_(ioc_, boost::asio::ip::tcp::endpoint(boost::asio::ip::tcp::v4(), port)),
      origin_host_(std::move(origin_host)), origin_realm_(std::move(origin_realm)),
      client_tls_(std::move(client_tls)), charging_data_store_(charging_data_store),
      credit_sessions_(credit_sessions), cdr_writer_(cdr_writer),
      rating_decision_store_(rating_decision_store),
      offline_charging_data_store_(offline_charging_data_store),
      spending_limit_store_(spending_limit_store),
      policy_counter_config_store_(policy_counter_config_store),
      catalog_snapshot_(catalog_snapshot), grant_counter_(grant_counter),
      reserve_rejected_counter_(reserve_rejected_counter),
      ccr_initial_counter_(ccr_initial_counter), ccr_update_counter_(ccr_update_counter),
      ccr_termination_counter_(ccr_termination_counter), acr_event_counter_(acr_event_counter),
      acr_start_counter_(acr_start_counter), acr_interim_counter_(acr_interim_counter),
      acr_stop_counter_(acr_stop_counter), slr_initial_counter_(slr_initial_counter),
      slr_intermediate_counter_(slr_intermediate_counter), str_counter_(str_counter) {
    accept_thread_ = std::thread(&DiameterServer::accept_loop, this);
}

DiameterServer::~DiameterServer() {
    stop_ = true;
    boost::system::error_code ec;
    // ADR-0353: shutdown(2) BEFORE close, or this destructor hangs forever.
    //
    // accept_thread_ is blocked in a synchronous accept(). Closing the acceptor from this thread
    // does not wake it -- Boost.Asio does not define closing a socket while another thread is
    // inside a synchronous operation on it, and on Linux the blocked accept simply stays blocked.
    // The join below then never returns. Observed directly in a hung shutdown's thread stacks
    // (inet_csk_accept for this thread, futex_do_wait for the joiner).
    //
    // shutdown(2) on a LISTENING socket is the part that actually wakes it on Linux. Errors are
    // ignored deliberately: the socket may already be closed, and there is nothing useful to do
    // about it during teardown.
    //
    // ADR-0786 (TSan, train 3): close only after the join. close() while the accept thread was
    // still inside acceptor_.accept() raced on the acceptor's state (reactive_socket_service_base
    // close vs accept); shutdown(2) alone wakes it.
    ::shutdown(acceptor_.native_handle(), SHUT_RDWR);
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
    acceptor_.close(ec);
}

void DiameterServer::set_acr_observer(AcrObserver observer) {
    const std::lock_guard<std::mutex> lock(acr_observer_mutex_);
    acr_observer_ = std::move(observer);
}

void DiameterServer::set_tps_limit(double sustained_tps, double burst_capacity) {
    if (sustained_tps <= 0.0) {
        rate_limit_.store(nullptr, std::memory_order_release);
        rate_limit_owner_.reset();
        return;
    }
    rate_limit_owner_ = std::make_unique<sbi_core::TokenBucket>(sustained_tps, burst_capacity);
    // Release/acquire, not relaxed: a connection thread that sees this pointer must also see the
    // fully-constructed bucket behind it.
    rate_limit_.store(rate_limit_owner_.get(), std::memory_order_release);
}

std::optional<std::int32_t> DiameterServer::send_reauth_request(const std::string& session_id,
                                                                std::chrono::milliseconds timeout) {
    std::shared_ptr<PeerConnection> conn;
    {
        std::lock_guard<std::mutex> lock(sessions_mutex_);
        const auto it = session_to_connection_.find(session_id);
        if (it == session_to_connection_.end()) {
            return std::nullopt; // no live connection holds this session -- real, valid, not an
                                 // error
        }
        conn = it->second;
    }

    const auto hop_by_hop = next_request_id_.fetch_add(1, std::memory_order_relaxed);
    const auto end_to_end = next_request_id_.fetch_add(1, std::memory_order_relaxed);
    const auto rar_bytes = build_rar(session_id,
                                     origin_host_,
                                     origin_realm_,
                                     conn->destination_host,
                                     conn->destination_realm,
                                     hop_by_hop,
                                     end_to_end);

    {
        // Reset any stale result from a prior call before sending -- the write and the wait below
        // must see only THIS call's own answer, never one left over from an earlier, already-
        // timed-out attempt.
        std::lock_guard<std::mutex> result_lock(conn->result_mutex);
        conn->pending_raa_result.reset();
    }

    {
        std::lock_guard<std::mutex> write_lock(conn->write_mutex);
        boost::system::error_code ec;
        boost::asio::write(*conn->socket, boost::asio::buffer(rar_bytes), ec);
        if (ec) {
            spdlog::warn("chf: RAR write failed for session {}: {}", session_id, ec.message());
            return std::nullopt; // peer gone -- real, valid outcome
        }
    }
    spdlog::info("chf: real RAR sent for session {} (Re-Auth-Request-Type=AUTHORIZE_ONLY)",
                 session_id);

    std::unique_lock<std::mutex> result_lock(conn->result_mutex);
    const bool answered = conn->result_cv.wait_for(
        result_lock, timeout, [&] { return conn->pending_raa_result.has_value(); });
    if (!answered) {
        spdlog::warn(
            "chf: no RAA received for session {} within {} ms", session_id, timeout.count());
        return std::nullopt;
    }
    return conn->pending_raa_result;
}

void DiameterServer::accept_loop() {
    while (!stop_) {
        boost::asio::ip::tcp::socket socket(ioc_);
        boost::system::error_code ec;
        acceptor_.accept(socket, ec);
        if (ec) {
            if (!stop_) {
                spdlog::warn("chf: Diameter accept() failed: {}", ec.message());
            }
            continue;
        }
        // ADR-0450: handle_connection runs ~775 lines of real protocol logic (charging_engine,
        // rating_decision_store, HTTP clients to product-catalog/balance-management) on its own
        // detached thread, with no exception boundary of its own -- an uncaught exception from
        // ANY of that previously called std::terminate() and killed the whole CHF process over one
        // malformed/unlucky message on one connection, not just that connection. Wrapped here
        // (where the thread is spawned) rather than inside handle_connection itself: C++ stack
        // unwinding still runs every local RAII destructor along the way (session_cleanup_guard's
        // session_to_connection_ erase, the socket's own close) before this catch is reached, so
        // nothing is skipped by catching one frame up.
        std::thread([this, socket = std::move(socket)]() mutable {
            try {
                handle_connection(std::move(socket));
            } catch (const std::exception& e) {
                spdlog::error("chf: Diameter connection handler threw unexpectedly -- closing "
                              "this connection only, not the whole process: {}",
                              e.what());
            } catch (...) {
                spdlog::error("chf: Diameter connection handler threw a non-std::exception -- "
                              "closing this connection only, not the whole process");
            }
        }).detach();
    }
}

void DiameterServer::handle_connection(boost::asio::ip::tcp::socket socket) {
    boost::system::error_code ec;
    const auto peer = socket.remote_endpoint(ec);
    spdlog::info("chf: Diameter peer connected: {}",
                 ec ? std::string("unknown") : peer.address().to_string());

    std::vector<std::uint8_t> header_bytes(20);
    boost::asio::read(socket, boost::asio::buffer(header_bytes), ec);
    if (ec) {
        spdlog::warn("chf: Diameter connection closed before a full header arrived: {}",
                     ec.message());
        return;
    }

    std::size_t offset = 0;
    std::uint32_t avps_length = 0;
    const auto header = decode_header(header_bytes, offset, avps_length);
    if (!header.has_value()) {
        spdlog::warn("chf: Diameter peer sent a malformed message header, closing connection");
        return;
    }

    std::vector<std::uint8_t> avps_bytes(avps_length);
    if (avps_length > 0) {
        boost::asio::read(socket, boost::asio::buffer(avps_bytes), ec);
        if (ec) {
            spdlog::warn("chf: Diameter connection closed before AVPs arrived: {}", ec.message());
            return;
        }
    }

    if (header->command_code != dictionary::Command::kCapabilitiesExchange ||
        (header->flags & CommandFlag::kRequest) == 0) {
        spdlog::warn(
            "chf: Diameter peer's first message was not a CER (command_code={}, flags={:#x}) -- "
            "closing connection",
            header->command_code,
            header->flags);
        return;
    }

    const auto avps = decode_avps(avps_bytes);
    if (!avps.has_value()) {
        spdlog::warn("chf: Diameter CER had malformed AVPs, closing connection");
        return;
    }

    const auto* peer_origin_host = find_avp(*avps, dictionary::Avp::kOriginHost);
    const auto* peer_origin_realm = find_avp(*avps, dictionary::Avp::kOriginRealm);
    if (peer_origin_host == nullptr || peer_origin_realm == nullptr) {
        spdlog::warn("chf: Diameter CER missing mandatory Origin-Host/Origin-Realm");
        const auto cea = build_cea(
            *header, origin_host_, origin_realm_, dictionary::ResultCode::kDiameterMissingAvp);
        boost::asio::write(socket, boost::asio::buffer(cea), ec);
        return;
    }

    spdlog::info("chf: real CER received from Origin-Host={}",
                 decode_octet_string(peer_origin_host->data).value_or("?"));

    const auto cea =
        build_cea(*header, origin_host_, origin_realm_, dictionary::ResultCode::kDiameterSuccess);
    boost::asio::write(socket, boost::asio::buffer(cea), ec);
    if (ec) {
        spdlog::warn("chf: failed to send CEA: {}", ec.message());
        return;
    }
    spdlog::info("chf: real CEA sent (DIAMETER_SUCCESS) -- connection stays open for real CCR/CCA "
                 "(P4.5/ADR-0060 Stage 3)");

    // P4.5/ADR-0060 Stage 3: CHF as a real HTTP client of bss/product-catalog and
    // bss/balance-management, dedicated to THIS connection's own thread -- see
    // diameter_server.hpp's own header for why this can't reuse main()'s HTTP-route-handler
    // catalog_client/balance_client (sbi_core::http2::Client's real "one instance per thread"
    // contract).
    sbi_core::http2::Client catalog_client(client_tls_);
    sbi_core::http2::Client balance_client(client_tls_);

    // Real Diameter Session-Id -> this project's own ChargingDataRef, scoped to this connection
    // (a real Diameter peer may multiplex many concurrent Gy sessions over one long-lived
    // transport connection, RFC 6733's own expected deployment shape) -- populated on CCR-Initial,
    // consulted on CCR-Update/CCR-Termination, erased on CCR-Termination. No cross-connection
    // sharing: a real peer reconnect starts fresh sessions, same as a real OCS would see.
    std::unordered_map<std::string, std::string> session_to_ref;
    // ADR-0839: RFC 4006 has each request's Used-Service-Unit cover the time since the previous
    // one, so the session is settled on the sum. It is in Valkey (CreditSessions::usage), for the
    // CHF that closes the session when this one is gone (ADR-0955).

    // Same real per-connection Session-Id -> ref scoping as session_to_ref above, for the real Rf
    // ACR/ACA path (ADR-0059 Stage 4) onto Nchf_OfflineOnlyCharging's own OfflineChargingDataStore
    // refs -- a separate map since Gy and Rf are real, independent Diameter sessions/applications,
    // never sharing a ref even if a peer happened to reuse the same Session-Id string.
    std::unordered_map<std::string, std::string> offline_session_to_ref;

    // Same real per-connection Session-Id -> id scoping as the two maps above, for the real Sy
    // SLR/STR path (ADR-0059 Stage 4) onto Nchf_SpendingLimitControl's own subscriptionId.
    std::unordered_map<std::string, std::string> sl_session_to_id;

    // ADR-0447: this connection's own entry for send_reauth_request's registry -- Destination-
    // Host/Realm for any RAR sent back on it are this peer's own real Origin-Host/Origin-Realm,
    // learned above from its real CER, never invented. Registered against a session_id only once
    // CCR-Initial actually establishes one (below); erased from the shared map, and the socket
    // pointer cleared, on every real exit path from this function (this connection's own `return`
    // statements) so send_reauth_request can never be left holding a dangling socket pointer.
    auto peer_connection = std::make_shared<PeerConnection>();
    peer_connection->socket = &socket;
    peer_connection->destination_host = decode_octet_string(peer_origin_host->data).value_or("");
    peer_connection->destination_realm = decode_octet_string(peer_origin_realm->data).value_or("");
    // RAII, not a cleanup call at every one of this function's many `return` paths -- a single
    // forgotten one would leave send_reauth_request able to look up a session and find a
    // dangling socket pointer, undefined behaviour on the next RAR this process ever sends.
    struct SessionCleanupGuard {
        std::mutex& sessions_mutex;
        std::unordered_map<std::string, std::shared_ptr<PeerConnection>>& session_to_connection;
        const std::unordered_map<std::string, std::string>& my_sessions;
        ~SessionCleanupGuard() {
            std::lock_guard<std::mutex> lock(sessions_mutex);
            for (const auto& [sid, ref] : my_sessions) {
                session_to_connection.erase(sid);
            }
        }
    } session_cleanup_guard{sessions_mutex_, session_to_connection_, session_to_ref};
    // ADR-0955: sessions whose client never ended them are forgotten here, now and then.
    std::size_t forget_closed_at = 1024;
    const auto forget = [&](std::unordered_map<std::string, std::string>::iterator it) {
        const std::lock_guard<std::mutex> lock(sessions_mutex_);
        session_to_connection_.erase(it->first);
        return session_to_ref.erase(it);
    };

    while (!stop_) {
        std::vector<std::uint8_t> next_header_bytes(20);
        boost::asio::read(socket, boost::asio::buffer(next_header_bytes), ec);
        if (ec) {
            spdlog::info("chf: Diameter peer disconnected: {}", ec.message());
            return;
        }

        std::size_t next_offset = 0;
        std::uint32_t next_avps_length = 0;
        const auto next_header = decode_header(next_header_bytes, next_offset, next_avps_length);
        if (!next_header.has_value()) {
            spdlog::warn("chf: Diameter peer sent a malformed message header, closing connection");
            return;
        }

        std::vector<std::uint8_t> next_avps_bytes(next_avps_length);
        if (next_avps_length > 0) {
            boost::asio::read(socket, boost::asio::buffer(next_avps_bytes), ec);
            if (ec) {
                spdlog::warn("chf: Diameter connection closed before AVPs arrived: {}",
                             ec.message());
                return;
            }
        }

        // ADR-0447: a real RAA (Command-Code 258, R bit CLEAR -- an Answer, not a Request) answers
        // an RAR send_reauth_request sent earlier on this exact connection. Handled here, before
        // the generic "unsupported command" rejection below, because an RAA would otherwise match
        // neither `is_known_command` (RAR/RAA isn't in that list -- it's not a request CHF ever
        // receives unsolicited) nor the request-flag check, and the connection would be closed on
        // its own answer to CHF's own question.
        if (next_header->command_code == dictionary::Command::kReAuth &&
            (next_header->flags & CommandFlag::kRequest) == 0) {
            const auto raa_avps = decode_avps(next_avps_bytes);
            std::optional<std::int32_t> result_code;
            if (raa_avps.has_value()) {
                if (const auto* result_code_avp = find_avp(*raa_avps, dictionary::Avp::kResultCode);
                    result_code_avp != nullptr) {
                    result_code = decode_integer32(result_code_avp->data);
                }
            }
            {
                std::lock_guard<std::mutex> lock(peer_connection->result_mutex);
                // A real, valid "malformed RAA" outcome gets DIAMETER_UNABLE_TO_COMPLY rather than
                // being silently dropped -- send_reauth_request's own waiter must still wake up.
                peer_connection->pending_raa_result =
                    result_code.value_or(dictionary::ResultCode::kDiameterUnableToComply);
            }
            peer_connection->result_cv.notify_one();
            spdlog::info("chf: real RAA received (Result-Code={})", result_code.value_or(-1));
            continue;
        }

        // RFC 6733 5.5 and 5.4: a watchdog is answered at once, whatever the load; a peer that
        // disconnects gets its answer, and closes the connection itself.
        if ((next_header->command_code == dictionary::Command::kDeviceWatchdog ||
             next_header->command_code == dictionary::Command::kDisconnectPeer) &&
            (next_header->flags & CommandFlag::kRequest) != 0) {
            const auto answer = build_base_answer(*next_header, origin_host_, origin_realm_);
            {
                const std::lock_guard<std::mutex> write_lock(peer_connection->write_mutex);
                boost::asio::write(socket, boost::asio::buffer(answer), ec);
            }
            if (ec) {
                return;
            }
            if (next_header->command_code == dictionary::Command::kDisconnectPeer) {
                spdlog::info("chf: Diameter peer asks to disconnect");
            }
            continue;
        }

        const bool is_known_command =
            next_header->command_code == dictionary::Command::kCreditControl ||
            next_header->command_code == dictionary::Command::kAccounting ||
            next_header->command_code == dictionary::Command::kSpendingLimit ||
            next_header->command_code == dictionary::Command::kSessionTermination;
        if (!is_known_command || (next_header->flags & CommandFlag::kRequest) == 0) {
            // Stage 3/4 scope (ADR-0059/ADR-0060): only real CCR-I/U/T (Gy), ACR (Rf, Event/
            // Start/Interim/Stop), and SLR/STR (Sy) are handled -- any other real Diameter command
            // closes the connection with a warning, same disclosed-gap pattern Stage 2 already used
            // for "first message not CER".
            spdlog::warn("chf: Diameter peer sent an unsupported message (command_code={}, "
                         "flags={:#x}) -- closing connection (only real CCR/ACR/SLR/STR are "
                         "handled)",
                         next_header->command_code,
                         next_header->flags);
            return;
        }

        // P15 (ADR-0285): the Diameter front door's TPS ceiling. Checked once the message is known
        // to be a supported request -- an unsupported command is a peer error, not load -- and
        // before the AVPs are decoded and the charging engine is entered, because shedding is only
        // protective if it is cheaper than serving.
        if (auto* limiter = rate_limit_.load(std::memory_order_acquire);
            limiter != nullptr && !limiter->try_acquire()) {
            // ADR-0291: DIAMETER_TOO_BUSY (3004), the real transient-failure code for overload --
            // a peer backs off and may fail over, rather than treating the request as permanently
            // rejected. ADR-0285 shipped kDiameterUnableToComply (5012) instead because the value
            // could not be verified from material believed to be in hand; it is in fact at
            // simulators/reference/freeDiameter/include/libfdproto.h:1860, the same vendored
            // reference every other Result-Code in this project's dictionary already cites.
            spdlog::warn("chf: Diameter request shed at the configured TPS ceiling "
                         "(command_code={})",
                         next_header->command_code);
            std::vector<std::uint8_t> busy_avps_bytes;
            Avp busy_result;
            busy_result.code = dictionary::Avp::kResultCode;
            busy_result.flags = AvpFlag::kMandatory;
            busy_result.data = encode_integer32(dictionary::ResultCode::kDiameterTooBusy);
            encode_avp(busy_avps_bytes, busy_result);

            Header busy_header{};
            busy_header.command_code = next_header->command_code;
            busy_header.application_id = next_header->application_id;
            busy_header.hop_by_hop_id = next_header->hop_by_hop_id; // echoed, as every answer does
            busy_header.end_to_end_id = next_header->end_to_end_id;
            auto busy =
                encode_header(busy_header, static_cast<std::uint32_t>(busy_avps_bytes.size()));
            busy.insert(busy.end(), busy_avps_bytes.begin(), busy_avps_bytes.end());
            boost::asio::write(socket, boost::asio::buffer(busy), ec);
            if (ec) {
                return;
            }
            continue;
        }

        const auto next_avps = decode_avps(next_avps_bytes);
        if (!next_avps.has_value()) {
            spdlog::warn("chf: Diameter command_code={} had malformed AVPs, closing connection",
                         next_header->command_code);
            return;
        }

        if (next_header->command_code == dictionary::Command::kAccounting) {
            // ADR-0488: the CHF IRI-POI sees every ACR as received (TS 33.128 7.19.3.9).
            AcrObserver observer;
            {
                const std::lock_guard<std::mutex> lock(acr_observer_mutex_);
                observer = acr_observer_;
            }
            if (observer) {
                std::vector<std::uint8_t> message = next_header_bytes;
                message.insert(message.end(), next_avps_bytes.begin(), next_avps_bytes.end());
                observer(message, *next_avps);
            }
            // P4.5/ADR-0059 Stage 4 (Rf half): real ACR dispatched onto
            // Nchf_OfflineOnlyCharging's own real Create/Update/Release (offline_charging_data_
            // store) -- no rating engine involved (Nchf_OfflineOnlyCharging never had one, see
            // main.cpp's own header), so unlike CCR there is no chf::charge_one_usage call here.
            const auto acr = decode_acr(*next_avps);
            if (!acr.has_value()) {
                spdlog::warn("chf: Diameter ACR missing a mandatory AVP (Session-Id/"
                             "Accounting-Record-Type/Accounting-Record-Number)");
                std::string best_effort_session_id;
                if (const auto* sid = find_avp(*next_avps, dictionary::Avp::kSessionId);
                    sid != nullptr) {
                    best_effort_session_id = decode_octet_string(sid->data).value_or("");
                }
                const auto aca = build_aca(*next_header,
                                           origin_host_,
                                           origin_realm_,
                                           best_effort_session_id,
                                           0,
                                           0,
                                           dictionary::ResultCode::kDiameterMissingAvp);
                boost::asio::write(socket, boost::asio::buffer(aca), ec);
                if (ec) {
                    spdlog::warn("chf: failed to send ACA: {}", ec.message());
                    return;
                }
                continue;
            }

            spdlog::info("chf: real ACR received (Session-Id={}, Accounting-Record-Type={}, "
                         "Accounting-Record-Number={})",
                         acr->session_id,
                         acr->accounting_record_type,
                         acr->accounting_record_number);

            std::int32_t result_code = dictionary::ResultCode::kDiameterSuccess;
            using dictionary::BaseAccounting::AccountingRecordType::kEvent;
            using dictionary::BaseAccounting::AccountingRecordType::kInterim;
            using dictionary::BaseAccounting::AccountingRecordType::kStart;
            using dictionary::BaseAccounting::AccountingRecordType::kStop;

            if (acr->accounting_record_type == kStart) {
                offline_session_to_ref[acr->session_id] = offline_charging_data_store_.create();
                if (acr_start_counter_ != nullptr) {
                    acr_start_counter_->Add(1);
                }
            } else if (acr->accounting_record_type == kEvent) {
                // Real RFC 6733 semantics: EVENT_RECORD is a single, self-contained accounting
                // event, not part of a Start/Interim/Stop session -- create then immediately
                // release, matching Nchf_OfflineOnlyCharging's own Create/Release pair rather
                // than leaving a session open with nothing to ever close it.
                const auto ref = offline_charging_data_store_.create();
                offline_charging_data_store_.release(ref);
                if (acr_event_counter_ != nullptr) {
                    acr_event_counter_->Add(1);
                }
            } else if (acr->accounting_record_type == kInterim) {
                const auto it = offline_session_to_ref.find(acr->session_id);
                if (it == offline_session_to_ref.end() ||
                    !offline_charging_data_store_.is_active(it->second)) {
                    spdlog::warn("chf: Diameter ACR (INTERIM_RECORD) for unknown Session-Id={}",
                                 acr->session_id);
                    result_code = dictionary::ResultCode::kDiameterUnknownSessionId;
                } else if (acr_interim_counter_ != nullptr) {
                    acr_interim_counter_->Add(1);
                }
            } else if (acr->accounting_record_type == kStop) {
                const auto it = offline_session_to_ref.find(acr->session_id);
                if (it == offline_session_to_ref.end() ||
                    !offline_charging_data_store_.release(it->second)) {
                    spdlog::warn("chf: Diameter ACR (STOP_RECORD) for unknown Session-Id={}",
                                 acr->session_id);
                    result_code = dictionary::ResultCode::kDiameterUnknownSessionId;
                } else {
                    offline_session_to_ref.erase(it);
                    if (acr_stop_counter_ != nullptr) {
                        acr_stop_counter_->Add(1);
                    }
                }
            } else {
                spdlog::warn("chf: Diameter ACR with unrecognized Accounting-Record-Type={}",
                             acr->accounting_record_type);
                result_code = dictionary::ResultCode::kDiameterUnableToComply;
            }

            const auto aca = build_aca(*next_header,
                                       origin_host_,
                                       origin_realm_,
                                       acr->session_id,
                                       acr->accounting_record_type,
                                       acr->accounting_record_number,
                                       result_code);
            boost::asio::write(socket, boost::asio::buffer(aca), ec);
            if (ec) {
                spdlog::warn("chf: failed to send ACA: {}", ec.message());
                return;
            }
            continue;
        }

        if (next_header->command_code == dictionary::Command::kSpendingLimit) {
            // P4.5/ADR-0059 Stage 4 (Sy half): real SLR dispatched onto
            // Nchf_SpendingLimitControl's own real Subscribe/Update (spending_limit_store_) and
            // chf::build_spending_limit_status (charging_engine.hpp) -- the same single-code-path
            // property Gy/Rf already established, applied to Sy.
            const auto slr = decode_slr(*next_avps);
            if (!slr.has_value()) {
                spdlog::warn("chf: Diameter SLR missing a mandatory AVP (Session-Id/"
                             "SL-Request-Type)");
                std::string best_effort_session_id;
                if (const auto* sid = find_avp(*next_avps, dictionary::Avp::kSessionId);
                    sid != nullptr) {
                    best_effort_session_id = decode_octet_string(sid->data).value_or("");
                }
                const auto sla = build_sla(*next_header,
                                           origin_host_,
                                           origin_realm_,
                                           best_effort_session_id,
                                           dictionary::ResultCode::kDiameterMissingAvp,
                                           {});
                boost::asio::write(socket, boost::asio::buffer(sla), ec);
                if (ec) {
                    spdlog::warn("chf: failed to send SLA: {}", ec.message());
                    return;
                }
                continue;
            }

            spdlog::info("chf: real SLR received (Session-Id={}, SL-Request-Type={}, SUPI={}, "
                         "{} Policy-Counter-Identifier(s))",
                         slr->session_id,
                         slr->sl_request_type,
                         slr->supi.empty() ? "?" : slr->supi,
                         slr->policy_counter_ids.size());

            sbi_gen::SpendingLimitContext context{};
            if (!slr->supi.empty()) {
                context.supi = slr->supi;
            }
            if (!slr->policy_counter_ids.empty()) {
                context.policyCounterIds = slr->policy_counter_ids;
            }

            std::int32_t result_code = dictionary::ResultCode::kDiameterSuccess;
            std::vector<std::pair<std::string, std::string>> policy_counter_status;
            const auto status =
                chf::build_spending_limit_status(context, policy_counter_config_store_);
            if (status.statusInfos.has_value() && status.statusInfos->is_object()) {
                for (const auto& [counter_id, info] : status.statusInfos->items()) {
                    policy_counter_status.emplace_back(
                        counter_id, info.value("currentStatus", std::string("unknown")));
                }
            }

            if (slr->sl_request_type == dictionary::Sy::SlRequestType::kInitial) {
                sl_session_to_id[slr->session_id] = spending_limit_store_.create(context);
                if (slr_initial_counter_ != nullptr) {
                    slr_initial_counter_->Add(1);
                }
            } else if (slr->sl_request_type == dictionary::Sy::SlRequestType::kIntermediate) {
                const auto it = sl_session_to_id.find(slr->session_id);
                if (it == sl_session_to_id.end() ||
                    !spending_limit_store_.update(it->second, context)) {
                    spdlog::warn("chf: Diameter SLR (INTERMEDIATE_REQUEST) for unknown "
                                 "Session-Id={}",
                                 slr->session_id);
                    result_code = dictionary::ResultCode::kDiameterUnknownSessionId;
                } else if (slr_intermediate_counter_ != nullptr) {
                    slr_intermediate_counter_->Add(1);
                }
            } else {
                spdlog::warn("chf: Diameter SLR with unrecognized SL-Request-Type={}",
                             slr->sl_request_type);
                result_code = dictionary::ResultCode::kDiameterUnableToComply;
            }

            const auto sla = build_sla(*next_header,
                                       origin_host_,
                                       origin_realm_,
                                       slr->session_id,
                                       result_code,
                                       result_code == dictionary::ResultCode::kDiameterSuccess
                                           ? policy_counter_status
                                           : std::vector<std::pair<std::string, std::string>>{});
            boost::asio::write(socket, boost::asio::buffer(sla), ec);
            if (ec) {
                spdlog::warn("chf: failed to send SLA: {}", ec.message());
                return;
            }
            continue;
        }

        if (next_header->command_code == dictionary::Command::kSessionTermination) {
            // P4.5/ADR-0059 Stage 4 (Sy half): real STR (TS 29.219's own real Final Spending
            // Limit Report Request, §4.5.3.1) dispatched onto Nchf_SpendingLimitControl's own
            // real Unsubscribe (spending_limit_store_.remove).
            const auto str = decode_str(*next_avps);
            if (!str.has_value()) {
                spdlog::warn("chf: Diameter STR missing a mandatory AVP (Session-Id/"
                             "Termination-Cause)");
                std::string best_effort_session_id;
                if (const auto* sid = find_avp(*next_avps, dictionary::Avp::kSessionId);
                    sid != nullptr) {
                    best_effort_session_id = decode_octet_string(sid->data).value_or("");
                }
                const auto sta = build_sta(*next_header,
                                           origin_host_,
                                           origin_realm_,
                                           best_effort_session_id,
                                           dictionary::ResultCode::kDiameterMissingAvp);
                boost::asio::write(socket, boost::asio::buffer(sta), ec);
                if (ec) {
                    spdlog::warn("chf: failed to send STA: {}", ec.message());
                    return;
                }
                continue;
            }

            spdlog::info("chf: real STR received (Session-Id={}, Termination-Cause={})",
                         str->session_id,
                         str->termination_cause);

            std::int32_t result_code = dictionary::ResultCode::kDiameterSuccess;
            const auto it = sl_session_to_id.find(str->session_id);
            if (it == sl_session_to_id.end() || !spending_limit_store_.remove(it->second)) {
                spdlog::warn("chf: Diameter STR for unknown Session-Id={}", str->session_id);
                result_code = dictionary::ResultCode::kDiameterUnknownSessionId;
            } else {
                sl_session_to_id.erase(it);
                if (str_counter_ != nullptr) {
                    str_counter_->Add(1);
                }
            }

            const auto sta =
                build_sta(*next_header, origin_host_, origin_realm_, str->session_id, result_code);
            boost::asio::write(socket, boost::asio::buffer(sta), ec);
            if (ec) {
                spdlog::warn("chf: failed to send STA: {}", ec.message());
                return;
            }
            continue;
        }

        const auto ccr = decode_ccr(*next_avps);
        if (!ccr.has_value()) {
            spdlog::warn("chf: Diameter CCR missing a mandatory AVP (Session-Id/CC-Request-Type/"
                         "CC-Request-Number)");
            // Best-effort echo: a real Session-Id may still be present even if CC-Request-Type/
            // Number are not (or vice versa) -- send back whatever can be recovered rather than
            // nothing, same "answer every request" real Diameter peer expectation the loop's other
            // error paths follow.
            std::string best_effort_session_id;
            if (const auto* sid = find_avp(*next_avps, dictionary::Avp::kSessionId);
                sid != nullptr) {
                best_effort_session_id = decode_octet_string(sid->data).value_or("");
            }
            const auto cca = build_cca(*next_header,
                                       origin_host_,
                                       origin_realm_,
                                       best_effort_session_id,
                                       0,
                                       0,
                                       dictionary::ResultCode::kDiameterMissingAvp,
                                       {});
            boost::asio::write(socket, boost::asio::buffer(cca), ec);
            continue;
        }

        spdlog::info("chf: real CCR received (Session-Id={}, CC-Request-Type={}, "
                     "CC-Request-Number={}, SUPI={})",
                     ccr->session_id,
                     ccr->cc_request_type,
                     ccr->cc_request_number,
                     ccr->supi.empty() ? "?" : ccr->supi);

        // ADR-0839: an IMS node's CCR (Service-Context-Id ...32260@3gpp.org) is Ro: priced as its
        // own protocol, and its CDRs carry the IMS charging information.
        const bool ro = chf::is_ims_service_context(ccr->service_context_id);
        const std::string node_name = ro ? "Diameter-Ro" : "Diameter-Gy";
        const auto attributes = ro ? chf::ro_attributes(*next_avps, ccr->supi)
                                   : chf::gy_attributes(*next_avps, ccr->supi);

        if (ccr->cc_request_type == dictionary::Dcc::CcRequestType::kInitial) {
            if (session_to_ref.size() >= forget_closed_at) {
                for (auto it = session_to_ref.begin(); it != session_to_ref.end();) {
                    it = charging_data_store_.is_active(it->second) ? std::next(it) : forget(it);
                }
                forget_closed_at = std::max<std::size_t>(1024, 2 * session_to_ref.size());
            }
            const auto ref = charging_data_store_.create(ccr->supi);
            credit_sessions_.open(ref,
                                  {.node = node_name,
                                   .charging_information_type = ro ? "IMS" : "",
                                   .attributes = attributes,
                                   .sequence = ccr->cc_request_number});
            session_to_ref[ccr->session_id] = ref;
            // ADR-0447: registers this session against THIS connection's own PeerConnection, so a
            // later send_reauth_request(ccr->session_id) can find the right live socket.
            {
                std::lock_guard<std::mutex> lock(sessions_mutex_);
                session_to_connection_[ccr->session_id] = peer_connection;
            }
            if (ccr_initial_counter_ != nullptr) {
                ccr_initial_counter_->Add(1);
            }

            std::vector<std::pair<std::uint32_t, std::optional<sbi_gen::GrantedUnit>>> granted;
            std::map<std::uint32_t, std::int32_t> refused;  // ADR-0839: rating group, Result-Code
            std::map<std::uint32_t, std::int64_t> validity; // ADR-0955: rating group, seconds
            std::int64_t longest_validity = 0;
            for (const auto& mscc : ccr->mscc) {
                sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging usage{};
                usage.ratingGroup = mscc.rating_group;
                add_requested_time(usage, mscc); // ADR-0839
                // The single, shared code path -- identical to Nchf_ConvergedCharging's own HTTP
                // Create handler (main.cpp), per CHARGING_PROMPT.md's explicit P4.5 requirement.
                const auto charged =
                    chf::charge_one_usage(catalog_client,
                                          balance_client,
                                          cdr_writer_,
                                          rating_decision_store_,
                                          charging_data_store_,
                                          grant_counter_,
                                          reserve_rejected_counter_,
                                          ref,
                                          "Create",
                                          ccr->supi,
                                          node_name,
                                          // Real, disclosed: same reasoning as cap_server.cpp's
                                          // own call site -- "Diameter-Gy" is a protocol-identity
                                          // label, not a real TS 32.298 NetworkFunctionality
                                          // value, so this call path's own asn1_cdr blob is
                                          // already empty regardless of this field's value.
                                          "",
                                          static_cast<std::int64_t>(ccr->cc_request_number),
                                          usage,
                                          // AI quota sizing and the feature store are N40-only
                                          // today; passed explicitly rather than defaulted so the
                                          // attributes argument lands in the right position.
                                          nullptr,
                                          nullptr,
                                          std::nullopt,
                                          // ADR-0346: every AVP the peer sent, as scopable
                                          // attributes. Without this a Gy session could only ever
                                          // match an unscoped offering, so 4G voice, data, SMS and
                                          // content were unproductisable.
                                          attributes,
                                          &catalog_snapshot_);
                granted.emplace_back(mscc.rating_group,
                                     charged.reserved ? charged.rating.grant : std::nullopt);
                if (granted.back().second.has_value()) {
                    const auto valid = charged.rating.validityTimeSec.value_or(
                        credit_sessions_.validity().count());
                    validity[mscc.rating_group] = valid;
                    longest_validity = std::max<std::int64_t>(longest_validity, valid);
                }
                if (charged.balance_refused) {
                    refused[mscc.rating_group] = // ADR-0839, ADR-0876
                        charged.service_denied
                            ? dictionary::ResultCode::kDiameterEndUserServiceDenied
                            : dictionary::ResultCode::kDiameterCreditLimitReached;
                }
            }
            credit_sessions_.refresh(ref, ccr->cc_request_number, longest_validity);
            const auto cca = build_cca(*next_header,
                                       origin_host_,
                                       origin_realm_,
                                       ccr->session_id,
                                       ccr->cc_request_type,
                                       ccr->cc_request_number,
                                       dictionary::ResultCode::kDiameterSuccess,
                                       granted,
                                       refused,
                                       validity);
            boost::asio::write(socket, boost::asio::buffer(cca), ec);
        } else if (ccr->cc_request_type == dictionary::Dcc::CcRequestType::kUpdate) {
            auto it = session_to_ref.find(ccr->session_id);
            if (it != session_to_ref.end() &&
                !credit_sessions_.refresh(it->second, ccr->cc_request_number)) {
                forget(it); // ADR-0955: closed, its time was over
                it = session_to_ref.end();
            }
            if (it == session_to_ref.end()) {
                spdlog::warn("chf: Diameter CCR-Update for unknown Session-Id={}", ccr->session_id);
                const auto cca = build_cca(*next_header,
                                           origin_host_,
                                           origin_realm_,
                                           ccr->session_id,
                                           ccr->cc_request_type,
                                           ccr->cc_request_number,
                                           dictionary::ResultCode::kDiameterUnknownSessionId,
                                           {});
                boost::asio::write(socket, boost::asio::buffer(cca), ec);
                continue;
            }
            const auto& ref = it->second;
            const auto supi = charging_data_store_.get_supi(ref).value_or(ccr->supi);
            if (ccr_update_counter_ != nullptr) {
                ccr_update_counter_->Add(1);
            }

            chf::UsedUnits interval;
            for (const auto& mscc : ccr->mscc) {
                add_reported(interval, mscc);
            }
            credit_sessions_.usage().add_interval(ref, ccr->cc_request_number, interval);

            std::vector<std::pair<std::uint32_t, std::optional<sbi_gen::GrantedUnit>>> granted;
            std::map<std::uint32_t, std::int32_t> refused;  // ADR-0839: rating group, Result-Code
            std::map<std::uint32_t, std::int64_t> validity; // ADR-0955: rating group, seconds
            std::int64_t longest_validity = 0;
            for (const auto& mscc : ccr->mscc) {
                sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging usage{};
                usage.ratingGroup = mscc.rating_group;
                if (mscc.used_total_octets.has_value() || mscc.used_time_s.has_value()) {
                    sbi_gen::UsedUnitContainer_Nchf_ConvergedCharging used{};
                    if (mscc.used_total_octets.has_value()) {
                        used.totalVolume = static_cast<std::int64_t>(*mscc.used_total_octets);
                    }
                    if (mscc.used_time_s.has_value()) {
                        used.time = *mscc.used_time_s; // ADR-0839
                    }
                    // Real, disclosed mapping: RFC 4006 has no per-container sequence-number AVP
                    // equivalent to TS 32.291's localSequenceNumber -- CC-Request-Number (this
                    // session's own real Diameter monotonic counter) is the closest real
                    // available value, not fabricated.
                    used.localSequenceNumber = static_cast<std::int64_t>(ccr->cc_request_number);
                    usage.usedUnitContainer =
                        std::vector<sbi_gen::UsedUnitContainer_Nchf_ConvergedCharging>{used};
                }
                add_requested_time(usage, mscc); // ADR-0839
                const auto charged =
                    chf::charge_one_usage(catalog_client,
                                          balance_client,
                                          cdr_writer_,
                                          rating_decision_store_,
                                          charging_data_store_,
                                          grant_counter_,
                                          reserve_rejected_counter_,
                                          ref,
                                          "Update",
                                          supi,
                                          node_name,
                                          "", // real, disclosed -- see the Create call site's own
                                              // comment above.
                                          static_cast<std::int64_t>(ccr->cc_request_number),
                                          usage,
                                          // AI quota sizing and the feature store are N40-only
                                          // today; passed explicitly rather than defaulted so the
                                          // attributes argument lands in the right position.
                                          nullptr,
                                          nullptr,
                                          std::nullopt,
                                          // ADR-0346: every AVP the peer sent, as scopable
                                          // attributes. Without this a Gy session could only ever
                                          // match an unscoped offering, so 4G voice, data, SMS and
                                          // content were unproductisable.
                                          attributes,
                                          &catalog_snapshot_,
                                          std::nullopt,
                                          /*used_is_interval=*/true);
                granted.emplace_back(mscc.rating_group,
                                     charged.reserved ? charged.rating.grant : std::nullopt);
                if (granted.back().second.has_value()) {
                    const auto valid = charged.rating.validityTimeSec.value_or(
                        credit_sessions_.validity().count());
                    validity[mscc.rating_group] = valid;
                    longest_validity = std::max<std::int64_t>(longest_validity, valid);
                }
                if (charged.balance_refused) {
                    refused[mscc.rating_group] = // ADR-0839, ADR-0876
                        charged.service_denied
                            ? dictionary::ResultCode::kDiameterEndUserServiceDenied
                            : dictionary::ResultCode::kDiameterCreditLimitReached;
                }
            }
            credit_sessions_.refresh(ref, ccr->cc_request_number, longest_validity);
            const auto cca = build_cca(*next_header,
                                       origin_host_,
                                       origin_realm_,
                                       ccr->session_id,
                                       ccr->cc_request_type,
                                       ccr->cc_request_number,
                                       dictionary::ResultCode::kDiameterSuccess,
                                       granted,
                                       refused,
                                       validity);
            boost::asio::write(socket, boost::asio::buffer(cca), ec);
        } else if (ccr->cc_request_type == dictionary::Dcc::CcRequestType::kTermination) {
            auto it = session_to_ref.find(ccr->session_id);
            if (it != session_to_ref.end() &&
                !credit_sessions_.claim(it->second, /*expired_only=*/false)) {
                forget(it); // ADR-0955: closed, its time was over
                it = session_to_ref.end();
            }
            if (it == session_to_ref.end()) {
                spdlog::warn("chf: Diameter CCR-Termination for unknown Session-Id={}",
                             ccr->session_id);
                const auto cca = build_cca(*next_header,
                                           origin_host_,
                                           origin_realm_,
                                           ccr->session_id,
                                           ccr->cc_request_type,
                                           ccr->cc_request_number,
                                           dictionary::ResultCode::kDiameterUnknownSessionId,
                                           {});
                boost::asio::write(socket, boost::asio::buffer(cca), ec);
                continue;
            }
            const auto ref = it->second;

            // RFC 4006's CCR-Termination reports the final usage and asks for no new units: the
            // session is settled on all that its requests reported (Gy octets, Ro seconds), as
            // Nchf_ConvergedCharging_Release does.
            chf::UsedUnits last_used;
            for (const auto& mscc : ccr->mscc) {
                add_reported(last_used, mscc);
            }
            credit_sessions_.usage().add_interval(ref, ccr->cc_request_number, last_used);
            const auto used = credit_sessions_.usage().total(ref);
            const auto grants = charging_data_store_.get_grants(ref);
            // ADR-0192: CdrWriter::write() catches every real Doris error surface internally and
            // logs a warning -- it never throws, so no try/catch is needed here (unlike the
            // pre-migration version; see ADR-0192).
            chf::CdrRecord cdr{};
            cdr.charging_data_ref = ref;
            cdr.invocation_sequence_number = static_cast<std::int64_t>(ccr->cc_request_number);
            cdr.service_type = "ConvergedCharging";
            cdr.operation = "Release";
            cdr.subscriber_identifier = charging_data_store_.get_supi(ref).value_or("");
            cdr.nf_consumer_node_functionality = node_name;
            if (ro) { // ADR-0839: as charge_one_usage does for the Initial and the Updates
                cdr.charging_information_type = "IMS";
                if (const auto p = attributes.find("_chargingInformationPayload");
                    p != attributes.end()) {
                    cdr.service_charging_information = p->dump();
                }
            }
            // ADR-0853: as on Nchf: the rating group when there was one.
            for (const auto& mscc : ccr->mscc) {
                if (cdr.rating_group.has_value() && *cdr.rating_group != mscc.rating_group) {
                    cdr.rating_group.reset();
                    break;
                }
                cdr.rating_group = mscc.rating_group;
            }
            chf::set_serving_network(cdr, attributes);
            // Real, disclosed fallback (not the HTTP path's behavior): RFC 4006 carries an
            // Event-Timestamp AVP, but this build's CCR decoding does not extract one, so there
            // is no consumer-supplied event time to record here and write time is used instead.
            // The SBI path records the real TS 32.291 invocationTimeStamp -- see
            // write_converged_charging_cdr's own header comment.
            cdr.invocation_time_stamp =
                std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            const auto debit =
                chf::settle_credit_session(balance_client,
                                           charging_data_store_,
                                           cdr_writer_,
                                           rating_decision_store_,
                                           chf::settlement_parts(grants, used), // ADR-0890
                                           used,
                                           node_name + " CCR-Termination " + ref,
                                           std::move(cdr));
            spdlog::info("chf: {} CCR-T finalize for {} -- reserved {}, debiting {} (used {} "
                         "of {} octets, {} of {} s)",
                         ro ? "Ro" : "Gy",
                         ref,
                         grants.total.reserved,
                         debit,
                         used.volume,
                         grants.total.granted_volume,
                         used.time,
                         grants.total.granted_time);
            credit_sessions_.usage().erase(ref);
            credit_sessions_.closed(ref);
            forget(it); // ADR-0447: nor can a RAR go to it any more
            if (ccr_termination_counter_ != nullptr) {
                ccr_termination_counter_->Add(1);
            }

            const auto cca = build_cca(*next_header,
                                       origin_host_,
                                       origin_realm_,
                                       ccr->session_id,
                                       ccr->cc_request_type,
                                       ccr->cc_request_number,
                                       dictionary::ResultCode::kDiameterSuccess,
                                       {});
            boost::asio::write(socket, boost::asio::buffer(cca), ec);
        } else {
            // CC-Request-Type EVENT_REQUEST (4) or any other value: real, disclosed gap -- this
            // Stage's scope (task-tracked, ADR-0060) is CCR-I/U/T only, mirroring
            // Nchf_ConvergedCharging's own Create/Update/Release shape. Event-based (one-shot,
            // sessionless) credit-control has no HTTP-path analogue in this codebase to share a
            // code path with, so it is not implemented here rather than given a fabricated one.
            spdlog::warn("chf: Diameter CCR with unsupported CC-Request-Type={} (only "
                         "INITIAL/UPDATE/TERMINATION are handled, ADR-0060 Stage 3)",
                         ccr->cc_request_type);
            const auto cca = build_cca(*next_header,
                                       origin_host_,
                                       origin_realm_,
                                       ccr->session_id,
                                       ccr->cc_request_type,
                                       ccr->cc_request_number,
                                       dictionary::ResultCode::kDiameterUnableToComply,
                                       {});
            boost::asio::write(socket, boost::asio::buffer(cca), ec);
        }

        if (ec) {
            spdlog::warn("chf: failed to send CCA: {}", ec.message());
            return;
        }
    }
}

} // namespace chf
