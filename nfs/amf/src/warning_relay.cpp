#include "warning_relay.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/multipart.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <set>
#include <thread>

namespace amf {

using nlohmann::json;
using sbi_core::http2::Response;
namespace warning = ::ngap::warning;

namespace {

constexpr const char* kAreas = "PWS-BCAL";   // the areas of a broadcast, TS 29.518 6.1.6.3.4
constexpr const char* kRestarted = "PWS-RF"; // a restart or a failure
constexpr std::size_t kMostAsked = 1000;

// Table 6.1.6.2.47-1
enum NamfCause { kInvalidValue = 2, kAreaNotValid = 4, kUnrecognised = 5, kMissing = 6 };

Response refuse(int status, const std::string& detail, const char* cause, NamfCause namf_cause) {
    const auto problem = sbi_core::http2::problem_response(
        status, status == 404 ? "Not Found" : "Bad Request", detail, cause);
    return Response::json(status,
                          json{{"error", json::parse(problem.body)},
                               {"pwsErrorInfo", {{"namfCause", static_cast<int>(namf_cause)}}}}
                              .dump());
}

// GlobalRanNodeId and Tai as one text, whatever the case of their hexadecimal digits.
std::string key_of(const json& value) {
    auto text = value.dump();
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}
std::set<std::string> keys_of(const json& data, const char* list) {
    std::set<std::string> out;
    for (const auto& item : data.value(list, json::array())) {
        out.insert(key_of(item));
    }
    return out;
}

} // namespace

WarningRelay::WarningRelay(ngap::GnbAssociationRegistry& gnbs,
                           NonUeN2SubscriptionStore& subscriptions,
                           sbi_core::http2::TlsConfig tls)
    : gnbs_(gnbs), subscriptions_(subscriptions), client_(std::move(tls)) {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

Response WarningRelay::transfer(const json& data, const std::vector<std::uint8_t>& ngap) {
    const auto& container = data.at("n2Information");
    if (!container.contains("pwsInfo")) {
        return refuse(400, "pwsInfo is missing", "MANDATORY_IE_MISSING", kMissing);
    }
    const auto& info = container.at("pwsInfo");
    const auto message = warning::read(ngap);
    if (!message.has_value() || !message->request) {
        return refuse(400,
                      "the N2 information is neither a WRITE-REPLACE WARNING REQUEST nor a PWS "
                      "CANCEL REQUEST",
                      "MANDATORY_IE_INCORRECT",
                      kUnrecognised);
    }
    if (info.at("messageIdentifier").get<int>() != message->message_id ||
        info.at("serialNumber").get<int>() != message->serial ||
        info.at("pwsContainer").value("ngapMessageType", message->procedure) !=
            message->procedure) {
        return refuse(400,
                      "pwsInfo and the N2 information are about different messages",
                      "MANDATORY_IE_INCORRECT",
                      kInvalidValue);
    }
    const auto nodes = keys_of(data, "globalRanNodeList");
    const auto rat = data.value("ratSelector", "");
    if (nodes.empty() && rat.empty()) {
        return refuse(400, "ratSelector is missing", "MANDATORY_IE_MISSING", kMissing);
    }
    auto unknown = nodes.empty() ? keys_of(data, "taiList") : std::set<std::string>{};
    const auto wanted = unknown;

    // Before the first gNB can answer.
    const auto nf_id = info.value("nfId", "");
    const bool send_response = info.value("sendRanResponse", false);
    {
        const std::lock_guard lock(mutex_);
        std::erase_if(asked_, [&](const Asked& a) {
            return a.procedure == message->procedure && a.message_id == message->message_id &&
                   a.serial == message->serial;
        });
        if (asked_.size() >= kMostAsked) {
            asked_.pop_front();
        }
        asked_.push_back({message->procedure,
                          message->message_id,
                          message->serial,
                          nf_id,
                          info.value("omcId", ""),
                          send_response});
    }
    const auto sent = gnbs_.send_to(
        [&](const ngap::RanNodeInfo& node) {
            if (!nodes.empty()) {
                return nodes.contains(key_of(node.id));
            }
            bool serves = wanted.empty();
            for (const auto& tai : node.tais) {
                serves = serves || wanted.contains(key_of(tai));
                unknown.erase(key_of(tai));
            }
            return serves && rat == "NR"; // no ng-eNB is ever registered (NG Setup)
        },
        ngap);
    spdlog::info("amf: warning message {:04x}/{:04x}, NGAP procedure {}: sent to {} gNBs",
                 message->message_id,
                 message->serial,
                 message->procedure,
                 sent);
    if (sent == 0 && !wanted.empty() && unknown.size() == wanted.size()) {
        return refuse(
            404, "no gNB serves these tracking areas", "CONTEXT_NOT_FOUND", kAreaNotValid);
    }

    json answer{{"ngapMessageType", message->procedure},
                {"serialNumber", message->serial},
                {"messageIdentifier", message->message_id}};
    if (data.contains("taiList") && nodes.empty()) {
        for (const auto& tai : data.at("taiList")) {
            if (unknown.contains(key_of(tai))) {
                answer["unknownTaiList"].push_back(tai);
            }
        }
    }
    if (send_response && !subscribed(kAreas, nf_id)) {
        answer["n2PwsSubMissInd"] = true;
    }
    return Response::json(
        200, json{{"result", "N2_INFO_TRANSFER_INITIATED"}, {"pwsRspData", answer}}.dump());
}

std::string WarningRelay::subscribe(const sbi_gen::NonUeN2InfoSubscriptionCreateData& data) {
    auto id = subscriptions_.create(data);
    if (data.nfId.has_value()) {
        const json wanted = data;
        for (const auto& [other, existing] : subscriptions_.snapshot()) {
            const json earlier = existing;
            if (other != id && earlier.value("nfId", json()) == wanted.at("nfId") &&
                earlier.at("n2InformationClass") == wanted.at("n2InformationClass")) {
                subscriptions_.remove(other);
            }
        }
    }
    return id;
}

bool WarningRelay::subscribed(const char* information_class, const std::string& nf_id) {
    return std::ranges::any_of(subscriptions_.snapshot(), [&](const auto& entry) {
        const json subscription = entry.second;
        return subscription.at("n2InformationClass") == information_class &&
               (nf_id.empty() || subscription.value("nfId", nf_id) == nf_id);
    });
}

void WarningRelay::from_gnb(const json& node, const std::vector<std::uint8_t>& pdu) {
    const auto message = warning::read(pdu);
    if (!message.has_value() || message->request) {
        spdlog::warn("amf-ngap: a warning message from a gNB that cannot be read, ignoring");
        return;
    }
    json info{{"messageIdentifier", message->message_id},
              {"serialNumber", message->serial},
              {"pwsContainer",
               {{"ngapMessageType", message->procedure}, {"ngapData", {{"contentId", "n2"}}}}}};
    if (message->procedure == warning::kPwsRestart || message->procedure == warning::kPwsFailure) {
        spdlog::warn("amf-ngap: gNB {}: {} of warnings in {} cells",
                     node.dump(),
                     message->procedure == warning::kPwsRestart ? "restart" : "failure",
                     message->cells.size());
        notify(kRestarted, {}, info, pdu);
        return;
    }
    std::optional<Asked> asked;
    {
        const std::lock_guard lock(mutex_);
        const auto it = std::ranges::find_if(asked_, [&](const Asked& a) {
            return a.procedure == message->procedure && a.message_id == message->message_id &&
                   a.serial == message->serial;
        });
        if (it != asked_.end()) {
            asked = *it;
        }
    }
    // The trace record of TS 23.041 9.1.3.5.2 step 9.
    spdlog::info("amf-ngap: warning message {:04x}/{:04x}, NGAP procedure {}: gNB {}, {} cells, "
                 "OMC {}",
                 message->message_id,
                 message->serial,
                 message->procedure,
                 node.dump(),
                 message->cells.size(),
                 asked.has_value() && !asked->omc_id.empty() ? asked->omc_id : "-");
    if (!asked.has_value() || !asked->send_response) {
        return;
    }
    if (!message->has_area_list) {
        info["bcEmptyAreaList"] = json::array({node});
    }
    notify(kAreas, asked->nf_id, info, pdu);
}

void WarningRelay::notify(const char* information_class,
                          const std::string& nf_id,
                          const json& pws_info,
                          const std::vector<std::uint8_t>& pdu) {
    for (const auto& [id, data] : subscriptions_.snapshot()) {
        const json subscription = data;
        if (subscription.at("n2InformationClass") != information_class ||
            (!nf_id.empty() && subscription.value("nfId", nf_id) != nf_id)) {
            continue;
        }
        json notification{{"n2NotifySubscriptionId", id},
                          {"n2InfoContainer",
                           {{"n2InformationClass", information_class}, {"pwsInfo", pws_info}}}};
        if (subscription.contains("notifCorrelationId")) {
            notification["notifCorrelationId"] = subscription.at("notifCorrelationId");
        }
        const auto uri = subscription.at("n2NotifyCallbackUri").get<std::string>();
        if (!worker_.try_post(
                [this, uri, notification, body = std::string(pdu.begin(), pdu.end())] {
                    send(uri, notification, body);
                })) {
            spdlog::error("amf: too many notifications about warnings wait, one to {} is lost",
                          uri);
        }
    }
}

void WarningRelay::send(const std::string& uri, const json& data, const std::string& pdu) {
    const auto body = sbi_core::multipart::encode({{"application/json", std::nullopt, data.dump()},
                                                   {"application/vnd.3gpp.ngap", "n2", pdu}});
    constexpr int kAttempts = 3;
    for (int attempt = 1; attempt <= kAttempts; ++attempt) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = uri;
        req.headers.emplace("content-type", body.content_type_header);
        req.body = body.body;
        const auto resp = client_.send(req);
        if (resp.has_value() && resp->status < 500) {
            if (resp->status >= 300) {
                spdlog::warn("amf: {} refuses a notification: HTTP {}", uri, resp->status);
            }
            return;
        }
        spdlog::warn("amf: a notification about a warning to {}, attempt {}: {}",
                     uri,
                     attempt,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        std::this_thread::sleep_for(std::chrono::milliseconds(200 * attempt));
    }
}

} // namespace amf
