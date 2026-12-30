#include "v2x.hpp"

#include <AMF-UE-NGAP-ID.h>
#include <InitiatingMessage.h>
#include <LTEUESidelinkAggregateMaximumBitrate.h>
#include <LTEV2XServicesAuthorized.h>
#include <NGAP-PDU.h>
#include <NRUESidelinkAggregateMaximumBitrate.h>
#include <NRV2XServicesAuthorized.h>
#include <PC5QoSParameters.h>
#include <RAN-UE-NGAP-ID.h>
#include <UEContextModificationRequest.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <utility>

#include "ngap_core/ngap_codec.hpp"

namespace amf {
namespace {

using nlohmann::json;

bool authorized(const json& services, const char* as) {
    return services.value(as, std::string{}) == "AUTHORIZED";
}

void take(json& out,
          const json& subscription,
          const char* services,
          const char* subscribed_rate,
          const char* rate) {
    const auto found = subscription.find(services);
    if (found == subscription.end() || !found->is_object() ||
        (!authorized(*found, "vehicleUeAuth") && !authorized(*found, "pedestrianUeAuth"))) {
        return;
    }
    out[services] = *found;
    if (const auto limit = subscription.find(subscribed_rate); limit != subscription.end()) {
        out[rate] = *limit;
    }
}

// BitRate of TS 29.571, "10 Mbps", in bits per second.
std::optional<unsigned long> bits_per_second(const json& context, const char* rate) {
    const auto text = context.value(rate, std::string{});
    const auto space = text.find(' ');
    if (space == std::string::npos) {
        return std::nullopt;
    }
    constexpr std::array<std::pair<std::string_view, double>, 5> kUnits{
        {{"bps", 1.0}, {"Kbps", 1e3}, {"Mbps", 1e6}, {"Gbps", 1e9}, {"Tbps", 1e12}}};
    const auto unit = std::ranges::find(kUnits,
                                        std::string_view(text).substr(space + 1),
                                        &std::pair<std::string_view, double>::first);
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    constexpr double kMost = 4e12; // BitRate of TS 38.413 9.3.1.4
    if (unit == kUnits.end() || end != text.c_str() + space || !(value >= 0) ||
        value * unit->second > kMost) {
        return std::nullopt;
    }
    return static_cast<unsigned long>(std::llround(value * unit->second));
}

} // namespace

json v2x_context(const json& subscription, const Pc5Radio& radio) {
    json out = json::object();
    if (radio.nr) {
        take(out, subscription, "nrV2xServicesAuth", "nrUePc5Ambr", "nrUeSidelinkAmbr");
    }
    if (radio.lte) {
        take(out, subscription, "lteV2xServicesAuth", "ltePc5Ambr", "lteUeSidelinkAmbr");
    }
    return out;
}

V2xForGnb v2x_of(const json& ue_context) {
    V2xForGnb out;
    out.context = ue_context.value(kV2xContext, json::object());
    const auto hex = ue_context.value(kV2xPc5Qos, std::string{});
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.pc5_qos.push_back(
            static_cast<std::uint8_t>(std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16)));
    }
    return out;
}

namespace ngap {
namespace {

// The two radios have IEs of the same shape.
template <typename Services>
void add_services(ConcreteProtocolIE_Container*& ies,
                  long id,
                  asn_TYPE_descriptor_t& type,
                  const json& services) {
    // Both enumerations have authorized 0 and not-authorized 1.
    long vehicle = authorized(services, "vehicleUeAuth") ? 0 : 1;
    long pedestrian = authorized(services, "pedestrianUeAuth") ? 0 : 1;
    Services out{};
    out.vehicleUE = &vehicle; // copied by make_ie
    out.pedestrianUE = &pedestrian;
    ::ngap::add_ie(ies, ::ngap::make_ie(id, Criticality_ignore, &type, &out));
}

template <typename Rate>
void add_rate(ConcreteProtocolIE_Container*& ies,
              long id,
              asn_TYPE_descriptor_t& type,
              std::optional<unsigned long> bits) {
    if (!bits.has_value()) {
        return;
    }
    Rate out{};
    asn_ulong2INTEGER(&out.uESidelinkAggregateMaximumBitRate, *bits);
    ::ngap::add_ie(ies, ::ngap::make_ie(id, Criticality_ignore, &type, &out));
    ASN_STRUCT_FREE_CONTENTS_ONLY(type, &out);
}

} // namespace

// specs/NGAP/ngap-17.9.asn: ids 216, 215, 218, 217 and 219, in the order of the messages.
void add_v2x(ConcreteProtocolIE_Container*& ies, const V2xForGnb& v2x) {
    const auto nr = v2x.context.find("nrV2xServicesAuth");
    const auto lte = v2x.context.find("lteV2xServicesAuth");
    if (nr != v2x.context.end()) {
        add_services<NRV2XServicesAuthorized_t>(ies, 216, asn_DEF_NRV2XServicesAuthorized, *nr);
    }
    if (lte != v2x.context.end()) {
        add_services<LTEV2XServicesAuthorized_t>(ies, 215, asn_DEF_LTEV2XServicesAuthorized, *lte);
    }
    if (nr != v2x.context.end()) {
        add_rate<NRUESidelinkAggregateMaximumBitrate_t>(
            ies,
            218,
            asn_DEF_NRUESidelinkAggregateMaximumBitrate,
            bits_per_second(v2x.context, "nrUeSidelinkAmbr"));
    }
    if (lte != v2x.context.end()) {
        add_rate<LTEUESidelinkAggregateMaximumBitrate_t>(
            ies,
            217,
            asn_DEF_LTEUESidelinkAggregateMaximumBitrate,
            bits_per_second(v2x.context, "lteUeSidelinkAmbr"));
    }
    if (nr != v2x.context.end() && !v2x.pc5_qos.empty()) { // TS 29.518 6.1.6.2.57: NR alone
        auto* qos = static_cast<PC5QoSParameters_t*>(
            ::ngap::decode_value(&asn_DEF_PC5QoSParameters, v2x.pc5_qos));
        if (qos != nullptr) {
            ::ngap::add_ie(
                ies, ::ngap::make_ie(219, Criticality_ignore, &asn_DEF_PC5QoSParameters, qos));
            ASN_STRUCT_FREE(asn_DEF_PC5QoSParameters, qos);
        }
    }
}

bool is_pc5_qos(const std::vector<std::uint8_t>& encoded) {
    auto* qos = ::ngap::decode_value(&asn_DEF_PC5QoSParameters, encoded);
    if (qos == nullptr) {
        return false;
    }
    ASN_STRUCT_FREE(asn_DEF_PC5QoSParameters, qos);
    return true;
}

std::vector<std::uint8_t>
encode_v2x_change(std::uint32_t amf_ue_id, std::uint32_t ran_ue_id, const V2xForGnb& v2x) {
    if (v2x.context.empty()) {
        return {};
    }
    // As encode_policy_change of am_policy.cpp: id-UEContextModification 40; ids 10 and 85.
    UEContextModificationRequest_t req{};
    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, amf_ue_id);
    ::ngap::add_ie(req.protocolIEs,
                   ::ngap::make_ie(10, Criticality_reject, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);
    RAN_UE_NGAP_ID_t ran_id = ran_ue_id;
    ::ngap::add_ie(req.protocolIEs,
                   ::ngap::make_ie(85, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));
    add_v2x(req.protocolIEs, v2x);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = 40;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present =
        InitiatingMessage__value_PR_UEContextModificationRequest;
    pdu.choice.initiatingMessage->value.choice.UEContextModificationRequest = req;
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

} // namespace ngap
} // namespace amf
