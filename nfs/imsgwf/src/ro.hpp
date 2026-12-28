#pragma once

// ADR-0841: the Ro messages of the IMS-GWF (TS 32.260 V19.3.0 4.3 and 5.3.2.2, SCUR), encoded
// and decoded without sockets. Diameter base (RFC 6733) for CER/CEA and DWR/DWA, Credit-Control
// (RFC 4006, application 4) for CCR/CCA with the TS 32.299 V19.0.0 IMS-Information.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "diameter_core/avp.hpp"
#include "diameter_core/header.hpp"

namespace imsgwf {

struct Peer { // this node, as it introduces itself (RFC 6733 5.3)
    std::string origin_host;
    std::string origin_realm;
    std::string destination_realm;
    std::uint32_t host_ipv4 = 0; // host order
};

struct Message {
    diameter_core::Header header;
    std::vector<diameter_core::Avp> avps;
};

std::vector<std::uint8_t> encode(const Message& message);
// One whole message at the front of `bytes`; nullopt if it is malformed or not all there.
std::optional<Message> decode(const std::vector<std::uint8_t>& bytes);

Message capabilities_exchange(const Peer& self, std::uint32_t hop, std::uint32_t end_to_end);
Message device_watchdog(const Peer& self, std::uint32_t hop, std::uint32_t end_to_end);
// The answer to a request the CHF sent (DWR, or anything else: 3001 COMMAND_UNSUPPORTED).
Message answer_to(const Message& request, const Peer& self);

struct ChargingRequest { // one CCR of a call's Credit-Control session
    std::string session_id;
    std::string resource;  // over Nchf (ADR-0904): the URI of the CHF's answer to the first request
    std::string call_id;   // of the SIP dialog; Nchf only
    std::int32_t type = 0; // CcRequestType
    std::uint32_t number = 0;
    std::string imsi;
    std::string served_user; // SIP or tel URI
    bool originating = true;
    std::string calling_party;
    std::string called_party;
    std::string icid;
    // An access-net-spec of P-Access-Network-Info, e.g. "3GPP-NR-FDD"; empty: not sent. The IMS-GWF
    // itself does not fill it yet (ADR-0856).
    std::string access_network;
    std::uint32_t rating_group = 0;
    std::optional<std::uint32_t> requested_s; // Requested-Service-Unit CC-Time
    std::optional<std::uint32_t> used_s;
};
Message credit_control(const Peer& self,
                       const ChargingRequest& request,
                       std::uint32_t hop,
                       std::uint32_t end_to_end);

struct ChargingAnswer {
    std::int32_t result = 0;      // Result-Code of the command
    std::int32_t unit_result = 0; // of the MSCC of the rating group; 0 if none
    std::optional<std::uint32_t> granted_s;
    std::uint32_t validity_s = 0; // Validity-Time: the units are valid for this long; 0 = no end
    bool final_units = false;     // Final-Unit-Indication: no more units after these
    std::string resource;         // Nchf only: where the next requests of the call go
};
std::optional<ChargingAnswer> charging_answer(const Message& answer, std::uint32_t rating_group);

std::optional<std::int32_t> result_code(const Message& answer);

} // namespace imsgwf
