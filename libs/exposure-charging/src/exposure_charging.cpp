#include "exposure_charging/exposure_charging.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "TS26510_CommonData_grp.hpp" // ChargingDataRequest (TS32291_Nchf_ConvergedCharging.yaml)

namespace exposure_charging {

using nlohmann::json;

namespace {

constexpr std::string_view kAmbientIot = "/3gpp-aiot/";
// TS29522_UEId.yaml: the AF is in the body too.
const std::set<std::string> kAfInBody{"/3gpp-ims-pp/v1/pp",
                                      "/3gpp-ims-sm/v1/ims-sessions",
                                      "/3gpp-ims-sm/v1/ims-sessions/{sessionId}",
                                      "/3gpp-ueid/v1/retrieve",
                                      "/3gpp-ueid/v1/get-msisdn",
                                      "/3gpp-ueid/v1/verify-msisdn",
                                      "/3gpp-mbs-group-msg/v1/deliveries",
                                      "/3gpp-mbs-tmgi/v1/allocate",
                                      "/3gpp-mbs-tmgi/v1/deallocate",
                                      "/3gpp-mbs-session/v1/mbs-sessions",
                                      "/3gpp-mbs-session/v1/mbs-sessions/subscriptions"};

std::string prefixed(const std::string& value, std::string_view prefix) {
    return value.starts_with(prefix) ? value : std::string(prefix) + value;
}

// Of TS 29.122 (msisdn, externalId, externalGroupId) and TS 29.522 (gpsi, externalGroupId), as the
// Gpsi and ExternalGroupId of TS 29.571.
json user_of(const std::string& body) {
    json out = json::object();
    const auto parsed = json::parse(body, nullptr, false);
    if (!parsed.is_object()) {
        return out;
    }
    const auto text = [&](const char* name) {
        const auto it = parsed.find(name);
        return it != parsed.end() && it->is_string() ? it->get<std::string>() : std::string{};
    };
    if (const auto gpsi = text("gpsi"); !gpsi.empty()) {
        out["externalIndividualIdentifier"] = gpsi;
    } else if (const auto external = text("externalId"); !external.empty()) {
        out["externalIndividualIdentifier"] = prefixed(external, "extid-");
    } else if (const auto msisdn = text("msisdn"); !msisdn.empty()) {
        out["externalIndividualIdentifier"] = prefixed(msisdn, "msisdn-");
    }
    for (const char* name : {"externalGroupId", "extGroupId"}) { // the second: group messages
        if (const auto group = text(name); !group.empty()) {
            out["externalGroupIdentifier"] = prefixed(group, "extgroupid-");
        }
    }
    return out;
}

// The AF identifier in the path, or in the body for Ambient IoT (ADR-0981); empty when the API has
// none.
std::string af_of(const sbi_core::http2::Request& req, const std::string& route) {
    if (route.starts_with(kAmbientIot) || kAfInBody.contains(route)) {
        const auto body = json::parse(req.body, nullptr, false);
        const auto it = body.is_object() ? body.find("afId") : body.end();
        return it != body.end() && it->is_string() ? it->get<std::string>() : std::string{};
    }
    for (const auto* name : {"afId", "scsAsId"}) {
        if (const auto it = req.path_params.find(name); it != req.path_params.end()) {
            return it->second;
        }
    }
    return {};
}

std::string lower(std::string value) { // a UUID is compared without case (RFC 9562 clause 4)
    std::ranges::transform(
        value, value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

} // namespace

tl::expected<ApplicationFunctions, std::string> parse_application_functions(const json& setting) {
    ApplicationFunctions out;
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    for (const auto& [caller, identifiers] : setting.items()) {
        try {
            out[lower(caller)] = identifiers.get<std::set<std::string>>();
        } catch (const json::exception& e) {
            return tl::unexpected(caller + ": " + e.what());
        }
    }
    return out;
}

bool may_act_as(const ApplicationFunctions& functions,
                const sbi_core::http2::Request& req,
                const std::string& route) {
    const auto af = af_of(req, route);
    if (functions.empty() || af.empty() || !route.starts_with(kNefApis)) {
        return true;
    }
    const auto caller = functions.find(lower(req.token_sub));
    return caller != functions.end() && caller->second.contains(af);
}

tl::expected<ExposureChargingSettings, std::string> parse_exposure_charging(const json& setting) {
    ExposureChargingSettings out;
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    static const std::set<std::string> kKnown{"enabled",
                                              "chf_base_url",
                                              "mode",
                                              "no_answer",
                                              "rating_group",
                                              "rating_groups",
                                              "apis",
                                              "charge",
                                              "only_results",
                                              "timeout_ms",
                                              "retry_interval_ms",
                                              "workers",
                                              "max_queued"};
    for (const auto& [key, value] : setting.items()) {
        if (!kKnown.contains(key)) {
            return tl::unexpected("unknown setting " + key);
        }
    }
    try {
        const auto positive = [&](const char* name, std::int64_t fallback) {
            const auto value = setting.value(name, fallback);
            if (value < 1) {
                throw std::invalid_argument(std::string(name) + " must be at least 1");
            }
            return value;
        };
        const auto one_of = [&](const char* name, const char* first, const char* second) {
            const auto value = setting.value(name, first);
            if (value != first && value != second) {
                throw std::invalid_argument(std::string(name) + " must be " + first + " or " +
                                            second);
            }
            return value == second;
        };
        out.enabled = setting.value("enabled", false);
        out.chf_base_url = setting.value("chf_base_url", "");
        out.ask_first = one_of("mode", "PEC", "IEC");
        out.serve_without_answer = one_of("no_answer", "reject", "allow");
        out.rating_group = setting.value("rating_group", out.rating_group);
        out.rating_groups = setting.value("rating_groups", out.rating_groups);
        out.apis = setting.value("apis", out.apis);
        out.only_results = setting.value("only_results", out.only_results);
        const auto directions = std::exchange(out.charge, setting.value("charge", out.charge));
        for (const auto& direction : out.charge) {
            if (!directions.contains(direction)) {
                return tl::unexpected("charge: unknown value " + direction);
            }
        }
        auto& sending = out.sending;
        sending.timeout = std::chrono::milliseconds(positive("timeout_ms", 3000));
        sending.retry_interval = std::chrono::milliseconds(positive("retry_interval_ms", 2000));
        sending.workers = static_cast<std::size_t>(positive("workers", 2));
        sending.max_queued = static_cast<std::size_t>(positive("max_queued", 10000));
    } catch (const std::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    if (out.enabled && !out.chf_base_url.starts_with("https://") &&
        !out.chf_base_url.starts_with("http://")) {
        return tl::unexpected("chf_base_url is needed");
    }
    if (out.rating_group < 0 || out.rating_group > 0xFFFFFFFFLL) {
        return tl::unexpected("rating_group is out of range");
    }
    for (const auto& [api, group] : out.rating_groups) {
        if (group < 1 || group > 0xFFFFFFFFLL) {
            return tl::unexpected("rating_groups: " + api + " is out of range");
        }
    }
    // Without units the CHF has nothing to check the account for.
    if (out.enabled && out.ask_first && out.rating_group == 0) {
        return tl::unexpected("mode IEC needs a rating_group");
    }
    return out;
}

std::optional<ApiEvent> invocation_of(const sbi_core::http2::Request& req,
                                      const std::string& route,
                                      const std::string& apis) {
    if (!route.starts_with(apis)) {
        return std::nullopt;
    }
    ApiEvent out;
    out.af_id = af_of(req, route);
    if (out.af_id.empty()) {
        out.af_id = req.token_sub; // an API whose path does not name the AF
    }
    out.api = route.substr(1, route.find('/', 1) - 1);
    out.direction = "INVOCATION";
    out.operation = req.method;
    out.resource = route;
    out.user = user_of(req.body);
    return out;
}

json charging_request(const ApiEvent& event,
                      const std::string& nf_instance_id,
                      std::int64_t rating_group,
                      std::optional<int> result) {
    json info = event.user.is_object() ? event.user : json::object();
    info["aPIName"] = event.api;
    info["aPIDirection"] = event.direction;
    info["aPIOperation"] = {{"name", event.operation}, {"description", event.resource}};
    if (result.value_or(0) != 0) {
        info["aPIResultCode"] = *result;
    }
    json body{
        {"subscriberIdentifier", event.af_id},
        {"nfConsumerIdentification", {{"nodeFunctionality", "NEF"}, {"nFName", nf_instance_id}}},
        {"invocationTimeStamp", sbi_core::format_rfc3339(event.at)},
        {"invocationSequenceNumber", 1},
        {"oneTimeEvent", true},
        {"oneTimeEventType", result.has_value() ? "PEC" : "IEC"},
        {"nEFChargingInformation", info}};
    if (rating_group != 0) {
        json usage{{"ratingGroup", rating_group}};
        if (result.has_value()) {
            const bool done = *result >= 200 && *result < 400;
            usage["usedUnitContainer"] =
                json::array({{{"localSequenceNumber", 1}, {"serviceSpecificUnits", done ? 1 : 0}}});
        } else {
            usage["requestedUnit"] = {{"serviceSpecificUnits", 1}};
        }
        body["multipleUnitUsage"] = json::array({usage});
    }
    // Read back through the generated DTO, so a wrong shape fails here.
    return body.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>();
}

ExposureCharging::ExposureCharging(ExposureChargingSettings settings,
                                   std::string nf,
                                   std::string nf_instance_id,
                                   const std::string& nrf_base,
                                   sbi_core::http2::TlsConfig tls,
                                   std::string apis)
    : settings_(std::move(settings)), nf_(std::move(nf)),
      nf_instance_id_(std::move(nf_instance_id)), apis_(std::move(apis)),
      events_(settings_.sending, nf_, nf_instance_id_, nrf_base, std::move(tls)) {}

bool ExposureCharging::is_charged(const ApiEvent& event) const {
    const bool counts = settings_.only_results.contains(event.api)
                            ? event.direction == "NOTIFICATION" && event.has_result
                            : settings_.charge.contains(event.direction);
    return !event.af_id.empty() && counts &&
           (settings_.apis.empty() || settings_.apis.contains(event.api));
}

std::int64_t ExposureChargingSettings::rating_group_of(const std::string& api,
                                                       const std::string& direction) const {
    for (const auto& key : {api + ":" + direction, api}) {
        if (const auto own = rating_groups.find(key); own != rating_groups.end()) {
            return own->second;
        }
    }
    return rating_group;
}

void ExposureCharging::report(const ApiEvent& event, const std::string& key, int result) {
    events_.report({.chf_base_url = settings_.chf_base_url,
                    .body = charging_request(event,
                                             nf_instance_id_,
                                             settings_.rating_group_of(event.api, event.direction),
                                             result)
                                .dump(),
                    .idempotency_key = key,
                    .what = event.api + " of " + event.af_id});
}

std::optional<sbi_core::http2::Response> ExposureCharging::refused(const ApiEvent& event,
                                                                   const std::string& key) {
    const auto answer =
        events_.ask({.chf_base_url = settings_.chf_base_url,
                     .body = charging_request(event,
                                              nf_instance_id_,
                                              settings_.rating_group_of(event.api, event.direction),
                                              std::nullopt)
                                 .dump(),
                     .idempotency_key = key,
                     .what = {}});
    if (answer.has_value() && answer->status == 201) {
        return std::nullopt;
    }
    // Any other answer than a refusal is a CHF that does not work (TS 32.291 table 6.1.7.3-1).
    if (answer.has_value() && answer->status == 403) {
        spdlog::warn(
            "{}: the CHF refuses {} of AF {}: {}", nf_, event.api, event.af_id, answer->body);
        return sbi_core::http2::problem_response(403,
                                                 "Forbidden",
                                                 "the account of the AF does not cover the request",
                                                 "QUOTA_EXCEEDED"); // TS 29.122
    }
    spdlog::error("{}: no charging of {} of AF {}: {}",
                  nf_,
                  event.api,
                  event.af_id,
                  answer ? std::to_string(answer->status) + " " + answer->body : answer.error());
    return sbi_core::http2::problem_response(
        500, "Internal Server Error", "the request could not be charged", "SYSTEM_FAILURE");
}

sbi_core::http2::Response ExposureCharging::on_request(const sbi_core::http2::Request& req,
                                                       const std::string& route,
                                                       const sbi_core::http2::Handler& handler) {
    const auto event = invocation_of(req, route, apis_);
    if (!event.has_value() || !is_charged(*event)) {
        return handler(req);
    }
    const auto key = sbi_core::generate_uuid_v4();
    bool reported = false;
    if (settings_.ask_first) {
        if (auto no = refused(*event, key); !no.has_value()) {
            reported = true;
        } else if (no->status == 403 || !settings_.serve_without_answer) {
            return *std::move(no);
        }
    }
    auto response = handler(req);
    if (!reported) {
        report(*event, key, response.status);
    }
    return response;
}

bool ExposureCharging::on_notification(const ApiEvent& event, const std::function<int()>& deliver) {
    if (!is_charged(event)) {
        deliver();
        return true;
    }
    const auto key = sbi_core::generate_uuid_v4();
    bool reported = false;
    if (settings_.ask_first) {
        if (const auto no = refused(event, key); !no.has_value()) {
            reported = true;
        } else if (no->status == 403 || !settings_.serve_without_answer) {
            return false;
        }
    }
    const auto status = deliver();
    if (!reported) {
        report(event, key, status);
    }
    return true;
}

} // namespace exposure_charging
