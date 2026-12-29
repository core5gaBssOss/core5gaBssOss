#include "ambient_iot.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace nef {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Response;

namespace {

bool are_areas(const json& value) {
    return value.is_array() && !value.empty() && std::ranges::all_of(value, [](const json& area) {
               return area.is_object() && area.contains("plmnId") && area.contains("aiotAreaCode");
           });
}

Response failed(const std::string& detail) { // TS 29.522 table 5.45.7.3-1
    return problem_response(500, "Internal Server Error", detail, "UNSPECIFIED_FAILURE");
}

// TS 29.522 4.4.49.2: the AIOTF's application error with the corresponding one of this API.
Response relayed(const std::optional<sbi_core::http2::ClientResponse>& answer) {
    if (!answer.has_value()) {
        return failed("no AIOTF answered");
    }
    const auto problem = json::parse(answer->body, nullptr, false);
    const auto text = [&](const char* name) {
        const auto it = problem.is_object() ? problem.find(name) : problem.end();
        return it != problem.end() && it->is_string() ? it->get<std::string>() : std::string{};
    };
    const auto cause = text("cause");
    if (answer->status == 400) {
        return problem_response(
            400, "Bad Request", text("detail"), cause.empty() ? "MANDATORY_IE_INCORRECT" : cause);
    }
    // 401 and a 403 of the framework are between the NEF and the AIOTF.
    if (answer->status == 403 && cause == "APP_DATA_TOO_LONG") {
        return problem_response(403, "Forbidden", text("detail"), cause);
    }
    if (answer->status == 403 && (cause == "AF_NOT_AUTHORIZED" || cause == "AIOT_TARGETS_ERROR" ||
                                  cause == "INVALID_AGGR_TIME_INVERTAVAL")) {
        return problem_response(403, "Forbidden", text("detail"), "AF_NOT_AUTHORIZED");
    }
    return failed("the AIOTF did not do it: HTTP " + std::to_string(answer->status));
}

} // namespace

tl::expected<AmbientIotSettings, std::string> parse_ambient_iot(const json& setting) {
    AmbientIotSettings out;
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    try {
        for (const auto& [key, value] : setting.items()) {
            if (key == "aiotfs") {
                for (const auto& entry : value) {
                    AmbientIotSettings::Aiotf aiotf{entry.at("base_url").get<std::string>(),
                                                    entry.at("areas")};
                    if (aiotf.base_url.empty() || !are_areas(aiotf.areas)) {
                        return tl::unexpected("aiotfs: a base_url and areas are needed");
                    }
                    out.aiotfs.push_back(std::move(aiotf));
                }
            } else if (key == "external_areas") {
                for (const auto& [id, areas] : value.items()) {
                    if (!are_areas(areas)) {
                        return tl::unexpected("external_areas: " + id + " has no areas");
                    }
                    out.external_areas[id] = areas;
                }
            } else if (key == "max_operations") {
                out.max_operations = value.get<std::size_t>();
            } else if (key == "max_duration_seconds") {
                out.max_duration = std::chrono::seconds(value.get<std::int64_t>());
            } else {
                return tl::unexpected("unknown setting " + key);
            }
        }
    } catch (const json::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    if (out.max_operations < 1 || out.max_duration.count() < 1) {
        return tl::unexpected("max_operations and max_duration_seconds must be at least 1");
    }
    return out;
}

AmbientIot::AmbientIot(AmbientIotSettings settings, std::string callback, Post post, Notify notify)
    : settings_(std::move(settings)), callback_(std::move(callback)), post_(std::move(post)),
      notify_(std::move(notify)) {}

Response AmbientIot::request(const std::string& operation, const json& wanted) {
    if (!wanted.contains("extTargetArea") && !wanted.contains("targetDevices")) {
        return problem_response(400,
                                "Bad Request",
                                "extTargetArea or targetDevices is needed",
                                "MANDATORY_IE_MISSING",
                                {{.param = "/extTargetArea", .reason = "missing"}});
    }
    // As TS29569_Naiotf_AIoT.yaml has it, without what is between the AF and the NEF.
    json body = wanted;
    body.erase("extTargetArea");
    body.erase("suppFeat");
    body.erase("msgSize"); // gone since TS 29.522 V19.7.0

    std::vector<std::pair<std::string, json>> parts; // by AIOTF: its URL and the areas there
    if (wanted.contains("extTargetArea")) {
        const auto& area = wanted.at("extTargetArea");
        if (!area.contains("extAreaIds")) {
            return failed("this NEF knows External Area Identifiers only");
        }
        json areas = json::array();
        for (const auto& id : area.at("extAreaIds")) {
            const auto it = settings_.external_areas.find(id.get<std::string>());
            if (it == settings_.external_areas.end()) {
                return failed("an External Area Identifier that is not known");
            }
            for (const auto& one : it->second) {
                if (std::ranges::find(areas, one) == areas.end()) {
                    areas.push_back(one);
                }
            }
        }
        for (const auto& aiotf : settings_.aiotfs) {
            json here = json::array();
            std::ranges::copy_if(areas, std::back_inserter(here), [&](const json& one) {
                return std::ranges::find(aiotf.areas, one) != aiotf.areas.end();
            });
            if (!here.empty()) {
                parts.emplace_back(aiotf.base_url, std::move(here));
            }
        }
    } else {
        for (const auto& aiotf : settings_.aiotfs) {
            parts.emplace_back(aiotf.base_url, json());
        }
    }
    if (parts.empty()) {
        return failed("no AIOTF for this request");
    }

    const auto id = sbi_core::generate_uuid_v4();
    {
        const std::lock_guard lock(mutex_);
        if (operations_.size() >= settings_.max_operations) {
            return problem_response(503,
                                    "Service Unavailable",
                                    "too many Ambient IoT operations (max_operations)",
                                    "NF_CONGESTION");
        }
        auto& op = operations_[id];
        op.af_id = wanted.at("afId").get<std::string>();
        op.notify_uri = wanted.at("notifUri").get<std::string>();
        op.until = std::chrono::steady_clock::now() + settings_.max_duration;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            op.running.insert(std::to_string(i));
        }
    }
    std::optional<sbi_core::http2::ClientResponse> refusal;
    std::vector<std::string> refused;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto part = std::to_string(i);
        body["notifUri"] = callback_ + "/" + id + "/" + part;
        if (!parts[i].second.is_null()) {
            body["targetArea"] = {{"areaIds", parts[i].second}};
        }
        auto answer = post_(parts[i].first + "/naiotf-aiot/v1/" + operation, body);
        if (!answer.has_value() || answer->status != 200) {
            spdlog::warn("nef: the AIOTF {} refuses an operation of AF {}: {}",
                         parts[i].first,
                         wanted.at("afId").get<std::string>(),
                         answer.has_value() ? "HTTP " + std::to_string(answer->status)
                                            : "no answer");
            refused.push_back(part);
            refusal = std::move(answer);
        }
    }
    const std::lock_guard lock(mutex_);
    if (refused.size() == parts.size()) {
        operations_.erase(id);
        return relayed(refusal);
    }
    if (const auto it = operations_.find(id); it != operations_.end()) {
        for (const auto& part : refused) {
            it->second.running.erase(part);
        }
        if (it->second.running.empty()) { // the others have ended meanwhile
            tell_the_end(id, it->second);
            operations_.erase(it);
        }
    }
    return Response::json(200, json{{"afTransId", id}}.dump());
}

