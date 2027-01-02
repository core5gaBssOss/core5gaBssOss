#include "ims_parameters.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "TS29522_ImsParamProvision.hpp"
#include "discovery.hpp"

namespace nef {
namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using Response = sbi_core::http2::Response;

Response not_there() {
    return problem_response(404,
                            "Not Found",
                            "the application function has no such provisioning",
                            "RESOURCE_URI_STRUCTURE_NOT_FOUND");
}
Response no_content() {
    Response out;
    out.status = 204;
    return out;
}
json user_of(const json& data) {
    return data.value("imsData", json::object()).value("tgtUeId", json());
}

} // namespace

ImsParameters::ImsParameters(nf_config::StateMap& kept, Settings settings, MbsTmgis::Send send)
    : settings_(std::move(settings)), send_(std::move(send)), kept_(kept, settings_.most) {}

std::optional<json> ImsParameters::mine(const std::string& caller, const std::string& id) const {
    auto found = kept_.get(id);
    return found && found->at("caller") == caller ? std::optional(found->at("data")) : std::nullopt;
}

// One application function has one entry for a user at the IMS AS.
bool ImsParameters::is_taken(const json& wanted, const std::string& but) const {
    const auto all = kept_.all();
    return !user_of(wanted).is_null() && std::ranges::any_of(all, [&](const auto& one) {
        const auto& data = one.second.at("data");
        return one.first != but && data.at("afId") == wanted.at("afId") &&
               user_of(data) == user_of(wanted);
    });
}

std::optional<Response> ImsParameters::at_ims_as(const char* method, const json& data) const {
    if (user_of(data).is_null()) {
        return std::nullopt; // only features were negotiated
    }
    const bool removes = std::string_view(method) == "DELETE";
    json entry = json::object();
    if (const auto& ims = data.at("imsData"); ims.contains("rcdPropData")) {
        entry["rcdProp"] = ims.at("rcdPropData");
    }
    const auto path =
        "/nimsas-ipp/v1/" +
        sbi_core::uri::encode_path_segment("impu-" + user_of(data).get<std::string>()) +
        "/ims-pp-data-store/" +
        sbi_core::uri::encode_path_segment(data.at("afId").get<std::string>());
    for (const auto& root : service_roots(send_, settings_.nrf_base, "IMS_AS", "nimsas-ipp")) {
        const auto resp = send_(method, root + path, removes ? "" : entry.dump());
        if (!resp.has_value() || resp->status >= 500) {
            spdlog::warn("nef: an IMS AS did not take a card (status={})", resp ? resp->status : 0);
            continue; // any of them can do it: the HSS keeps it
        }
        if (resp->status < 300 || (removes && resp->status == 404)) {
            return std::nullopt;
        }
        const auto problem = json::parse(resp->body, nullptr, false);
        if ((resp->status == 400 || resp->status == 403 || resp->status == 404) &&
            problem.is_object()) {
            Response out;
            out.status = static_cast<int>(resp->status);
            out.headers.emplace("content-type", "application/problem+json");
            out.body = problem.dump();
            return out;
        }
    }
    return problem_response(
        500, "Internal Server Error", "no IMS application server takes it now", "SYSTEM_FAILURE");
}

Response ImsParameters::create(const std::string& caller, const json& wanted) {
    const auto all = kept_.all();
    if (static_cast<std::size_t>(std::ranges::count_if(all, [&](const auto& one) {
            return one.second.at("caller") == caller;
        })) >= settings_.most_of_one) {
        return problem_response(403,
                                "Forbidden",
                                "the application function has reached its number of them",
                                "QUOTA_EXCEEDED"); // TS 29.122
    }
    if (is_taken(wanted, "")) {
        return problem_response(
            403, "Forbidden", "there is one for this user already: change that one", std::nullopt);
    }
    if (auto no = at_ims_as("PUT", wanted)) {
        return *no;
    }
    const auto id = kept_.add({{"caller", caller}, {"data", wanted}});
    if (!id) {
        at_ims_as("DELETE", wanted);
        return problem_response(500,
                                "Internal Server Error",
                                "the NEF has no room for more of them",
                                "INSUFFICIENT_RESOURCES");
    }
    auto out = Response::json(201, wanted.dump());
    out.headers.emplace("location", settings_.self_base + "/3gpp-ims-pp/v1/pp/" + *id);
    return out;
}

Response ImsParameters::list(const std::string& caller) const {
    auto out = json::array();
    for (const auto& [id, record] : kept_.all()) {
        if (record.at("caller") == caller) {
            out.push_back(record.at("data"));
        }
    }
    return Response::json(200, out.dump());
}

Response ImsParameters::get(const std::string& caller, const std::string& id) const {
    const auto data = mine(caller, id);
    return data ? Response::json(200, data->dump()) : not_there();
}

Response
ImsParameters::replace(const std::string& caller, const std::string& id, const json& wanted) {
    const auto before = mine(caller, id);
    if (!before) {
        return not_there();
    }
    if (wanted.at("afId") != before->at("afId")) {
        return problem_response(
            400, "Bad Request", "afId cannot be changed", "MANDATORY_IE_INCORRECT");
    }
    if (is_taken(wanted, id)) {
        return problem_response(
            403, "Forbidden", "there is another one for this user", std::nullopt);
    }
    if (auto no = at_ims_as("PUT", wanted)) {
        return *no;
    }
    kept_.replace(id, {{"caller", caller}, {"data", wanted}});
    if (user_of(*before) != user_of(wanted)) {
        if (auto no = at_ims_as("DELETE", *before)) {
            return *no; // it shows the card still: the caller may try again
        }
    }
    return Response::json(200, wanted.dump());
}

Response
ImsParameters::patch(const std::string& caller, const std::string& id, const json& changes) {
    auto data = mine(caller, id);
    if (!data) {
        return not_there();
    }
    try {
        // The generated type refuses what the YAML does not allow.
        *data = json(data->patch(changes).get<sbi_gen::ImsPpData>());
    } catch (const std::exception& e) {
        return problem_response(400,
                                "Bad Request",
                                std::string("Invalid JSON Patch: ") + e.what(),
                                "INVALID_MSG_FORMAT");
    }
    return replace(caller, id, *data);
}

Response ImsParameters::remove(const std::string& caller, const std::string& id) {
    const auto data = mine(caller, id);
    if (!data) {
        return not_there();
    }
    if (auto no = at_ims_as("DELETE", *data)) {
        return *no;
    }
    kept_.remove(id);
    return no_content();
}

} // namespace nef
