#include "ue_policy_reports.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace amf {

namespace {
constexpr std::size_t kMostWaiting = 10000;
constexpr const char* kConnectionState = "CON_STATE_CH"; // RequestTrigger of TS 29.525
} // namespace

bool wants_connection_state(const nlohmann::json& policy, bool before) {
    const auto triggers = policy.find("triggers");
    if (triggers == policy.end()) {
        return before;
    }
    return triggers->is_array() && std::ranges::any_of(*triggers, [](const auto& trigger) {
               return trigger == kConnectionState;
           });
}

UePolicyReports::UePolicyReports(std::string pcf_base,
                                 const std::string& nrf_base,
                                 const std::string& amf_instance_id,
                                 const sbi_core::http2::TlsConfig& tls)
    : pcf_base_(std::move(pcf_base)), client_(tls),
      oauth_(client_, nrf_base + "/oauth2/token", amf_instance_id, "npcf-ue-policy-control", "PCF"),
      worker_(kMostWaiting) {}

void UePolicyReports::set(const std::string& supi, const std::string& association, bool wanted) {
    const std::lock_guard lock(mutex_);
    if (wanted) {
        wanted_[supi] = association;
    } else if (const auto it = wanted_.find(supi);
               it != wanted_.end() && it->second == association) {
        wanted_.erase(it);
    }
}

void UePolicyReports::connection(const std::string& supi, bool connected) {
    std::string association;
    {
        const std::lock_guard lock(mutex_);
        const auto it = wanted_.find(supi);
        if (it == wanted_.end()) {
            return;
        }
        association = it->second;
    }
    if (!worker_.try_post(
            [this, supi, association, connected] { report(supi, association, connected); })) {
        spdlog::warn("amf: too many connection reports wait, the PCF of SUPI {} gets none", supi);
    }
}

void UePolicyReports::report(const std::string& supi,
                             const std::string& association,
                             bool connected) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("amf: no PCF token for the connection of SUPI {}: {}", supi, token.error());
        return;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = pcf_base_ + "/npcf-ue-policy-control/v1/policies/" +
              sbi_core::uri::encode_path_segment(association) + "/update";
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace("authorization", "Bearer " + *token);
    req.body = nlohmann::json{{"triggers", {kConnectionState}},
                              {"connectState", connected ? "CONNECTED" : "IDLE"}}
                   .dump();
    const auto resp = client_.send(req);
    if (!resp.has_value() || (resp->status != 200 && resp->status != 404)) {
        spdlog::warn("amf: the PCF did not take the connection state of SUPI {}: {}",
                     supi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return;
    }
    const auto answer = nlohmann::json::parse(resp->body, nullptr, false);
    if (resp->status == 404 || (answer.is_object() && !wants_connection_state(answer, true))) {
        set(supi, association, false);
    }
    spdlog::info("amf: the PCF knows that SUPI {} is {}", supi, connected ? "connected" : "idle");
}

} // namespace amf
