#include "offloading.hpp"

#include <algorithm>
#include <functional>
#include <stdexcept>
#include <utility>

#include "downlink_rule.hpp"
#include "pcc_flows.hpp"
#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/ie.hpp"

namespace smf::offload {

namespace {

using nlohmann::json;
using pfcp_core::Ie;
using pfcp_core::IeType;
using pfcp_core::MessageType;

constexpr std::array kMembers{"n4Info", "n4InfoExt1", "n4InfoExt2", "n4InfoExt3"};
constexpr std::array kTypes{
    std::pair{MessageType::SessionEstablishmentRequest, "PFCP_SES_EST_REQ"},
    std::pair{MessageType::SessionEstablishmentResponse, "PFCP_SES_EST_RSP"},
    std::pair{MessageType::SessionModificationRequest, "PFCP_SES_MOD_REQ"},
    std::pair{MessageType::SessionModificationResponse, "PFCP_SES_MOD_RSP"},
    std::pair{MessageType::SessionDeletionRequest, "PFCP_SES_DEL_REQ"},
    std::pair{MessageType::SessionDeletionResponse, "PFCP_SES_DEL_RSP"},
    std::pair{MessageType::SessionReportRequest, "PFCP_SES_REP_REQ"},
    std::pair{MessageType::SessionReportResponse, "PFCP_SES_REP_RSP"}};

// The anchor's FARs and traffic endpoints on N16a, and the classifier's PDR for all packets of the
// local anchor. The PDRs of the flows have other IDs (pcc_flows.hpp).
constexpr std::uint32_t kUplinkFar = kFirstAnchorId;
constexpr std::uint32_t kDownlinkFar = kFirstAnchorId + 1;
constexpr std::uint16_t kFromLocalAnchorPdr = kFirstAnchorId;
constexpr std::uint8_t kUplinkEndpoint = 1;
constexpr std::uint8_t kDownlinkEndpoint = 2;
constexpr std::uint32_t kLastPrecedence = 65535;

struct Invalid : std::runtime_error {
    using std::runtime_error::runtime_error;
};

bool is(const Ie& ie, IeType type) {
    return ie.type == static_cast<std::uint16_t>(type);
}

void put(Bytes& out, IeType type, const Bytes& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

void put(Bytes& out, const Ie& ie) {
    pfcp_core::encode_ie(out, ie.type, ie.value);
}

std::vector<Ie> children(const Bytes& value) {
    auto out = pfcp_core::decode_ies(value);
    if (!out.has_value()) {
        throw Invalid("a PFCP message with IEs that cannot be read");
    }
    return std::move(*out);
}

const Ie& needed(const std::vector<Ie>& ies, IeType type) {
    const auto* found = pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
    if (found == nullptr) {
        throw Invalid("no IE " + std::to_string(static_cast<int>(type)));
    }
    return *found;
}

// The ID in a PDR ID (2 octets), FAR, QER or URR ID IE (4 octets).
std::uint32_t id_in(const Ie& ie) {
    if (ie.value.size() < (is(ie, IeType::PdrId) ? 2U : 4U)) {
        throw Invalid("an ID that is cut off");
    }
    std::uint32_t out = 0;
    for (std::size_t i = 0; i < (is(ie, IeType::PdrId) ? 2U : 4U); ++i) {
        out = out << 8U | ie.value[i];
    }
    return out;
}

Bytes id_value(const Ie& ie, std::uint32_t id) {
    return is(ie, IeType::PdrId) ? pfcp_core::encode_pdr_id(static_cast<std::uint16_t>(id))
                                 : pfcp_core::encode_far_id(id);
}

bool is_id(const Ie& ie) {
    return is(ie, IeType::PdrId) || is(ie, IeType::QerId) || is(ie, IeType::UrrId);
}

Bytes moved(const std::vector<Ie>& ies, std::int64_t by) {
    Bytes out;
    for (const auto& ie : ies) {
        if (is_id(ie)) {
            const auto id = static_cast<std::int64_t>(id_in(ie)) + by;
            if (id < 0) {
                throw Invalid("an ID that this SMF did not give");
            }
            put(out, static_cast<IeType>(ie.type), id_value(ie, static_cast<std::uint32_t>(id)));
        } else {
            put(out, ie);
        }
    }
    return out;
}

bool from_ue(const std::vector<Ie>& pdi) {
    const auto side = pfcp_core::decode_interface_value(needed(pdi, IeType::SourceInterface).value);
    if (side != pfcp_core::InterfaceValue::Access && side != pfcp_core::InterfaceValue::Core) {
        throw Invalid("a PDR with another source interface than access or core");
    }
    return side == pfcp_core::InterfaceValue::Access;
}

Bytes forwarding_far(std::uint32_t id, pfcp_core::InterfaceValue to) {
    Bytes parameters;
    put(parameters, IeType::DestinationInterface, pfcp_core::encode_destination_interface(to));
    Bytes out;
    put(out, IeType::FarId, pfcp_core::encode_far_id(id));
    put(out, IeType::ApplyAction, pfcp_core::encode_apply_action_forward());
    put(out, IeType::ForwardingParameters, parameters);
    return out;
}

// What both Session Establishment Requests have (Table 7.5.2.1-1, D.2.1).
void add_establishment(Bytes& out, const Anchor& anchor, bool local_anchor) {
    put(out, IeType::NodeId, pfcp_core::encode_node_id_ipv4(anchor.node));
    put(out, IeType::FSeid, pfcp_core::encode_f_seid_ipv4({anchor.cp_seid, anchor.node}));
    put(out, IeType::CreateFar, forwarding_far(kUplinkFar, pfcp_core::InterfaceValue::Core));
    put(out, IeType::CreateFar, forwarding_far(kDownlinkFar, pfcp_core::InterfaceValue::Access));
    Bytes uplink;
    put(uplink, IeType::TrafficEndpointId, {kUplinkEndpoint});
    put(out, IeType::CreateTrafficEndpoint, uplink);
    Bytes downlink;
    put(downlink, IeType::TrafficEndpointId, {kDownlinkEndpoint});
    if (local_anchor) {
        put(downlink,
            IeType::UeIpAddress,
            pfcp_core::encode_ue_ip_address(
                {.ipv4 = anchor.ue.ipv4, .ipv6 = anchor.ue.ipv6_prefix, .destination = true}));
    }
    put(out, IeType::CreateTrafficEndpoint, downlink);
}

Bytes from_local_anchor_pdr() {
    Bytes pdi;
    put(pdi,
        IeType::SourceInterface,
        pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Core));
    put(pdi, IeType::TrafficEndpointId, {kDownlinkEndpoint});
    Bytes out;
    put(out, IeType::PdrId, pfcp_core::encode_pdr_id(kFromLocalAnchorPdr));
    put(out, IeType::Precedence, pfcp_core::encode_precedence(kLastPrecedence));
    put(out, IeType::Pdi, pdi);
    put(out, IeType::FarId, pfcp_core::encode_far_id(kDownlinkFar));
    return out;
}

// One of this SMF's own Create PDRs, as Annex D has it: `policy` with its URR and QERs.
Bytes anchor_pdr(const std::vector<Ie>& pdr, bool policy) {
    const auto pdi = children(needed(pdr, IeType::Pdi).value);
    const bool uplink = from_ue(pdi);
    Bytes detection;
    put(detection, needed(pdi, IeType::SourceInterface));
    put(detection, IeType::TrafficEndpointId, {uplink ? kUplinkEndpoint : kDownlinkEndpoint});
    for (const auto& ie : pdi) {
        if (is(ie, IeType::SdfFilter) || is(ie, IeType::Qfi)) {
            put(detection, ie);
        }
    }
    Bytes out;
    for (const auto& ie : pdr) {
        if (is(ie, IeType::PdrId)) {
            put(out, IeType::PdrId, id_value(ie, id_in(ie) + kFirstAnchorId));
        } else if (is(ie, IeType::Pdi)) {
            put(out, IeType::Pdi, detection);
        } else if (is(ie, IeType::FarId)) {
            put(out, IeType::FarId, pfcp_core::encode_far_id(uplink ? kUplinkFar : kDownlinkFar));
        } else if (is(ie, IeType::QerId) || is(ie, IeType::UrrId)) {
            // The Session-AMBR's QER is the I-SMF's (TS 23.501 5.7.1.8).
            if (policy && !(is(ie, IeType::QerId) && id_in(ie) == pcc::kSessionQerId)) {
                put(out, static_cast<IeType>(ie.type), id_value(ie, id_in(ie) + kFirstAnchorId));
            }
        } else if (!is(ie, IeType::OuterHeaderRemoval)) {
            put(out, ie);
        }
    }
    return out;
}

void forget(std::vector<std::uint32_t>& ids, std::uint32_t id) {
    std::erase(ids, id);
}

Bytes with_id(IeType type, const Bytes& id) {
    Bytes out;
    put(out, type, id);
    return out;
}

// From the IEs of an answer or a report: the usage reports with the anchor's own URR IDs, and
// everything else as it is.
Bytes with_own_urrs(const std::vector<Ie>& ies) {
    Bytes out;
    for (const auto& ie : ies) {
        const bool usage = is(ie, IeType::UsageReport) ||
                           is(ie, IeType::UsageReportSessionModification) ||
                           is(ie, IeType::UsageReportSessionDeletion);
        if (usage) {
            put(out,
                static_cast<IeType>(ie.type),
                moved(children(ie.value), -static_cast<std::int64_t>(kFirstAnchorId)));
        } else {
            put(out, ie);
        }
    }
    return out;
}

// The rules of one message for the local anchor, for a UPF that is the uplink classifier as well.
void merge(const N4Message& message,
           const pfcp_core::UeAddresses& ue,
           Installed& installed,
           Bytes& out) {
    const auto ies = children(message.ies);
    const auto anchors_id = [](const std::vector<Ie>& group, IeType type) {
        const auto id = id_in(needed(group, type));
        if (id < kFirstAnchorId) {
            throw Invalid("an ID below 256, which are the I-SMF's");
        }
        return id;
    };
    // First: which PDRs the Session-AMBR is for.
    for (const auto& ie : ies) {
        if (is(ie, IeType::CreateQer)) {
            const auto qer = children(ie.value);
            const auto id = anchors_id(qer, IeType::QerId);
            installed.qers.push_back(id);
            if (pfcp_core::find_ie(qer, static_cast<std::uint16_t>(IeType::Gbr)) != nullptr) {
                installed.gbr_qers.push_back(id);
            }
        }
    }
    for (const auto& ie : ies) {
        if (is(ie, IeType::CreateFar)) {
            const auto far = children(ie.value);
            anchors_id(far, IeType::FarId);
            if (needed(far, IeType::ApplyAction).value !=
                pfcp_core::encode_apply_action_forward()) {
                throw Invalid("a FAR that does not forward");
            }
        } else if (is(ie, IeType::CreatePdr)) {
            const auto pdr = children(ie.value);
            const auto pdi = children(needed(pdr, IeType::Pdi).value);
            const bool uplink = from_ue(pdi);
            anchors_id(pdr, IeType::FarId);
            Bytes detection;
            put(detection, needed(pdi, IeType::SourceInterface));
            if (uplink) {
                put(detection, IeType::TrafficEndpointId, {pcc::kN3EndpointId});
            } else {
                put(detection,
                    IeType::UeIpAddress,
                    pfcp_core::encode_ue_ip_address(
                        {.ipv4 = ue.ipv4, .ipv6 = ue.ipv6_prefix, .destination = true}));
            }
            bool any = false;
            for (const auto& part : pdi) {
                if (is(part, IeType::SdfFilter)) {
                    const auto filter = pfcp_core::decode_sdf_filter(part.value);
                    if (!filter.has_value() || !filter->flow_description.has_value()) {
                        throw Invalid("an SDF filter without a flow description");
                    }
                    installed.flows.push_back(*filter->flow_description);
                    put(detection, part);
                    any = true;
                } else if (is(part, IeType::Qfi)) {
                    put(detection, part);
                }
            }
            if (!any) {
                throw Invalid("a PDR without an SDF filter, which would take all packets");
            }
            Bytes rule;
            bool guaranteed = false;
            for (const auto& part : pdr) {
                if (is(part, IeType::Pdi)) {
                    put(rule, IeType::Pdi, detection);
                    if (uplink) {
                        put(rule,
                            IeType::OuterHeaderRemoval,
                            pfcp_core::encode_outer_header_removal_gtpu_ipv4());
                    }
                } else if (is(part, IeType::FarId)) {
                    put(rule,
                        IeType::FarId,
                        pfcp_core::encode_far_id(uplink ? pcc::kLocalFarId : pcc::kDownlinkFarId));
                } else {
                    guaranteed =
                        guaranteed || (is(part, IeType::QerId) &&
                                       std::ranges::find(installed.gbr_qers, id_in(part)) !=
                                           installed.gbr_qers.end());
                    put(rule, part);
                }
            }
            if (!guaranteed) {
                put(rule, IeType::QerId, pfcp_core::encode_qer_id(pcc::kSessionQerId));
            }
            installed.pdrs.push_back(anchors_id(pdr, IeType::PdrId));
            put(out, IeType::CreatePdr, rule);
        } else if (is(ie, IeType::CreateUrr)) {
            installed.urrs.push_back(anchors_id(children(ie.value), IeType::UrrId));
            put(out, ie);
        } else if (is(ie, IeType::CreateQer)) {
            put(out, ie);
        } else if (is(ie, IeType::UpdateUrr)) {
            anchors_id(children(ie.value), IeType::UrrId);
            put(out, ie);
        } else if (is(ie, IeType::UpdateQer)) {
            anchors_id(children(ie.value), IeType::QerId);
            put(out, ie);
        } else if (is(ie, IeType::RemovePdr)) {
            forget(installed.pdrs, anchors_id(children(ie.value), IeType::PdrId));
            put(out, ie);
        } else if (is(ie, IeType::RemoveUrr)) {
            forget(installed.urrs, anchors_id(children(ie.value), IeType::UrrId));
            put(out, ie);
        } else if (is(ie, IeType::RemoveQer)) {
            const auto id = anchors_id(children(ie.value), IeType::QerId);
            forget(installed.qers, id);
            forget(installed.gbr_qers, id);
            put(out, ie);
        } else if (!is(ie, IeType::NodeId) && !is(ie, IeType::FSeid) &&
                   !is(ie, IeType::CreateTrafficEndpoint)) {
            throw Invalid("PFCP IE " + std::to_string(ie.type) + " is not supported here");
        }
    }
}

// The message for the classifier: it is the same UPF, which finds the flows with the PDRs of the
// local anchor. Only rules that would be lost that way are refused.
void check_classifier_rules(const N4Message& message) {
    for (const auto& ie : children(message.ies)) {
        if (is(ie, IeType::CreateQer) || is(ie, IeType::UpdateQer) || is(ie, IeType::CreateUrr) ||
            is(ie, IeType::UpdateUrr)) {
            throw Invalid("QERs and URRs are supported in the rules of the local anchor only");
        }
    }
}

} // namespace

void add_to(json& body,
            std::vector<sbi_core::multipart::Part>& parts,
            const std::vector<N4Message>& messages) {
    for (std::size_t i = 0; i < messages.size() && i < kMembers.size(); ++i) {
        const auto& message = messages[i];
        const std::string member = kMembers[i];
        const auto* type =
            std::ranges::find(kTypes, message.type, [](const auto& t) { return t.first; });
        if (type == kTypes.end()) {
            continue;
        }
        body[member] = {{"n4MessageType", type->second},
                        {"n4MessagePayload", {{"contentId", member}}}};
        if (!message.dnai.empty()) {
            body[member]["n4DnaiInfo"] = {{"dnai", message.dnai}};
        }
        pfcp_core::Header header;
        header.has_seid = true;
        header.seid = message.seid;
        header.message_type = message.type;
        header.sequence_number = message.sequence_number;
        auto pdu = pfcp_core::encode_header(header, static_cast<std::uint16_t>(message.ies.size()));
        pdu.insert(pdu.end(), message.ies.begin(), message.ies.end());
        sbi_core::multipart::Part part;
        part.content_type = "application/vnd.3gpp.pfcp";
        part.content_id = member;
        part.body.assign(pdu.begin(), pdu.end());
        parts.push_back(std::move(part));
    }
}

tl::expected<std::vector<N4Message>, std::string> read_from(const std::string& content_type,
                                                            const std::string& text) {
    std::vector<N4Message> out;
    if (!sbi_core::multipart::is_multipart_related(content_type)) {
        return out;
    }
    const auto parts = sbi_core::multipart::parse(content_type, text);
    if (!parts.has_value() || parts->empty()) {
        return tl::make_unexpected("a multipart message that cannot be read");
    }
    const auto body = json::parse(parts->front().body, nullptr, false);
    for (const char* member : kMembers) {
        if (!body.is_object() || !body.contains(member)) {
            continue;
        }
        try {
            const auto& info = body.at(member);
            const auto name = info.at("n4MessageType").get<std::string>();
            const auto id = info.at("n4MessagePayload").at("contentId").get<std::string>();
            const auto part =
                std::ranges::find_if(*parts, [&](const auto& one) { return one.content_id == id; });
            const auto* type =
                std::ranges::find_if(kTypes, [&](const auto& t) { return name == t.second; });
            if (part == parts->end() || type == kTypes.end()) {
                return tl::make_unexpected(std::string(member) + ": no message of a known type");
            }
            const Bytes pdu(part->body.begin(), part->body.end());
            std::size_t offset = 0;
            std::uint16_t length = 0;
            const auto header = pfcp_core::decode_header(pdu, offset, length);
            if (!header.has_value() || header->message_type != type->first ||
                offset + length > pdu.size()) {
                return tl::make_unexpected(std::string(member) + ": not a " + name);
            }
            const auto from = pdu.begin() + static_cast<std::ptrdiff_t>(offset);
            out.push_back({.type = header->message_type,
                           .dnai = info.contains("n4DnaiInfo")
                                       ? info.at("n4DnaiInfo").at("dnai").get<std::string>()
                                       : std::string{},
                           .seid = header->seid,
                           .sequence_number = header->sequence_number,
                           .ies = Bytes(from, from + length)});
        } catch (const json::exception& e) {
            return tl::make_unexpected(std::string(member) + ": " + e.what());
        }
    }
    return out;
}

tl::expected<std::vector<N4Message>, std::string> rules_for_i_smf(const Anchor& anchor,
                                                                  const Bytes& ies) {
    N4Message classifier{.type = anchor.first ? MessageType::SessionEstablishmentRequest
                                              : MessageType::SessionModificationRequest,
                         .dnai = {},
                         .seid = 0,
                         .sequence_number = 0,
                         .ies = {}};
    auto local = classifier;
    local.dnai = anchor.dnai;
    try {
        if (anchor.first) {
            add_establishment(classifier.ies, anchor, /*local_anchor=*/false);
            put(classifier.ies, IeType::CreatePdr, from_local_anchor_pdr());
            add_establishment(local.ies, anchor, /*local_anchor=*/true);
        }
        for (const auto& ie : children(ies)) {
            const auto group = children(ie.value);
            const auto type = static_cast<IeType>(ie.type);
            if (is(ie, IeType::CreatePdr)) {
                put(local.ies, type, anchor_pdr(group, /*policy=*/true));
                if (from_ue(children(needed(group, IeType::Pdi).value))) {
                    put(classifier.ies, type, anchor_pdr(group, /*policy=*/false));
                }
            } else if (is(ie, IeType::RemovePdr)) {
                const auto value = moved(group, kFirstAnchorId);
                put(local.ies, type, value);
                if (id_in(needed(group, IeType::PdrId)) < pcc::kFirstDownlinkPdrId) {
                    put(classifier.ies, type, value);
                }
            } else if ((is(ie, IeType::CreateQer) || is(ie, IeType::UpdateQer) ||
                        is(ie, IeType::RemoveQer)) &&
                       id_in(needed(group, IeType::QerId)) == pcc::kSessionQerId) {
                continue; // the I-SMF gets the Session-AMBR in sessionAmbr
            } else if (is(ie, IeType::CreateQer) || is(ie, IeType::UpdateQer) ||
                       is(ie, IeType::RemoveQer) || is(ie, IeType::CreateUrr) ||
                       is(ie, IeType::UpdateUrr) || is(ie, IeType::RemoveUrr)) {
                put(local.ies, type, moved(group, kFirstAnchorId));
            } else {
                throw Invalid("PFCP IE " + std::to_string(ie.type) + " has no place on N16a");
            }
        }
    } catch (const Invalid& e) {
        return tl::make_unexpected(std::string(e.what()));
    }
    std::vector<N4Message> out;
    if (!classifier.ies.empty()) {
        out.push_back(std::move(classifier));
    }
    if (!local.ies.empty()) {
        out.push_back(std::move(local));
    }
    return out;
}

std::vector<N4Message> deletion_for_i_smf(const std::string& dnai) {
    const N4Message classifier{.type = MessageType::SessionDeletionRequest,
                               .dnai = {},
                               .seid = 0,
                               .sequence_number = 0,
                               .ies = {}};
    auto local = classifier;
    local.dnai = dnai;
    return {classifier, local};
}

std::optional<Bytes> answer_of_i_smf(const std::vector<N4Message>& answers) {
    try {
        std::optional<Bytes> out;
        for (const auto& answer : answers) {
            const auto ies = children(answer.ies);
            const auto cause = pfcp_core::decode_cause(needed(ies, IeType::Cause).value);
            if (!answer.dnai.empty() || cause != pfcp_core::Cause::RequestAccepted) {
                out = with_own_urrs(ies);
            }
            if (cause != pfcp_core::Cause::RequestAccepted) {
                break;
            }
        }
        return out;
    } catch (const Invalid&) {
        return std::nullopt;
    }
}

std::optional<Bytes> report_of_i_smf(const Bytes& ies) {
    try {
        return with_own_urrs(children(ies));
    } catch (const Invalid&) {
        return std::nullopt;
    }
}

std::optional<Bytes> deletion_answer(const Bytes& last_report) {
    const auto own = report_of_i_smf(last_report);
    if (!own.has_value() || own->empty()) {
        return std::nullopt;
    }
    Bytes out;
    put(out, IeType::Cause, pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
    const auto ies = pfcp_core::decode_ies(*own);
    for (const auto& ie : ies.value_or(std::vector<Ie>{})) {
        if (is(ie, IeType::UsageReport)) {
            put(out, IeType::UsageReportSessionDeletion, ie.value);
        }
    }
    return out;
}

Bytes last_report(const Bytes& upf) {
    Bytes out;
    put(out, IeType::ReportType, pfcp_core::encode_report_type_usage_report());
    const auto ies = pfcp_core::decode_ies(upf);
    for (const auto& ie : ies.value_or(std::vector<Ie>{})) {
        if (is(ie, IeType::UsageReportSessionModification)) {
            put(out, IeType::UsageReport, ie.value);
        }
    }
    return out;
}

json to_json(const Installed& installed) {
    return {{"pdrs", installed.pdrs},
            {"qers", installed.qers},
            {"urrs", installed.urrs},
            {"gbrQers", installed.gbr_qers},
            {"flows", installed.flows}};
}

Installed installed_from(const json& stored) {
    using Ids = std::vector<std::uint32_t>;
    return {.pdrs = stored.value("pdrs", Ids{}),
            .qers = stored.value("qers", Ids{}),
            .urrs = stored.value("urrs", Ids{}),
            .gbr_qers = stored.value("gbrQers", Ids{}),
            .flows = stored.value("flows", std::vector<std::string>{})};
}

tl::expected<Bytes, std::string> rules_for_upf(const std::vector<N4Message>& messages,
                                               const pfcp_core::UeAddresses& ue,
                                               Installed& installed) {
    Bytes out;
    try {
        for (const auto& message : messages) {
            const bool deletion = message.type == MessageType::SessionDeletionRequest;
            if (!deletion && message.type != MessageType::SessionEstablishmentRequest &&
                message.type != MessageType::SessionModificationRequest) {
                throw Invalid("a PFCP message that is not for an I-SMF");
            }
            if (message.dnai.empty()) {
                check_classifier_rules(message);
            } else if (!deletion) {
                merge(message, ue, installed, out);
            } else {
                for (const auto id : installed.pdrs) {
                    put(out,
                        IeType::RemovePdr,
                        with_id(IeType::PdrId,
                                pfcp_core::encode_pdr_id(static_cast<std::uint16_t>(id))));
                }
                for (const auto id : installed.urrs) {
                    put(out,
                        IeType::RemoveUrr,
                        with_id(IeType::UrrId, pfcp_core::encode_urr_id(id)));
                }
                for (const auto id : installed.qers) {
                    put(out,
                        IeType::RemoveQer,
                        with_id(IeType::QerId, pfcp_core::encode_qer_id(id)));
                }
                installed = {};
            }
        }
    } catch (const Invalid& e) {
        return tl::make_unexpected(std::string(e.what()));
    }
    return out;
}

std::vector<N4Message> answers_to(const std::vector<N4Message>& messages,
                                  std::uint64_t anchor_seid,
                                  std::uint64_t up_seid,
                                  const std::array<std::uint8_t, 4>& node,
                                  bool accepted,
                                  const Bytes& upf) {
    std::vector<N4Message> out;
    for (const auto& message : messages) {
        N4Message answer{.type = static_cast<MessageType>(static_cast<int>(message.type) + 1),
                         .dnai = message.dnai,
                         .seid = anchor_seid,
                         .sequence_number = message.sequence_number,
                         .ies = {}};
        const bool establishment = message.type == MessageType::SessionEstablishmentRequest;
        if (establishment) {
            put(answer.ies, IeType::NodeId, pfcp_core::encode_node_id_ipv4(node));
        }
        put(answer.ies,
            IeType::Cause,
            pfcp_core::encode_cause(accepted ? pfcp_core::Cause::RequestAccepted
                                             : pfcp_core::Cause::RequestRejected));
        if (establishment && accepted) {
            put(answer.ies, IeType::FSeid, pfcp_core::encode_f_seid_ipv4({up_seid, node}));
        }
        // The UPF got a modification, whatever the anchor's message was.
        const auto ies = pfcp_core::decode_ies(upf);
        for (const auto& ie : ies.value_or(std::vector<Ie>{})) {
            if (!message.dnai.empty() && is(ie, IeType::UsageReportSessionModification)) {
                put(answer.ies,
                    message.type == MessageType::SessionDeletionRequest
                        ? IeType::UsageReportSessionDeletion
                        : IeType::UsageReportSessionModification,
                    ie.value);
            }
        }
        out.push_back(std::move(answer));
    }
    return out;
}

} // namespace smf::offload
