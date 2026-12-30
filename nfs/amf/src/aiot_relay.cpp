#include "aiot_relay.hpp"

#include "sbi_core/json_body.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <ngap_core/aiot.hpp>
#include <utility>

#include "n2_notification.hpp"

namespace amf {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Response;
namespace aiot = ::ngap::aiot;

namespace {

Response wrong(const std::string& attribute, const std::string& why) {
    return problem_response(400,
                            "Bad Request",
                            attribute + ": " + why,
                            "MANDATORY_IE_INCORRECT",
                            {sbi_core::invalid_body_ie(json::json_pointer("/" + attribute), why)});
}

} // namespace

AiotRelay::AiotRelay(ngap::GnbAssociationRegistry& gnbs,
                     std::size_t most_sessions,
                     sbi_core::http2::TlsConfig tls)
    : gnbs_(gnbs), most_sessions_(most_sessions), client_(std::move(tls)) {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

Response AiotRelay::transfer(const json& request, const std::vector<std::uint8_t>& ngap) {
    const auto kind = aiot::kind_of(request.at("aiotMessageType").get<std::string>());
    if (kind != aiot::Kind::InventoryRequest && kind != aiot::Kind::CommandRequest &&
        kind != aiot::Kind::SessionReleaseCommand) {
        return wrong("aiotMessageType", "not a message to an NG-RAN node");
    }
    if (request.at("aiotMessage").at("ngapMessageType") != aiot::procedure_of(*kind)) {
        return wrong("aiotMessage/ngapMessageType", "not the procedure of aiotMessageType");
    }
    if (ngap.empty()) {
        return wrong("aiotMessage/aiotNgapData", "there is no such binary part");
    }
    aiot::Message message{.kind = *kind,
                          .aiotf = request.at("aiotfId").get<std::string>(),
                          .correlation = request.at("correlationId").get<std::uint16_t>(),
                          .transfer = ngap};
    if (kind == aiot::Kind::CommandRequest) {
        const auto device = request.value("ranAiotDeviceNgapId", json());
        if (!device.is_number_integer() || device.get<std::int64_t>() < 0 ||
            device.get<std::int64_t>() > 0xFFFFFFFF) {
            return wrong("ranAiotDeviceNgapId", "a command needs one, of 32 bits");
        }
        message.device = device.get<std::uint32_t>();
    }
    const auto pdu = aiot::encode(message);
    if (pdu.empty()) {
        return wrong("aiotfId", "cannot be coded");
    }
    const auto node = lower_case(request.at("ranNodeId"));
    const Key key{node, message.aiotf, message.correlation};
    bool is_new = false;
    { // before the gNB can answer
        const std::lock_guard lock(mutex_);
        is_new = !sessions_.contains(key);
        if (is_new && sessions_.size() >= most_sessions_) {
            return problem_response(503,
                                    "Service Unavailable",
                                    "too many Ambient IoT sessions (aiot_max_sessions)",
                                    "NF_CONGESTION");
        }
        sessions_[key] = request.at("notifUri").get<std::string>();
    }
    const auto sent = gnbs_.send_to(
        [&](const ngap::RanNodeInfo& gnb) { return lower_case(gnb.id) == node; }, pdu);
    if (sent == 0) {
        if (is_new) {
            const std::lock_guard lock(mutex_);
            sessions_.erase(key);
        }
        return problem_response(
            504, "Gateway Timeout", "no connection to this NG-RAN node", "TARGET_NF_NOT_REACHABLE");
    }
    spdlog::info("amf: Ambient IoT session {} of AIOTF {}: {} to gNB {}",
                 message.correlation,
                 message.aiotf,
                 aiot::name_of(*kind),
                 node);
    Response out;
    out.status = 204;
    return out;
}

bool AiotRelay::from_gnb(const json& node, const std::vector<std::uint8_t>& pdu) {
    const auto message = aiot::read(pdu);
    if (!message.has_value()) {
        return false;
    }
    const auto* name = aiot::name_of(message->kind);
    const Key key{lower_case(node), message->aiotf, message->correlation};
    std::string uri;
    {
        const std::lock_guard lock(mutex_);
        const auto it = sessions_.find(key);
        if (it == sessions_.end()) {
            spdlog::warn("amf-ngap: {} of an Ambient IoT session {} that is not known, ignoring",
                         name,
                         message->correlation);
            return true;
        }
        uri = it->second;
        // TS 23.369 6.2.4.3: what is told below is the last of this session.
        if (message->kind == aiot::Kind::InventoryFailure ||
            message->kind == aiot::Kind::SessionReleaseComplete) {
            sessions_.erase(it);
        }
    }
    const json notification{{"aiotMessageType", name},
                            {"aiotMessage",
                             {{"ngapMessageType", aiot::procedure_of(message->kind)},
                              {"aiotNgapData", {{"contentId", "n2"}}}}}};
    if (!worker_.try_post([this, uri, notification, transfer = message->transfer] {
            post_n2(client_, uri, notification, transfer);
        })) {
        spdlog::error("amf: too many Ambient IoT messages wait, one to {} is lost", uri);
    }
    return true;
}

void AiotRelay::forget(const json& node) {
    const auto gnb = lower_case(node);
    const std::lock_guard lock(mutex_);
    const auto gone = std::erase_if(
        sessions_, [&](const auto& entry) { return std::get<0>(entry.first) == gnb; });
    if (gone > 0) {
        spdlog::warn("amf: {} Ambient IoT sessions ended with the connection of gNB {}", gone, gnb);
    }
}

std::size_t AiotRelay::sessions() {
    const std::lock_guard lock(mutex_);
    return sessions_.size();
}

} // namespace amf
