#include "handover.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "downlink_rule.hpp"
#include "ngap_core/ngap_codec.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"

extern "C" {
#include <GTPTunnel.h>
#include <HandoverCommandTransfer.h>
#include <HandoverRequestAcknowledgeTransfer.h>
#include <HandoverRequiredTransfer.h>
#include <QosFlowItemWithDataForwarding.h>
#include <QosFlowListWithDataForwarding.h>
#include <QosFlowToBeForwardedItem.h>
#include <QosFlowToBeForwardedList.h>
#include <UPTransportLayerInformation.h>
}

namespace smf::handover {

namespace {

using pfcp_core::IeType;
using Bytes = std::vector<std::uint8_t>;

void put(Bytes& out, IeType type, const Bytes& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

template <typename T> auto decode(const asn_TYPE_descriptor_t& type, const Bytes& bytes) {
    const auto free = [&type](T* p) { ASN_STRUCT_FREE(type, p); };
    return std::unique_ptr<T, decltype(free)>(static_cast<T*>(::ngap::decode_value(&type, bytes)),
                                              free);
}

std::optional<Tunnel> read_tunnel(const UPTransportLayerInformation_t* info) {
    if (info == nullptr || info->present != UPTransportLayerInformation_PR_gTPTunnel ||
        info->choice.gTPTunnel == nullptr) {
        return std::nullopt;
    }
    const auto& gtp = *info->choice.gTPTunnel;
    if (gtp.transportLayerAddress.size != 4 || gtp.gTP_TEID.size != 4) {
        return std::nullopt;
    }
    Tunnel out;
    std::copy_n(gtp.transportLayerAddress.buf, 4, out.ipv4.begin());
    for (int i = 0; i < 4; ++i) {
        out.teid = (out.teid << 8) | gtp.gTP_TEID.buf[i];
    }
    return out;
}

} // namespace

tl::expected<Settings, std::string> parse_settings(const nlohmann::json& smf_config) {
    Settings out;
    const auto it = smf_config.find("handover");
    if (it == smf_config.end()) {
        return out;
    }
    try {
        out.indirect_forwarding = it->value("indirect_forwarding", out.indirect_forwarding);
        const auto release = it->value("forwarding_release_milliseconds",
                                       std::int64_t{out.forwarding_release_milliseconds});
        if (release < 100 || release > 60000) {
            return tl::unexpected(
                std::string("handover.forwarding_release_milliseconds must be 100 to 60000"));
        }
        out.forwarding_release_milliseconds = static_cast<std::uint32_t>(release);
    } catch (const nlohmann::json::exception& e) {
        return tl::unexpected(std::string("handover: ") + e.what());
    }
    return out;
}

nlohmann::json to_json(const Tunnel& tunnel) {
    return {{"teid", tunnel.teid}, {"ipv4", tunnel.ipv4}};
}

std::optional<Tunnel> tunnel_from(const nlohmann::json& context, const char* key) {
    const auto it = context.find(key);
    if (it == context.end() || !it->is_object()) {
        return std::nullopt;
    }
    return Tunnel{it->at("teid").get<std::uint32_t>(),
                  it->at("ipv4").get<std::array<std::uint8_t, 4>>()};
}

std::optional<bool> direct_path_available(const Bytes& transfer) {
    const auto decoded =
        decode<HandoverRequiredTransfer_t>(asn_DEF_HandoverRequiredTransfer, transfer);
    if (decoded == nullptr) {
        return std::nullopt;
    }
    return decoded->directForwardingPathAvailability != nullptr &&
           *decoded->directForwardingPathAvailability ==
               DirectForwardingPathAvailability_direct_path_available;
}

tl::expected<TargetAnswer, std::string> decode_request_acknowledge(const Bytes& transfer) {
    const auto decoded = decode<HandoverRequestAcknowledgeTransfer_t>(
        asn_DEF_HandoverRequestAcknowledgeTransfer, transfer);
    if (decoded == nullptr) {
        return tl::unexpected(std::string("not decodable"));
    }
    const auto downlink = read_tunnel(decoded->dL_NGU_UP_TNLInformation);
    if (!downlink.has_value()) {
        return tl::unexpected(std::string("no IPv4 GTP-U tunnel for the downlink"));
    }
    TargetAnswer out;
    out.downlink = *downlink;
    out.forwarding = read_tunnel(decoded->dLForwardingUP_TNLInformation);
    const auto* flows = decoded->qosFlowSetupResponseList;
    for (int i = 0; flows != nullptr && i < flows->list.count; ++i) {
        const auto* flow = flows->list.array[i];
        if (flow != nullptr && flow->dataForwardingAccepted != nullptr) {
            out.forwarded_qfis.push_back(static_cast<std::uint8_t>(flow->qosFlowIdentifier));
        }
    }
    return out;
}

Bytes encode_command(const std::optional<Tunnel>& forwarding, const Bytes& qfis) {
    HandoverCommandTransfer_t command{};
    if (forwarding.has_value() && !qfis.empty()) {
        auto* tunnel = static_cast<GTPTunnel_t*>(std::calloc(1, sizeof(GTPTunnel_t)));
        tunnel->gTP_TEID.buf = static_cast<std::uint8_t*>(std::malloc(4));
        tunnel->gTP_TEID.size = 4;
        for (int i = 0; i < 4; ++i) {
            tunnel->gTP_TEID.buf[i] = static_cast<std::uint8_t>(forwarding->teid >> (24 - 8 * i));
        }
        tunnel->transportLayerAddress.buf = static_cast<std::uint8_t*>(std::malloc(4));
        tunnel->transportLayerAddress.size = 4;
        std::copy_n(forwarding->ipv4.begin(), 4, tunnel->transportLayerAddress.buf);
        auto* info = static_cast<UPTransportLayerInformation_t*>(
            std::calloc(1, sizeof(UPTransportLayerInformation_t)));
        info->present = UPTransportLayerInformation_PR_gTPTunnel;
        info->choice.gTPTunnel = tunnel;
        command.dLForwardingUP_TNLInformation = info;

        command.qosFlowToBeForwardedList = static_cast<QosFlowToBeForwardedList_t*>(
            std::calloc(1, sizeof(QosFlowToBeForwardedList_t)));
        for (const auto qfi : qfis) {
            auto* item = static_cast<QosFlowToBeForwardedItem_t*>(
                std::calloc(1, sizeof(QosFlowToBeForwardedItem_t)));
            item->qosFlowIdentifier = qfi;
            ASN_SEQUENCE_ADD(&command.qosFlowToBeForwardedList->list, item);
        }
    }
    auto bytes = ::ngap::encode_value(&asn_DEF_HandoverCommandTransfer, &command);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_HandoverCommandTransfer, &command);
    return bytes;
}

Bytes build_switch_ies(const Tunnel& gnb, bool end_marker) {
    constexpr std::uint8_t kSndem = 0x02; // TS 29.244 8.2.31
    Bytes parameters;
    put(parameters,
        IeType::OuterHeaderCreation,
        pfcp_core::encode_outer_header_creation_gtpu_ipv4(gnb.teid, gnb.ipv4));
    if (end_marker) {
        put(parameters, IeType::PfcpSmReqFlags, {kSndem});
    }
    Bytes far;
    put(far, IeType::FarId, pfcp_core::encode_far_id(kDlFarId));
    put(far, IeType::ApplyAction, pfcp_core::encode_apply_action_forward());
    put(far, IeType::UpdateForwardingParameters, parameters);
    Bytes ies;
    put(ies, IeType::UpdateFar, far);
    return ies;
}

Bytes build_forwarding_ies(const Tunnel& target) {
    constexpr std::uint32_t kPrecedence = 100; // the only rule of its F-TEID
    const auto access = pfcp_core::InterfaceValue::Access;
    Bytes pdi;
    put(pdi, IeType::SourceInterface, pfcp_core::encode_source_interface(access));
    put(pdi, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4());
    Bytes pdr;
    put(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(kForwardingPdrId));
    put(pdr, IeType::Precedence, pfcp_core::encode_precedence(kPrecedence));
    put(pdr, IeType::Pdi, pdi);
    put(pdr, IeType::FarId, pfcp_core::encode_far_id(kForwardingFarId));
    Bytes parameters;
    put(parameters, IeType::DestinationInterface, pfcp_core::encode_destination_interface(access));
    put(parameters,
        IeType::OuterHeaderCreation,
        pfcp_core::encode_outer_header_creation_gtpu_ipv4(target.teid, target.ipv4));
    Bytes far;
    put(far, IeType::FarId, pfcp_core::encode_far_id(kForwardingFarId));
    put(far, IeType::ApplyAction, pfcp_core::encode_apply_action_forward());
    put(far, IeType::ForwardingParameters, parameters);
    Bytes ies;
    put(ies, IeType::CreatePdr, pdr);
    put(ies, IeType::CreateFar, far);
    return ies;
}

Bytes build_forwarding_removal_ies() {
    Bytes pdr;
    put(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(kForwardingPdrId));
    Bytes far;
    put(far, IeType::FarId, pfcp_core::encode_far_id(kForwardingFarId));
    Bytes ies;
    put(ies, IeType::RemovePdr, pdr);
    put(ies, IeType::RemoveFar, far);
    return ies;
}

Later::Later() : thread_([this] { run(); }) {}

Later::~Later() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    changed_.notify_all();
    thread_.join();
}

void Later::run_after(std::chrono::milliseconds delay, std::function<void()> work) {
    {
        const std::lock_guard lock(mutex_);
        waiting_.emplace(std::chrono::steady_clock::now() + delay, std::move(work));
    }
    changed_.notify_all();
}

void Later::run() {
    std::unique_lock lock(mutex_);
    while (!stop_) {
        if (waiting_.empty()) {
            changed_.wait(lock);
            continue;
        }
        const auto due = waiting_.begin()->first;
        if (std::chrono::steady_clock::now() < due) {
            changed_.wait_until(lock, due);
            continue;
        }
        const auto work = std::move(waiting_.begin()->second);
        waiting_.erase(waiting_.begin());
        lock.unlock();
        try {
            work();
        } catch (const std::exception& e) {
            spdlog::warn("smf: delayed work failed: {}", e.what());
        }
        lock.lock();
    }
}

} // namespace smf::handover
