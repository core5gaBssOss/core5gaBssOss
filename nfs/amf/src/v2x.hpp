#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

struct ConcreteProtocolIE_Container; // asn1c

// ADR-0976: V2X communication over PC5, from car to car (TS 23.287 6.5). The core only authorizes
// it: the gNB hears what the UE may do.
namespace amf {

// Of the 5GMM capability (TS 24.501 9.11.3.1, octet 4): V2X over which radio on PC5.
struct Pc5Radio {
    bool lte = false; // V2XCEPC5
    bool nr = false;  // V2XCNPC5
};

// The V2xContext of the UE (TS29518_Namf_Communication.yaml) from its V2xSubscriptionData
// (TS29503_Nudm_SDM.yaml): only the radios that the UE has and that it is authorized for. Empty
// (not null) when there is none.
nlohmann::json v2x_context(const nlohmann::json& subscription, const Pc5Radio& radio);

// The members of the UE context that are about V2X.
constexpr const char* kV2xContext = "v2xContext";
constexpr const char* kV2xPc5Qos = "v2xPc5Qos"; // own: PC5QoSParameters of the PCF, in hex

struct V2xForGnb {
    nlohmann::json context = nlohmann::json::object();
    std::vector<std::uint8_t> pc5_qos; // PC5QoSParameters (9.3.1.150), encoded
};
V2xForGnb v2x_of(const nlohmann::json& ue_context);
std::string pc5_qos_hex(const std::vector<std::uint8_t>& encoded); // as kV2xPc5Qos

namespace ngap {

// The IEs 215 to 219 at the end of a list; none for a UE without authorization.
void add_v2x(ConcreteProtocolIE_Container*& ies, const V2xForGnb& v2x);

// Whether these are the PC5QoSParameters of TS 38.413.
bool is_pc5_qos(const std::vector<std::uint8_t>& encoded);

// The same as Pc5QoSPara (TS29571_CommonData.yaml), for another AMF, and back (ADR-0998). Null or
// empty when they cannot be read.
nlohmann::json pc5_qos_to_json(const std::vector<std::uint8_t>& encoded);
std::vector<std::uint8_t> pc5_qos_from_json(const nlohmann::json& parameters);

// UE CONTEXT MODIFICATION REQUEST with them; empty for a UE without authorization.
std::vector<std::uint8_t>
encode_v2x_change(std::uint32_t amf_ue_id, std::uint32_t ran_ue_id, const V2xForGnb& v2x);

} // namespace ngap
} // namespace amf
