#include "policy_control.hpp"

#include "sbi_core/nf_service.hpp"

#include <spdlog/spdlog.h>

#include <utility>

namespace mbsmf {
namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;

constexpr const char* kService = "npcf-mbspolicycontrol";

Refusal no_pcf() {
    return {.status = 500, .cause = "SYSTEM_FAILURE", .why = "no PCF answers for the session"};
}

// Table 6.2.7.3-1 of TS 29.532 has the causes of the PCF.
Refusal refusal_of(const std::optional<ClientResponse>& resp) {
    const auto status = resp.has_value() ? static_cast<int>(resp->status) : 0;
    const auto problem = resp.has_value() ? json::parse(resp->body, nullptr, false) : json();
    const auto cause = problem.is_object() ? problem.value("cause", std::string{}) : std::string{};
    if ((status != 400 && status != 403) || cause.empty()) {
        spdlog::warn("mbsmf: the PCF did not decide on a session (status={})", status);
        return no_pcf();
    }
    return {.status = status, .cause = cause, .why = problem.value("detail", "the PCF refuses it")};
}

std::optional<std::string> find_pcf(const std::string& nrf_base, const Send& send) {
    const auto resp = send("GET",
                           nrf_base +
                               "/nnrf-disc/v1/nf-instances?target-nf-type=PCF"
                               "&requester-nf-type=MB_SMF&service-names=" +
                               kService,
                           "");
    const auto found =
        resp.has_value() && resp->status == 200 ? json::parse(resp->body, nullptr, false) : json();
    if (!found.is_object()) {
        return std::nullopt;
    }
    for (const auto& profile : found.value("nfInstances", json::array())) {
        for (const char* key : {"nfServiceList", "nfServices"}) {
            for (const auto& service : profile.value(key, json::array())) {
                if (service.value("serviceName", "") == kService) {
                    if (auto root = sbi_core::nrf::service_api_root(profile, service)) {
                        return root;
                    }
                }
            }
        }
    }
    return std::nullopt;
}

// The decision in an MbsPolicyData; nothing: it is none.
std::optional<json> decision_of(const std::string& body) {
    const auto data = json::parse(body, nullptr, false);
    return data.is_object() ? std::optional(data.value("mbsPolicies", json())) : std::nullopt;
}

} // namespace

Policies policies_of_pcf(std::string nrf_base, Send send) {
    Policies out;
    out.create = [nrf_base = std::move(nrf_base),
                  send](const json& context) -> tl::expected<Policies::Made, Refusal> {
        const auto root = find_pcf(nrf_base, send);
        if (!root.has_value()) {
            spdlog::warn("mbsmf: the NRF names no PCF for multicast and broadcast sessions");
            return tl::unexpected(no_pcf());
        }
        const auto resp = send("POST", *root + "/" + kService + "/v1/mbs-policies", context.dump());
        if (!resp.has_value() || resp->status != 201) {
            return tl::unexpected(refusal_of(resp));
        }
        const auto location = resp->headers.find("location");
        auto decision = decision_of(resp->body);
        if (location == resp->headers.end() || !decision.has_value()) {
            return tl::unexpected(no_pcf());
        }
        const auto& at = location->second;
        return Policies::Made{.ref = at.starts_with('/') ? *root + at : at,
                              .decision = *std::move(decision)};
    };
    out.update = [send](const std::string& ref, const json& change) -> tl::expected<json, Refusal> {
        const auto resp = send("POST", ref + "/update", change.dump());
        if (!resp.has_value() || resp->status != 200) {
            return tl::unexpected(refusal_of(resp));
        }
        auto decision = decision_of(resp->body);
        if (!decision.has_value()) {
            return tl::unexpected(no_pcf());
        }
        return *std::move(decision);
    };
    out.remove = [send](const std::string& ref) {
        const auto resp = send("DELETE", ref, "");
        if (!resp.has_value() || (resp->status != 204 && resp->status != 404)) {
            spdlog::warn("mbsmf: the PCF may still hold {} (status={})",
                         ref,
                         resp.has_value() ? resp->status : 0);
        }
    };
    return out;
}

void OwnRules::set(mbs_policy::Rules rules) {
    const std::lock_guard lock(mutex_);
    rules_ = std::move(rules);
}

tl::expected<json, Refusal> OwnRules::decide(const json& service_info) const {
    const std::lock_guard lock(mutex_);
    return mbs_policy::decide(rules_, service_info).map_error([](const auto& no) {
        return Refusal{.status = no.status, .cause = no.cause, .why = no.why};
    });
}

Policies own_policies(const std::shared_ptr<OwnRules>& rules) {
    const auto decide = [rules](const json& from) -> tl::expected<json, Refusal> {
        return from.contains("mbsServInfo") ? rules->decide(from.at("mbsServInfo"))
                                            : tl::expected<json, Refusal>(json());
    };
    return {.create = [decide](const json& context) -> tl::expected<Policies::Made, Refusal> {
                return decide(context).map([](const json& decision) {
                    return Policies::Made{.ref = "", .decision = decision};
                });
            },
            .update = [decide](const std::string&, const json& change) { return decide(change); },
            .remove = [](const std::string&) {}};
}

} // namespace mbsmf