Response
AmbientIot::notified(const std::string& operation, const std::string& part, const json& told) {
    const std::lock_guard lock(mutex_);
    const auto it = operations_.find(operation);
    if (it == operations_.end() || !it->second.running.contains(part)) {
        return problem_response(404, "Not Found", "no such operation", std::nullopt);
    }
    auto& op = it->second;
    if (told.contains("devicesRepData")) {
        if (!tell(op, {{"afTransId", operation}, {"devicesRepData", told.at("devicesRepData")}})) {
            // The AIOTF sends it again.
            return problem_response(
                503, "Service Unavailable", "too many notifications wait", "NF_CONGESTION");
        }
        op.told_any = true;
    }
    if (told.contains("failCause")) {
        op.fail_cause = told.at("failCause").get<std::string>();
    }
    if (told.value("lastRepInd", false)) {
        op.running.erase(part);
        if (op.running.empty()) {
            tell_the_end(operation, op);
            operations_.erase(it);
        }
    }
    Response out;
    out.status = 204;
    return out;
}

void AmbientIot::expire() {
    const auto now = std::chrono::steady_clock::now();
    const std::lock_guard lock(mutex_);
    std::erase_if(operations_, [&](const auto& entry) {
        if (entry.second.until > now) {
            return false;
        }
        spdlog::warn("nef: Ambient IoT operation {} took too long", entry.first);
        tell_the_end(entry.first, entry.second);
        return true;
    });
}

bool AmbientIot::tell(const Operation& op, const json& notification) {
    return worker_.try_post([this, af = op.af_id, uri = op.notify_uri, notification] {
        try {
            notify_(af, uri, notification);
        } catch (const std::exception& e) {
            spdlog::error("nef: an Ambient IoT notification to AF {}: {}", af, e.what());
        }
    });
}

bool AmbientIot::tell_the_end(const std::string& id, const Operation& op) {
    json last{{"afTransId", id}, {"lastRepInd", true}};
    if (!op.told_any) {
        last["failCause"] = op.fail_cause;
    }
    const bool told = tell(op, last);
    if (!told) {
        spdlog::warn("nef: the end of Ambient IoT operation {} is not told to AF {}: queue full",
                     id,
                     op.af_id);
    }
    return told;
}

} // namespace nef
