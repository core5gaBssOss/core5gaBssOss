#include "n16.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <cstdio>

#include "nas_5gsm_codec.hpp"
#include "pdu_session_modification.hpp"
#include "ue_ip_pool.hpp"

namespace smf::n16 {

using nlohmann::json;

namespace {

constexpr std::uint8_t kSessionManagement = 0x2E; // Extended protocol discriminator
constexpr std::uint8_t kEstablishmentRequest = 0xC1;
constexpr std::uint8_t kEstablishmentAccept = 0xC2;
constexpr std::uint8_t kFullDataRate = 0xFF; // TS 24.501 9.11.4.7
constexpr std::size_t kHeaderSize = 4;

// IEIs of TS 24.501 tables 8.3.1.1.1, 8.3.2.1.1 and 8.3.9.1.1.
constexpr std::uint8_t kAlwaysOnRequested = 0xB0; // the low half is its value
constexpr std::uint8_t kCause = 0x59;
constexpr std::uint8_t kPduAddress = 0x29;
constexpr std::uint8_t kRqTimer = 0x56;
constexpr std::uint8_t kMaxPacketFilters = 0x55;
constexpr std::uint8_t kMappedEpsBearers = 0x75;
constexpr std::uint8_t kEapMessage = 0x78;
constexpr std::uint8_t kFlowDescriptions = 0x79;
constexpr std::uint8_t kQosRules = 0x7A;

void append(Bytes& out, const Bytes& more) {
    out.insert(out.end(), more.begin(), more.end());
}

std::size_t get16(const Bytes& bytes, std::size_t at) {
    return (static_cast<std::size_t>(bytes.at(at)) << 8) | bytes.at(at + 1);
}

void put_tlv_e(Bytes& out, std::uint8_t iei, const Bytes& value) {
    out.push_back(iei);
    out.push_back(static_cast<std::uint8_t>(value.size() >> 8));
    out.push_back(static_cast<std::uint8_t>(value.size()));
    append(out, value);
}

// One QoS rule after the other (9.11.4.13): identifier, two octets of length, contents.
struct Rule {
    Bytes bytes;
    bool is_default = false;
    std::optional<std::uint8_t> qfi; // a deletion has none
};
std::optional<std::vector<Rule>> split_rules(const Bytes& rules) {
    std::vector<Rule> out;
    for (std::size_t at = 0; at < rules.size();) {
        if (at + 4 > rules.size()) {
            return std::nullopt;
        }
        const auto size = 3 + get16(rules, at + 1);
        if (size < 4 || at + size > rules.size()) {
            return std::nullopt;
        }
        Rule rule;
        rule.bytes.assign(rules.begin() + static_cast<std::ptrdiff_t>(at),
                          rules.begin() + static_cast<std::ptrdiff_t>(at + size));
        const auto first = rule.bytes[3];
        constexpr std::uint8_t kDeleteRule = 0b010;
        rule.is_default = (first & 0x10) != 0;
        if (first >> 5 != kDeleteRule && size >= 6) {
            rule.qfi = rule.bytes.back() & 0x3F;
        }
        out.push_back(std::move(rule));
        at += size;
    }
    return out;
}

// QoS flow descriptions (9.11.4.12): QFI, operation code, number of parameters, parameters.
std::optional<std::map<std::uint8_t, Bytes>> split_descriptions(const Bytes& descriptions) {
    std::map<std::uint8_t, Bytes> out;
    for (std::size_t at = 0; at < descriptions.size();) {
        const auto start = at;
        if (at + 3 > descriptions.size()) {
            return std::nullopt;
        }
        const std::uint8_t qfi = descriptions[at] & 0x3F;
        int parameters = descriptions[at + 2] & 0x3F;
        at += 3;
        for (; parameters > 0; --parameters) {
            if (at + 2 > descriptions.size()) {
                return std::nullopt;
            }
            at += 2 + std::size_t{descriptions[at + 1]};
        }
        if (at > descriptions.size()) {
            return std::nullopt;
        }
        append(out[qfi],
               Bytes(descriptions.begin() + static_cast<std::ptrdiff_t>(start),
                     descriptions.begin() + static_cast<std::ptrdiff_t>(at)));
    }
    return out;
}

std::string hex_text(std::uint8_t octet) {
    std::array<char, 3> out{};
    std::snprintf(out.data(), out.size(), "%02X", octet);
    return out.data();
}

std::optional<std::uint8_t> hex_octet(const std::string& text) {
    if (text.empty() || text.size() > 2 ||
        text.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(std::stoul(text, nullptr, 16));
}

std::string bit_rate(std::uint64_t bps) {
    return std::to_string(bps) + " bps";
}

json profile_of(const smf::n2::QosFlowSetup& qos) {
    json out{{"5qi", qos.five_qi},
             {"arp",
              {{"priorityLevel", qos.arp_priority_level},
               {"preemptCap", qos.arp_may_trigger_pre_emption ? "MAY_PREEMPT" : "NOT_PREEMPT"},
               {"preemptVuln", qos.arp_pre_emptable ? "PREEMPTABLE" : "NOT_PREEMPTABLE"}}}};
    if (qos.gbr.has_value()) {
        out["gbrQosFlowInfo"] = {{"maxFbrDl", bit_rate(qos.gbr->mfbr_dl_bps)},
                                 {"maxFbrUl", bit_rate(qos.gbr->mfbr_ul_bps)},
                                 {"guaFbrDl", bit_rate(qos.gbr->gfbr_dl_bps)},
                                 {"guaFbrUl", bit_rate(qos.gbr->gfbr_ul_bps)}};
    }
    return out;
}

std::optional<smf::n2::QosFlowSetup> qos_from(std::int64_t qfi, const json& profile) {
    smf::n2::QosFlowSetup out;
    if (qfi < 0 || qfi > 63) {
        return std::nullopt;
    }
    out.qfi = static_cast<std::uint8_t>(qfi);
    if (profile.is_null()) {
        out.five_qi = 0;
        return out;
    }
    out.five_qi = profile.at("5qi").get<long>();
    if (const auto arp = profile.find("arp"); arp != profile.end()) {
        out.arp_priority_level = arp->at("priorityLevel").get<long>();
        out.arp_may_trigger_pre_emption = arp->at("preemptCap") == "MAY_PREEMPT";
        out.arp_pre_emptable = arp->at("preemptVuln") == "PREEMPTABLE";
    }
    if (const auto gbr = profile.find("gbrQosFlowInfo"); gbr != profile.end()) {
        const auto rate = [&](const char* key) {
            return smf::pcc::bit_rate_bps(gbr->at(key).get<std::string>());
        };
        const auto mfbr_dl = rate("maxFbrDl");
        const auto mfbr_ul = rate("maxFbrUl");
        const auto gfbr_dl = rate("guaFbrDl");
        const auto gfbr_ul = rate("guaFbrUl");
        if (!mfbr_dl || !mfbr_ul || !gfbr_dl || !gfbr_ul) {
            return std::nullopt;
        }
        out.gbr = smf::n2::QosFlowSetup::Gbr{.mfbr_dl_bps = *mfbr_dl,
                                             .mfbr_ul_bps = *mfbr_ul,
                                             .gfbr_dl_bps = *gfbr_dl,
                                             .gfbr_ul_bps = *gfbr_ul};
    }
    return out;
}

Bytes bytes_at(const json& item, const char* key) {
    const auto it = item.find(key);
    if (it == item.end()) {
        return {};
    }
    auto bytes = from_base64(it->get<std::string>());
    if (!bytes.has_value()) {
        throw std::invalid_argument(std::string(key) + " is not base64");
    }
    return std::move(*bytes);
}

const Ie* find(const std::vector<Ie>& ies, std::uint8_t iei) {
    const auto it = std::ranges::find(ies, iei, &Ie::iei);
    return it == ies.end() ? nullptr : &*it;
}

// The IEs of n1SmInfoToUe with these IEIs, in this order; and the others.
void append_only(Bytes& out, const std::vector<Ie>& ies, const std::vector<std::uint8_t>& ieis) {
    for (const auto iei : ieis) {
        if (const auto* ie = find(ies, iei); ie != nullptr) {
            append(out, ie->bytes);
        }
    }
}
void append_others(Bytes& out, const std::vector<Ie>& ies, const std::vector<std::uint8_t>& ieis) {
    for (const auto& ie : ies) {
        if (std::ranges::find(ieis, ie.iei) == ieis.end()) {
            append(out, ie.bytes);
        }
    }
}

// The IEs of an n1SmInfo... whose first octet is the message type; none: it is empty.
std::optional<std::vector<Ie>> info_ies(const Bytes& n1_info) {
    if (n1_info.empty()) {
        return std::vector<Ie>{};
    }
    return split_ies(Bytes(n1_info.begin() + 1, n1_info.end()));
}

Flow flow_of(const smf::pcc::SdfFlow& flow, bool modified) {
    Flow out{.qos = flow.qos, .rules = {}, .description = {}};
    if (!modified) {
        out.rules =
            smf::nas5gsm::encode_qos_rule(smf::pcc::nas_qos_rule(flow, smf::pcc::flow_index(flow)))
                .value_or(Bytes{});
    }
    auto description = smf::pcc::nas_qos_flow_description(flow);
    description.modify = modified;
    out.description = smf::nas5gsm::encode_qos_flow_description(description).value_or(Bytes{});
    return out;
}

} // namespace

std::string base64(const Bytes& bytes) {
    std::string out(4 * ((bytes.size() + 2) / 3) + 1, '\0');
    const int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(out.data()), bytes.data(), static_cast<int>(bytes.size()));
    out.resize(static_cast<std::size_t>(written));
    return out;
}

std::optional<Bytes> from_base64(const std::string& text) {
    if (text.size() % 4 != 0) {
        return std::nullopt;
    }
    Bytes out(text.size() / 4 * 3);
    const int written = EVP_DecodeBlock(out.data(),
                                        reinterpret_cast<const unsigned char*>(text.data()),
                                        static_cast<int>(text.size()));
    if (written < 0) {
        return std::nullopt;
    }
    const auto padding = std::min<std::size_t>(
        2, static_cast<std::size_t>(std::count(text.begin(), text.end(), '=')));
    out.resize(static_cast<std::size_t>(written) - (written > 0 ? padding : 0));
    return out;
}

std::optional<std::vector<Ie>> split_ies(const Bytes& ies) {
    std::vector<Ie> out;
    for (std::size_t at = 0; at < ies.size();) {
        const auto iei = ies[at];
        std::size_t size = 0;
        if ((iei & 0x80) != 0) {
            size = 1; // type 1 and 2
        } else if (iei == kCause || iei == kRqTimer) {
            size = 2;
        } else if (iei == kMaxPacketFilters) {
            size = 3;
        } else if ((iei & 0xF0) == 0x70) { // type 6
            size = at + 3 <= ies.size() ? 3 + get16(ies, at + 1) : 3;
        } else {
            size = at + 2 <= ies.size() ? 2 + std::size_t{ies[at + 1]} : 2;
        }
        if (at + size > ies.size()) {
            return std::nullopt;
        }
        out.push_back({(iei & 0x80) != 0 ? static_cast<std::uint8_t>(iei & 0xF0) : iei,
                       Bytes(ies.begin() + static_cast<std::ptrdiff_t>(at),
                             ies.begin() + static_cast<std::ptrdiff_t>(at + size))});
        at += size;
    }
    return out;
}

json tunnel_info(const smf::ulcl::Tunnel& tunnel) {
    std::array<char, 9> teid{};
    std::snprintf(teid.data(), teid.size(), "%08X", tunnel.teid);
    return {{"ipv4Addr", smf::UeIpPool::to_string(tunnel.ipv4)}, {"gtpTeid", teid.data()}};
}

std::optional<smf::ulcl::Tunnel>
tunnel_from(const std::optional<sbi_gen::TunnelInfo_Nsmf_PDUSession>& info) {
    if (!info.has_value() || !info->ipv4Addr.has_value() || info->gtpTeid.size() != 8 ||
        info->gtpTeid.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
        return std::nullopt;
    }
    const auto address = smf::UeIpPool::parse(*info->ipv4Addr);
    if (!address.has_value()) {
        return std::nullopt;
    }
    return smf::ulcl::Tunnel{static_cast<std::uint32_t>(std::stoul(info->gtpTeid, nullptr, 16)),
                             *address};
}

std::optional<UeRequest> read_request(const Bytes& message) {
    constexpr std::size_t kMandatory = kHeaderSize + 2;
    if (message.size() < kMandatory || message[0] != kSessionManagement ||
        message[3] != kEstablishmentRequest) {
        return std::nullopt;
    }
    UeRequest out{.pdu_session_id = message[1],
                  .pti = message[2],
                  .max_rate_uplink = message[4],
                  .max_rate_downlink = message[5]};
    out.n1_info.push_back(kEstablishmentRequest);
    const auto ies = split_ies(Bytes(message.begin() + kMandatory, message.end()));
    if (!ies.has_value()) {
        return out; // a cut-off optional part does not end the procedure (TS 24.501 7.7.1)
    }
    for (const auto& ie : *ies) {
        if (ie.iei == kAlwaysOnRequested) { // has a member of its own over N16
            out.always_on = (ie.bytes[0] & 0x01) != 0;
        } else {
            append(out.n1_info, ie.bytes);
        }
    }
    return out;
}

Bytes establishment_request(std::uint8_t pdu_session_id, const Bytes& n1_info) {
    // The procedure transaction identity stays with the serving SMF, which answers the UE.
    Bytes out{
        kSessionManagement, pdu_session_id, 0, kEstablishmentRequest, kFullDataRate, kFullDataRate};
    if (!n1_info.empty()) {
        out.insert(out.end(), n1_info.begin() + 1, n1_info.end());
    }
    return out;
}

json create_data(const sbi_gen::SmContextCreateData_Nsmf_PDUSession& asked,
                 const Serving& serving,
                 const UeRequest& request) {
    const json from = asked;
    json out;
    for (const char* key : {"supi",
                            "unauthenticatedSupi",
                            "pei",
                            "gpsi",
                            "pduSessionId",
                            "dnn",
                            "selectedDnn",
                            "sNssai",
                            "hplmnSnssai",
                            "servingNetwork",
                            "requestType",
                            "anType",
                            "ratType",
                            "ueLocation",
                            "ueTimeZone",
                            "addUeLocation",
                            "selMode",
                            "udmGroupId",
                            "routingIndicator",
                            "hNwPubKeyId",
                            "guami",
                            "pcfUeCallbackInfo",
                            "oldPduSessionId"}) {
        if (const auto it = from.find(key); it != from.end()) {
            out[key] = *it;
        }
    }
    // TS 23.502 4.23.5.1: the S-NSSAI of the serving network is for sessions of this network.
    if (serving.home_routed && from.contains("hplmnSnssai")) {
        out["sNssai"] = from.at("hplmnSnssai");
    }
    const auto tunnel = tunnel_info(serving.tunnel);
    if (serving.home_routed) {
        out["vsmfId"] = serving.nf_instance_id;
        out["vsmfPduSessionUri"] = serving.uri;
        out["vcnTunnelInfo"] = tunnel;
    } else {
        out["ismfId"] = serving.nf_instance_id;
        out["ismfPduSessionUri"] = serving.uri;
        out["icnTunnelInfo"] = tunnel;
    }
    for (const auto& [key, rate] :
         {std::pair{"maxIntegrityProtectedDataRateUl", request.max_rate_uplink},
          std::pair{"maxIntegrityProtectedDataRateDl", request.max_rate_downlink}}) {
        if (rate == 0 || rate == kFullDataRate) { // the YAML has names for these two
            out[key] = rate == 0 ? "64_KBPS" : "MAX_UE_RATE";
        }
    }
    if (request.always_on) {
        out["alwaysOnRequested"] = true;
    }
    out["n1SmInfoFromUe"] = {{"contentId", "n1SmInfoFromUe"}};
    return out;
}

json flow_item(const Flow& flow, bool to_set_up) {
    json out{{"qfi", flow.qos.qfi}};
    if (to_set_up || !flow.rules.empty()) {
        out["qosRules"] = base64(flow.rules); // mandatory in a QosFlowSetupItem
    }
    if (!flow.description.empty()) {
        out["qosFlowDescription"] = base64(flow.description);
    }
    out["qosFlowProfile"] = profile_of(flow.qos);
    if (to_set_up) {
        out["defaultQosRuleInd"] = flow.default_rule;
    }
    return out;
}

std::optional<std::vector<Flow>> flows_from(const json& items) {
    std::vector<Flow> out;
    try {
        for (const auto& item : items) {
            const auto qos =
                qos_from(item.at("qfi").get<std::int64_t>(), item.value("qosFlowProfile", json()));
            if (!qos.has_value()) {
                return std::nullopt;
            }
            Flow flow{.qos = *qos,
                      .rules = bytes_at(item, "qosRules"),
                      .description = bytes_at(item, "qosFlowDescription")};
            const auto rules = split_rules(flow.rules);
            if (!rules.has_value()) {
                return std::nullopt;
            }
            flow.default_rule =
                item.value("defaultQosRuleInd", std::ranges::any_of(*rules, &Rule::is_default));
            out.push_back(std::move(flow));
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }
    return out;
}

std::optional<json> created_data(const Bytes& accept,
                                 const std::vector<smf::n2::QosFlowSetup>& flows,
                                 const std::string& ambr_uplink,
                                 const std::string& ambr_downlink,
                                 const std::string& ue_ipv6_prefix,
                                 const Anchor& anchor,
                                 Bytes& n1_info) {
    // TS 24.501 8.3.2.1: the SSC mode and the PDU session type, the QoS rules (LV-E), the
    // Session-AMBR (LV, 7 octets), then the IEs with an IEI.
    constexpr std::size_t kRulesAt = kHeaderSize + 1;
    constexpr std::size_t kAmbrSize = 7;
    if (accept.size() < kRulesAt + 2 || accept[3] != kEstablishmentAccept) {
        return std::nullopt;
    }
    const auto rules_end = kRulesAt + 2 + get16(accept, kRulesAt);
    if (accept.size() < rules_end + kAmbrSize) {
        return std::nullopt;
    }
    const auto rules = split_rules(Bytes(accept.begin() + static_cast<std::ptrdiff_t>(kRulesAt + 2),
                                         accept.begin() + static_cast<std::ptrdiff_t>(rules_end)));
    const auto ies = split_ies(
        Bytes(accept.begin() + static_cast<std::ptrdiff_t>(rules_end + kAmbrSize), accept.end()));
    if (!rules.has_value() || !ies.has_value()) {
        return std::nullopt;
    }
    const auto* described = find(*ies, kFlowDescriptions);
    const auto descriptions = split_descriptions(
        described != nullptr ? Bytes(described->bytes.begin() + 3, described->bytes.end())
                             : Bytes{});
    if (!descriptions.has_value()) {
        return std::nullopt;
    }
    json items = json::array();
    for (const auto& qos : flows) {
        Flow flow{.qos = qos, .rules = {}, .description = {}};
        for (const auto& rule : *rules) {
            if (rule.qfi == qos.qfi) {
                append(flow.rules, rule.bytes);
                flow.default_rule = flow.default_rule || rule.is_default;
            }
        }
        if (const auto it = descriptions->find(qos.qfi); it != descriptions->end()) {
            flow.description = it->second;
        }
        items.push_back(flow_item(flow, /*to_set_up=*/true));
    }

    const std::uint8_t type = accept[kHeaderSize] & 0x07;
    json out{{"pduSessionType",
              type == smf::nas5gsm::kPduSessionTypeIpv6     ? "IPV6"
              : type == smf::nas5gsm::kPduSessionTypeIpv4v6 ? "IPV4V6"
                                                            : "IPV4"},
             {"sscMode", std::to_string((accept[kHeaderSize] >> 4) & 0x07)},
             {"sessionAmbr", {{"uplink", ambr_uplink}, {"downlink", ambr_downlink}}},
             {"qosFlowsSetupList", std::move(items)}};
    out[anchor.home_routed ? "hcnTunnelInfo" : "cnTunnelInfo"] = tunnel_info(anchor.tunnel);
    out[anchor.home_routed ? "hSmfInstanceId" : "smfInstanceId"] = anchor.nf_instance_id;
    if (const auto* address = find(*ies, kPduAddress); address != nullptr) {
        // 9.11.4.10: IEI, length, type, the interface identifier (IPv6), the IPv4 address.
        const auto& a = address->bytes;
        const bool ipv6 = type != smf::nas5gsm::kPduSessionTypeIpv4;
        const bool ipv4 = type != smf::nas5gsm::kPduSessionTypeIpv6;
        const std::size_t ipv4_at = ipv6 ? 11 : 3;
        if (ipv6 && a.size() >= 11) {
            std::string id;
            for (std::size_t i = 3; i < 11; ++i) {
                id += hex_text(a[i]);
            }
            out["ueIpv6InterfaceId"] = id;
        }
        if (ipv4 && a.size() >= ipv4_at + 4) {
            out["ueIpv4Address"] = smf::UeIpPool::to_string(
                {a[ipv4_at], a[ipv4_at + 1], a[ipv4_at + 2], a[ipv4_at + 3]});
        }
    }
    if (!ue_ipv6_prefix.empty()) {
        out["ueIpv6Prefix"] = ue_ipv6_prefix;
    }
    n1_info = {kEstablishmentAccept};
    append_others(n1_info, *ies, {kPduAddress, kFlowDescriptions});
    if (n1_info.size() > 1) {
        out["n1SmInfoToUe"] = {{"contentId", "n1SmInfoToUe"}};
    } else {
        n1_info.clear();
    }
    return out;
}

tl::expected<Created, std::string> read_created(const sbi_gen::PduSessionCreatedData& created,
                                                const Bytes& n1_info,
                                                const UeRequest& request) {
    const auto anchor = tunnel_from(created.hcnTunnelInfo.has_value() ? created.hcnTunnelInfo
                                                                      : created.cnTunnelInfo);
    if (!anchor.has_value()) {
        return tl::make_unexpected("no IPv4 tunnel of the anchor UPF");
    }
    if (!created.sessionAmbr.has_value() || !created.qosFlowsSetupList.has_value()) {
        return tl::make_unexpected("no Session-AMBR or no QoS flow");
    }
    auto flows = flows_from(json(*created.qosFlowsSetupList));
    const auto ies = info_ies(n1_info);
    if (!flows.has_value() || flows->empty() || !ies.has_value()) {
        return tl::make_unexpected("QoS flows or n1SmInfoToUe that cannot be read");
    }
    std::ranges::stable_partition(*flows, &Flow::default_rule);
    if (!flows->front().default_rule) {
        return tl::make_unexpected("no default QoS rule");
    }

    smf::nas5gsm::PduAddress address;
    const std::string& type = created.pduSessionType.value;
    if (type == "IPV6") {
        address.pdu_session_type = smf::nas5gsm::kPduSessionTypeIpv6;
    } else if (type == "IPV4V6") {
        address.pdu_session_type = smf::nas5gsm::kPduSessionTypeIpv4v6;
    } else if (type != "IPV4") {
        return tl::make_unexpected("the PDU session type " + type);
    }
    if (type != "IPV6" && created.ueIpv4Address.has_value()) {
        address.ipv4 = smf::UeIpPool::parse(*created.ueIpv4Address);
    }
    if (type != "IPV4" && created.ueIpv6InterfaceId.has_value()) {
        const auto& text = *created.ueIpv6InterfaceId;
        std::array<std::uint8_t, 8> id{};
        if (text.size() != 2 * id.size()) {
            return tl::make_unexpected("the interface identifier " + text);
        }
        for (std::size_t i = 0; i < id.size(); ++i) {
            const auto octet = hex_octet(text.substr(2 * i, 2));
            if (!octet.has_value()) {
                return tl::make_unexpected("the interface identifier " + text);
            }
            id[i] = *octet;
        }
        address.ipv6_interface_id = id;
    }

    Created out{.anchor = *anchor,
                .pdu_session_type = type,
                .ambr_uplink = created.sessionAmbr->uplink,
                .ambr_downlink = created.sessionAmbr->downlink,
                .flows = std::move(*flows),
                .accept = {}};
    // The message with one rule, whose place the anchor's rules then take.
    const auto base = smf::nas5gsm::encode_establishment_accept(request.pdu_session_id,
                                                                request.pti,
                                                                out.ambr_uplink,
                                                                out.ambr_downlink,
                                                                out.flows.front().qos.qfi,
                                                                address,
                                                                std::nullopt);
    constexpr std::size_t kRulesAt = kHeaderSize + 1;
    constexpr std::size_t kAmbrSize = 7;
    const auto after_rules = kRulesAt + 2 + get16(base, kRulesAt);
    Bytes rules;
    Bytes descriptions;
    for (const auto& flow : out.flows) {
        append(rules, flow.rules);
        append(descriptions, flow.description);
    }
    if (rules.size() > 0xFFFF || descriptions.size() > 0xFFFF) {
        return tl::make_unexpected("too many QoS rules");
    }
    auto& accept = out.accept;
    accept.assign(base.begin(), base.begin() + kRulesAt);
    accept[kHeaderSize] = static_cast<std::uint8_t>(
        ((created.sscMode.empty() ? 1 : created.sscMode[0] - '0') << 4) | address.pdu_session_type);
    accept.push_back(static_cast<std::uint8_t>(rules.size() >> 8));
    accept.push_back(static_cast<std::uint8_t>(rules.size()));
    append(accept, rules);
    const auto at = [&](std::size_t n) { return base.begin() + static_cast<std::ptrdiff_t>(n); };
    accept.insert(accept.end(), at(after_rules), at(after_rules + kAmbrSize));
    append_only(accept, *ies, {kCause});
    accept.insert(accept.end(), at(after_rules + kAmbrSize), base.end()); // the PDU address
    const std::vector<std::uint8_t> between{kRqTimer, kMappedEpsBearers, kEapMessage};
    append_only(accept, *ies, between);
    if (!descriptions.empty()) {
        put_tlv_e(accept, kFlowDescriptions, descriptions);
    }
    append_others(accept, *ies, {kCause, kRqTimer, kMappedEpsBearers, kEapMessage});
    return out;
}

json sm_context(const sbi_gen::SmContextCreateData_Nsmf_PDUSession& asked,
                const Created& created,
                const sbi_gen::PduSessionCreatedData& from_anchor,
                const std::string& resource,
                bool home_routed) {
    json out{
        {"pduSessionId", *asked.pduSessionId},
        {"dnn", *asked.dnn},
        {"sNssai", *asked.sNssai},
        {"pduSessionType", created.pdu_session_type},
        {"sessionAmbr", {{"uplink", created.ambr_uplink}, {"downlink", created.ambr_downlink}}},
        {"pduSessionRef", resource},
        {"psaTunnelInfo", tunnel_info(created.anchor)}};
    out[home_routed ? "hSmfUri" : "smfUri"] = resource.substr(0, resource.rfind("/pdu-sessions/"));
    const json from = asked;
    for (const char* key : {"hplmnSnssai", "gpsi", "selectedDnn"}) {
        if (const auto it = from.find(key); it != from.end()) {
            out[key] = *it;
        }
    }
    const json answer = from_anchor;
    for (const char* key : {"ueIpv4Address", "ueIpv6Prefix"}) {
        if (const auto it = answer.find(key); it != answer.end()) {
            out[key] = *it;
        }
    }
    auto& flows = out["qosFlowsList"] = json::array();
    for (const auto& flow : created.flows) {
        flows.push_back(flow_item(flow, /*to_set_up=*/true));
    }
    return out;
}

tl::expected<TakenOver, std::string> read_sm_context(const json& sm_context) {
    TakenOver out;
    out.home_routed = sm_context.contains("hSmfUri");
    out.resource = sm_context.value("pduSessionRef", std::string{});
    const auto type = sm_context.value("pduSessionType", std::string{});
    if (out.resource.empty() || (type != "IPV4" && type != "IPV6" && type != "IPV4V6")) {
        return tl::make_unexpected("no pduSessionRef, or not an IP session");
    }
    try {
        const auto anchor = tunnel_from(sm_context.value("psaTunnelInfo", json::object())
                                            .get<sbi_gen::TunnelInfo_Nsmf_PDUSession>());
        if (!anchor.has_value()) {
            return tl::make_unexpected("no IPv4 psaTunnelInfo");
        }
        out.anchor = *anchor;
    } catch (const json::exception& e) {
        return tl::make_unexpected(std::string(e.what()));
    }
    auto flows = flows_from(sm_context.value("qosFlowsList", json::array()));
    if (!flows.has_value()) {
        return tl::make_unexpected("qosFlowsList cannot be read");
    }
    std::ranges::stable_partition(*flows, &Flow::default_rule);
    if (flows->empty() || !flows->front().default_rule) {
        return tl::make_unexpected("no QoS flow with the default rule");
    }
    out.flows = std::move(*flows);
    return out;
}

void update_flows(json& sm_context,
                  const sbi_gen::VsmfUpdateData& update,
                  const std::vector<std::uint8_t>& taken) {
    auto& flows = sm_context["qosFlowsList"];
    const auto at = [&](std::int64_t qfi) {
        return std::ranges::find_if(flows, [&](const json& f) { return f.at("qfi") == qfi; });
    };
    if (update.qosFlowsRelRequestList.has_value()) {
        for (const auto& gone : *update.qosFlowsRelRequestList) {
            if (const auto it = at(gone.qfi); it != flows.end()) {
                flows.erase(it);
            }
        }
    }
    if (!update.qosFlowsAddModRequestList.has_value()) {
        return;
    }
    const json items = *update.qosFlowsAddModRequestList;
    for (const auto& item : items) {
        const auto qfi = item.at("qfi").get<std::int64_t>();
        if (std::ranges::find(taken, qfi) == taken.end()) {
            continue;
        }
        const auto it = at(qfi);
        auto& flow =
            it != flows.end() ? *it : flows.emplace_back(json{{"defaultQosRuleInd", false}});
        for (const char* key : {"qfi", "qosRules", "qosFlowDescription", "qosFlowProfile"}) {
            if (item.contains(key)) {
                flow[key] = item.at(key);
            }
        }
        if (!flow.contains("qosRules")) {
            flow["qosRules"] = ""; // mandatory
        }
    }
}

json modification(const std::vector<smf::pcc::SdfFlow>& added,
                  const std::vector<smf::pcc::SdfFlow>& new_rates,
                  const std::vector<smf::pcc::SdfFlow>& released) {
    json out{{"requestIndication", "NW_REQ_PDU_SES_MOD"}};
    json set = json::array();
    for (const auto& flow : new_rates) {
        if (flow.qos.gbr.has_value()) { // the UE and the AN have only the rates of a GBR flow
            set.push_back(flow_item(flow_of(flow, /*modified=*/true), /*to_set_up=*/false));
        }
    }
    for (const auto& flow : added) {
        set.push_back(flow_item(flow_of(flow, /*modified=*/false), /*to_set_up=*/false));
    }
    if (!set.empty()) {
        out["qosFlowsAddModRequestList"] = std::move(set);
    }
    json gone = json::array();
    for (const auto& flow : released) {
        gone.push_back(
            {{"qfi", flow.qos.qfi},
             {"qosRules",
              base64(smf::nas5gsm::encode_qos_rule_deletion(
                  smf::pcc::nas_qos_rule_id(smf::pcc::flow_index(flow))))},
             {"qosFlowDescription",
              base64(smf::nas5gsm::encode_qos_flow_description_deletion(flow.qos.qfi))}});
    }
    if (!gone.empty()) {
        out["qosFlowsRelRequestList"] = std::move(gone);
    }
    return out;
}

std::optional<Modification> read_modification(const sbi_gen::VsmfUpdateData& update,
                                              const Bytes& n1_info,
                                              std::uint8_t pdu_session_id) {
    Modification out;
    Bytes rules;
    Bytes descriptions;
    try {
        // The UE takes both lists in their order (TS 24.501 6.3.2.3), so the deletions go first.
        if (update.qosFlowsRelRequestList.has_value()) {
            for (const auto& item : *update.qosFlowsRelRequestList) {
                const json gone = item;
                out.released_qfis.push_back(static_cast<std::uint8_t>(item.qfi));
                append(rules, bytes_at(gone, "qosRules"));
                append(descriptions, bytes_at(gone, "qosFlowDescription"));
            }
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }
    if (update.qosFlowsAddModRequestList.has_value()) {
        const auto flows = flows_from(json(*update.qosFlowsAddModRequestList));
        if (!flows.has_value()) {
            return std::nullopt;
        }
        for (const auto& flow : *flows) {
            append(rules, flow.rules);
            append(descriptions, flow.description);
            if (flow.qos.five_qi != 0) { // else nothing changes for the AN
                out.flows.push_back(flow.qos);
            }
        }
    }
    const auto ies = info_ies(n1_info);
    if (!ies.has_value() || rules.size() > 0xFFFF || descriptions.size() > 0xFFFF) {
        return std::nullopt;
    }
    out.command = {kSessionManagement,
                   pdu_session_id,
                   static_cast<std::uint8_t>(update.pti.value_or(0)),
                   smf::modification::kMessageTypeCommand};
    append_only(out.command, *ies, {kCause, kRqTimer});
    if (!rules.empty()) {
        put_tlv_e(out.command, kQosRules, rules);
    }
    append_only(out.command, *ies, {kMappedEpsBearers});
    if (!descriptions.empty()) {
        put_tlv_e(out.command, kFlowDescriptions, descriptions);
    }
    append_others(out.command, *ies, {kCause, kRqTimer, kMappedEpsBearers});
    return out;
}

std::string sm_cause_text(std::uint8_t cause) {
    return hex_text(cause);
}

std::optional<std::uint8_t> sm_cause_from(const std::optional<std::string>& text) {
    return text.has_value() ? hex_octet(*text) : std::nullopt;
}

json to_json(const std::vector<smf::n2::QosFlowSetup>& flows) {
    json out = json::array();
    for (const auto& qos : flows) {
        out.push_back({{"qfi", qos.qfi}, {"profile", profile_of(qos)}});
    }
    return out;
}

std::vector<smf::n2::QosFlowSetup> flows_from_context(const json& stored) {
    std::vector<smf::n2::QosFlowSetup> out;
    for (const auto& flow : stored) {
        if (const auto qos = qos_from(flow.at("qfi").get<std::int64_t>(), flow.at("profile"))) {
            out.push_back(*qos);
        }
    }
    return out;
}

bool Answers::expect(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    if (free_ == 0 || !expected_.emplace(ref, std::nullopt).second) {
        return false;
    }
    --free_;
    return true;
}

std::optional<Answers::Answer> Answers::wait(const std::string& ref,
                                             std::chrono::milliseconds within) {
    std::unique_lock lock(mutex_);
    changed_.wait_for(lock, within, [&] { return expected_.at(ref).has_value(); });
    auto answer = std::move(expected_.at(ref));
    expected_.erase(ref);
    ++free_;
    return answer;
}

bool Answers::arrived(const std::string& ref, Answer answer) {
    const std::lock_guard lock(mutex_);
    const auto it = expected_.find(ref);
    if (it == expected_.end()) {
        return false;
    }
    it->second = std::move(answer);
    changed_.notify_all();
    return true;
}

std::optional<std::string>
Sessions::put(const std::string& supi, std::int64_t pdu_session_id, const std::string& ref) {
    const std::lock_guard lock(mutex_);
    auto& at = refs_[{supi, pdu_session_id}];
    auto before = std::exchange(at, ref);
    return before.empty() ? std::nullopt : std::optional(std::move(before));
}

void Sessions::remove(const std::string& supi,
                      std::int64_t pdu_session_id,
                      const std::string& ref) {
    const std::lock_guard lock(mutex_);
    const auto it = refs_.find({supi, pdu_session_id});
    if (it != refs_.end() && it->second == ref) {
        refs_.erase(it);
    }
}

} // namespace smf::n16
