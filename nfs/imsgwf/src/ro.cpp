#include "ro.hpp"

#include "diameter_core/dictionary.hpp"

namespace imsgwf {
namespace {

namespace dict = diameter_core::dictionary;
using diameter_core::Avp;

Avp make(std::uint32_t code, std::vector<std::uint8_t> data, std::uint32_t vendor = 0) {
    Avp a;
    a.code = code;
    a.flags = diameter_core::AvpFlag::kMandatory;
    if (vendor != 0) {
        a.flags |= diameter_core::AvpFlag::kVendor;
        a.vendor_id = vendor;
    }
    a.data = std::move(data);
    return a;
}

Avp text(std::uint32_t code, const std::string& value, std::uint32_t vendor = 0) {
    return make(code, diameter_core::encode_octet_string(value), vendor);
}

std::vector<std::uint8_t> group(const std::vector<Avp>& children) {
    std::vector<std::uint8_t> out;
    for (const auto& child : children) {
        diameter_core::encode_avp(out, child);
    }
    return out;
}

const Avp* find(const std::vector<Avp>& avps, std::uint32_t code) {
    for (const auto& a : avps) {
        if (a.code == code) {
            return &a;
        }
    }
    return nullptr;
}

std::vector<Avp> origin(const Peer& self) {
    return {text(dict::Avp::kOriginHost, self.origin_host),
            text(dict::Avp::kOriginRealm, self.origin_realm)};
}

Message request(std::uint32_t command,
                std::uint32_t application,
                std::uint32_t hop,
                std::uint32_t end_to_end,
                std::vector<Avp> avps) {
    Message m;
    m.header.flags = diameter_core::CommandFlag::kRequest;
    m.header.command_code = command;
    m.header.application_id = application;
    m.header.hop_by_hop_id = hop;
    m.header.end_to_end_id = end_to_end;
    m.avps = std::move(avps);
    return m;
}

Avp subscription(std::int32_t type, const std::string& data) {
    return make(dict::Dcc::kSubscriptionId,
                group({make(dict::Dcc::kSubscriptionIdType, diameter_core::encode_integer32(type)),
                       text(dict::Dcc::kSubscriptionIdData, data)}));
}

std::optional<std::uint32_t> cc_time(const Avp& units) {
    const auto inner = diameter_core::decode_avps(units.data);
    if (!inner) {
        return std::nullopt;
    }
    const auto* time = find(*inner, dict::Dcc::kCcTime);
    return time != nullptr ? diameter_core::decode_unsigned32(time->data) : std::nullopt;
}

} // namespace

std::vector<std::uint8_t> encode(const Message& message) {
    std::vector<std::uint8_t> body;
    for (const auto& a : message.avps) {
        diameter_core::encode_avp(body, a);
    }
    auto out =
        diameter_core::encode_header(message.header, static_cast<std::uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::optional<Message> decode(const std::vector<std::uint8_t>& bytes) {
    std::size_t offset = 0;
    std::uint32_t length = 0;
    const auto header = diameter_core::decode_header(bytes, offset, length);
    if (!header || bytes.size() < offset + length) {
        return std::nullopt;
    }
    const std::vector<std::uint8_t> body(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                                         bytes.begin() +
                                             static_cast<std::ptrdiff_t>(offset + length));
    auto avps = diameter_core::decode_avps(body);
    if (!avps) {
        return std::nullopt;
    }
    return Message{.header = *header, .avps = std::move(*avps)};
}

Message capabilities_exchange(const Peer& self, std::uint32_t hop, std::uint32_t end_to_end) {
    auto avps = origin(self);
    avps.push_back(
        make(dict::Avp::kHostIpAddress, diameter_core::encode_address_ipv4(self.host_ipv4)));
    avps.push_back(
        make(dict::Avp::kVendorId, diameter_core::encode_unsigned32(dict::Ro::kVendorId)));
    auto product = text(dict::Avp::kProductName, "core5gaBssOss IMS-GWF");
    product.flags = 0; // RFC 6733 4.5: Product-Name never has the M bit
    avps.push_back(std::move(product));
    avps.push_back(make(dict::Avp::kAuthApplicationId,
                        diameter_core::encode_unsigned32(dict::Dcc::kApplicationId)));
    return request(dict::Command::kCapabilitiesExchange, 0, hop, end_to_end, std::move(avps));
}

Message device_watchdog(const Peer& self, std::uint32_t hop, std::uint32_t end_to_end) {
    return request(dict::Command::kDeviceWatchdog, 0, hop, end_to_end, origin(self));
}

Message answer_to(const Message& request, const Peer& self) {
    Message m;
    m.header = request.header;
    m.header.flags =
        static_cast<std::uint8_t>(request.header.flags & diameter_core::CommandFlag::kProxiable);
    const bool known = request.header.command_code == dict::Command::kDeviceWatchdog;
    if (!known) {
        m.header.flags |= diameter_core::CommandFlag::kError;
    }
    if (const auto* session = find(request.avps, dict::Avp::kSessionId)) {
        m.avps.push_back(*session);
    }
    m.avps.push_back(
        make(dict::Avp::kResultCode,
             diameter_core::encode_unsigned32(known ? dict::ResultCode::kDiameterSuccess
                                                    : 3001))); // COMMAND_UNSUPPORTED
    for (auto& a : origin(self)) {
        m.avps.push_back(std::move(a));
    }
    return m;
}

Message credit_control(const Peer& self,
                       const ChargingRequest& r,
                       std::uint32_t hop,
                       std::uint32_t end_to_end) {
    std::vector<Avp> avps{text(dict::Avp::kSessionId, r.session_id)};
    for (auto& a : origin(self)) {
        avps.push_back(std::move(a));
    }
    avps.push_back(text(dict::Avp::kDestinationRealm, self.destination_realm));
    avps.push_back(make(dict::Avp::kAuthApplicationId,
                        diameter_core::encode_unsigned32(dict::Dcc::kApplicationId)));
    avps.push_back(text(dict::Dcc::kServiceContextId, dict::Ro::kImsServiceContext));
    avps.push_back(make(dict::Dcc::kCcRequestType, diameter_core::encode_integer32(r.type)));
    avps.push_back(make(dict::Dcc::kCcRequestNumber, diameter_core::encode_unsigned32(r.number)));
    if (!r.imsi.empty()) {
        avps.push_back(subscription(dict::Dcc::SubscriptionIdType::kEndUserImsi, r.imsi));
    }
    avps.push_back(subscription(
        r.served_user.starts_with("tel:") ? dict::Dcc::SubscriptionIdType::kEndUserE164
                                          : dict::Dcc::SubscriptionIdType::kEndUserSipUri,
        r.served_user.starts_with("tel:") ? r.served_user.substr(4) : r.served_user));
    std::vector<Avp> mscc{
        make(dict::Dcc::kRatingGroup, diameter_core::encode_unsigned32(r.rating_group))};
    if (r.requested_s) {
        mscc.push_back(make(
            dict::Dcc::kRequestedServiceUnit,
            group({make(dict::Dcc::kCcTime, diameter_core::encode_unsigned32(*r.requested_s))})));
    }
    if (r.used_s) {
        mscc.push_back(
            make(dict::Dcc::kUsedServiceUnit,
                 group({make(dict::Dcc::kCcTime, diameter_core::encode_unsigned32(*r.used_s))})));
    }
    avps.push_back(make(dict::Dcc::kMultipleServicesCreditControl, group(mscc)));
    const auto v = dict::Ro::kVendorId;
    std::vector<Avp> ims{
        make(dict::Ro::kRoleOfNode,
             diameter_core::encode_integer32(r.originating ? dict::Ro::RoleOfNode::kOriginating
                                                           : dict::Ro::RoleOfNode::kTerminating),
             v),
        make(dict::Ro::kNodeFunctionality,
             diameter_core::encode_integer32(dict::Ro::NodeFunctionality::kAs),
             v)};
    if (!r.calling_party.empty()) {
        ims.push_back(text(dict::Ro::kCallingPartyAddress, r.calling_party, v));
    }
    if (!r.called_party.empty()) {
        ims.push_back(text(dict::Ro::kCalledPartyAddress, r.called_party, v));
    }
    if (!r.icid.empty()) {
        ims.push_back(text(dict::Ro::kImsChargingIdentifier, r.icid, v));
    }
    if (!r.access_network.empty()) {
        ims.push_back(text(dict::Ro::kAccessNetworkInformation, r.access_network, v));
    }
    avps.push_back(make(
        dict::Ro::kServiceInformation, group({make(dict::Ro::kImsInformation, group(ims), v)}), v));
    auto m = request(
        dict::Command::kCreditControl, dict::Dcc::kApplicationId, hop, end_to_end, std::move(avps));
    m.header.flags |= diameter_core::CommandFlag::kProxiable;
    return m;
}

std::optional<std::int32_t> result_code(const Message& answer) {
    const auto* result = find(answer.avps, dict::Avp::kResultCode);
    if (result == nullptr) {
        return std::nullopt;
    }
    const auto value = diameter_core::decode_unsigned32(result->data);
    return value ? std::optional<std::int32_t>(static_cast<std::int32_t>(*value)) : std::nullopt;
}

std::optional<ChargingAnswer> charging_answer(const Message& answer, std::uint32_t rating_group) {
    const auto result = result_code(answer);
    if (!result) {
        return std::nullopt;
    }
    ChargingAnswer out;
    out.result = *result;
    for (const auto& a : answer.avps) {
        if (a.code != dict::Dcc::kMultipleServicesCreditControl) {
            continue;
        }
        const auto inner = diameter_core::decode_avps(a.data);
        if (!inner) {
            return std::nullopt;
        }
        const auto* group_avp = find(*inner, dict::Dcc::kRatingGroup);
        if (group_avp == nullptr ||
            diameter_core::decode_unsigned32(group_avp->data) != rating_group) {
            continue;
        }
        if (const auto* code = find(*inner, dict::Avp::kResultCode)) {
            out.unit_result =
                static_cast<std::int32_t>(diameter_core::decode_unsigned32(code->data).value_or(0));
        }
        if (const auto* granted = find(*inner, dict::Dcc::kGrantedServiceUnit)) {
            out.granted_s = cc_time(*granted);
        }
        if (const auto* validity = find(*inner, dict::Dcc::kValidityTime)) {
            out.validity_s = diameter_core::decode_unsigned32(validity->data).value_or(0);
        }
        out.final_units = find(*inner, dict::Dcc::kFinalUnitIndication) != nullptr;
    }
    return out;
}

} // namespace imsgwf
