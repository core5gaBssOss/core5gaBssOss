#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "ike_core/eap5g.hpp"

// The NGAP messages of a gateway for non-3GPP access: TS 38.413 as TS 29.413 V19.0.0 limits it.
// Encoding and decoding only.
namespace non3gpp {

using Bytes = std::vector<std::uint8_t>;

struct Snssai {
    std::uint8_t sst = 0;
    std::optional<std::array<std::uint8_t, 3>> sd;
    bool operator==(const Snssai&) const = default;
};
std::array<std::uint8_t, 3> plmn_octets(const std::string& mcc, const std::string& mnc);

struct Node {
    bool trusted = false; // a TNGF, else an N3IWF
    std::array<std::uint8_t, 3> plmn{};
    std::uint32_t id = 0; // 16 bits of an N3IWF, 32 bits of a TNGF
    std::string name;
    struct Area {
        std::array<std::uint8_t, 3> tac{};
        std::vector<Snssai> slices;
    };
    std::vector<Area> areas; // in `plmn`
};

// Where the phone is: its address at the gateway, and the access point in trusted access.
struct Location {
    std::uint32_t ip = 0; // host order
    std::uint16_t port = 0;
    Bytes tnap_id;
};

struct Tunnel {
    std::uint32_t ip = 0, teid = 0;
};
struct Flow {
    std::uint8_t qfi = 0;
    ike::eap::QosInfo::Characteristics qos;
};
struct SessionRequest { // set up or modify
    std::uint8_t id = 0;
    Bytes nas;
    std::optional<Tunnel> uplink; // of the UPF
    std::vector<Flow> flows;
    std::vector<std::uint8_t> flows_to_release;
};
struct AmfInfo {
    std::string name;
    std::vector<Bytes> guamis; // six octets each, as in TS 24.502 9.2.1
    struct Plmn {
        std::array<std::uint8_t, 3> plmn{};
        std::vector<Snssai> slices;
    };
    std::vector<Plmn> plmns;
    long capacity = 0;
};

struct Downlink {
    enum class Kind {
        SetupAccepted,
        SetupRefused,
        Nas,
        ContextSetup,
        SessionSetup,
        SessionModify,
        SessionRelease,
        ContextRelease,
        ErrorIndication,
        Other,
    };
    Kind kind = Kind::Other;
    long procedure = -1;
    std::uint64_t amf_ue_id = 0;
    std::optional<std::uint32_t> ran_ue_id;
    Bytes nas;
    Bytes key; // K_N3IWF or K_TNGF
    std::vector<SessionRequest> sessions;
    std::vector<std::uint8_t> released_sessions;
    AmfInfo amf;
    std::string cause; // for the log
};
std::optional<Downlink> decode_downlink(const Bytes& pdu);

struct Cause { // the ones that this gateway gives, CauseRadioNetwork
    static constexpr long kUnspecified = 0;
    static constexpr long kReleaseByGateway = 3;
    static constexpr long kConnectionLost = 21;
    static constexpr long kResourcesNotAvailable = 22;
    static constexpr long kAccessProcedureFailed = 24;
    static constexpr long kUnknownSession = 26;
};

Bytes ng_setup_request(const Node& node);
// `cause` is the value of TS 24.502 9.2.2. `guami` names the AMF set that the phone knows.
Bytes initial_ue_message(const Node& node,
                         std::uint32_t ran_ue_id,
                         const Bytes& nas,
                         const Location& location,
                         std::uint8_t cause,
                         const std::optional<Bytes>& selected_plmn,
                         const std::optional<Bytes>& guami);
struct Ids {
    std::uint64_t amf = 0;
    std::uint32_t ran = 0;
};
Bytes uplink_nas_transport(const Node& node, Ids ids, const Bytes& nas, const Location& location);

struct SessionResult {
    std::uint8_t id = 0;
    std::optional<Tunnel> downlink; // ours; without it the session failed
    std::vector<std::uint8_t> flows, failed_flows;
    long cause = Cause::kUnspecified;
};
Bytes context_setup_response(Ids ids, const std::vector<SessionResult>& sessions);
Bytes context_setup_failure(Ids ids, long cause);
Bytes session_setup_response(Ids ids, const std::vector<SessionResult>& sessions);
Bytes session_modify_response(Ids ids, const std::vector<SessionResult>& sessions);
Bytes session_release_response(Ids ids, const std::vector<std::uint8_t>& sessions);
Bytes context_release_request(Ids ids, const std::vector<std::uint8_t>& sessions, long cause);
Bytes context_release_complete(Ids ids, const std::vector<std::uint8_t>& sessions);
Bytes error_indication(std::optional<std::uint64_t> amf_ue_id,
                       std::optional<std::uint32_t> ran_ue_id,
                       long cause);

} // namespace non3gpp
