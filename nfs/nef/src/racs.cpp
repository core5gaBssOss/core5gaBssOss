#include "racs.hpp"

#include "sbi_core/json_body.hpp"

#include <spdlog/spdlog.h>

#include "TS29122_RacsParameterProvisioning.hpp"

namespace nef {

using nlohmann::json;
using sbi_core::http2::problem_response;

namespace {

constexpr const char* kCollection = "/3gpp-racs-pp/v1/{scsAsId}/provisionings";
constexpr const char* kUcmf = "/nucmf-provisioning/v1/provisionings";

sbi_core::http2::Response no_such() {
    return problem_response(404, "Not Found", "No such RACS provisioning", std::nullopt);
}

// The UCMF's answer other than success, for the AF: ProblemDetails or an array of
// RacsFailureReport, which both APIs have.
sbi_core::http2::Response relayed(const sbi_core::http2::ClientResponse& from) {
    // 401 and 403 are about this NEF, 404 about a resource that the AF has.
    if (from.status == 401 || from.status == 403 || from.status == 404) {
        return problem_response(
            502, "Bad Gateway", "the UCMF answers " + std::to_string(from.status), std::nullopt);
    }
    sbi_core::http2::Response out;
    out.status = static_cast<int>(from.status);
    const auto type = from.headers.find("content-type");
    out.headers.emplace("content-type",
                        type != from.headers.end() ? type->second : "application/problem+json");
    out.body = from.body;
    return out;
}

// A RacsProvisioningData of the UCMF's RacsData.
json for_af(const std::string& body, const std::string& self) {
    auto out = json::parse(body);
    out.erase("suppFeat"); // of the other API
    out["self"] = self;
    return out;
}

} // namespace

RacsProvisioning::RacsProvisioning(std::string ucmf_base,
                                   std::string self_base,
                                   const std::string& nrf_base,
                                   const std::string& nef_instance_id,
                                   sbi_core::http2::Client& client,
                                   AfDocumentStore& store)
    : ucmf_base_(std::move(ucmf_base)), self_base_(std::move(self_base)), client_(client),
      oauth_(client, nrf_base + "/oauth2/token", nef_instance_id, "nucmf-provisioning", "UCMF"),
      store_(store) {}

tl::expected<sbi_core::http2::ClientResponse, sbi_core::http2::Response>
RacsProvisioning::ask(const char* method, const std::string& url, const std::string& body) {
    if (ucmf_base_.empty()) {
        return tl::make_unexpected(problem_response(
            501, "Not Implemented", "no UCMF is configured (ucmf_base_url)", std::nullopt));
    }
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("nef: no UCMF token: {}", token.error());
        return tl::make_unexpected(problem_response(
            503, "Service Unavailable", "the UCMF cannot be asked now", std::nullopt));
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.headers.emplace("authorization", "Bearer " + *token);
    if (!body.empty()) {
        req.headers.emplace("content-type",
                            std::string(method) == "PATCH" ? "application/merge-patch+json"
                                                           : "application/json");
        req.body = body;
    }
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        return tl::make_unexpected(problem_response(
            504, "Gateway Timeout", "UCMF not reachable: " + resp.error(), std::nullopt));
    }
    return *resp;
}

sbi_core::http2::Response RacsProvisioning::create(const Request& req) {
    Response err;
    if (!sbi_core::http2::parse_json_body<sbi_gen::RacsProvisioningData>(req, err).has_value()) {
        return err;
    }
    const auto& af = req.path_params.at("scsAsId");
    // First, so that no provisioning at the UCMF is without its owner here.
    const auto id = store_.create(af, json::object(), req.token_sub);
    if (!id) {
        return problem_response(
            503, "Service Unavailable", "too many provisionings", "INSUFFICIENT_RESOURCES");
    }
    const auto resp = ask("POST",
                          ucmf_base_ + kUcmf,
                          json{{"racsConfigs", json::parse(req.body).at("racsConfigs")}}.dump());
    const auto location =
        resp.has_value() ? resp->headers.find("location") : decltype(resp->headers.end()){};
    if (!resp.has_value() || resp->status != 201 || location == resp->headers.end()) {
        store_.remove(af, *id);
        return resp.has_value() ? relayed(*resp) : resp.error();
    }
    const auto self = self_base_ + "/3gpp-racs-pp/v1/" + af + "/provisionings/" + *id;
    const auto data = for_af(resp->body, self);
    auto kept = data;
    kept.erase("racsReports"); // of this one request
    store_.put(
        af,
        *id,
        {{"ucmf",
          location->second.starts_with("/") ? ucmf_base_ + location->second : location->second},
         {"data", kept}});
    auto out = Response::json(201, data.dump());
    out.headers.emplace("location", self);
    return out;
}

sbi_core::http2::Response RacsProvisioning::change(const Request& req, const char* method) {
    const auto& af = req.path_params.at("scsAsId");
    const auto& id = req.path_params.at("provisioningId");
    Response err;
    if (std::string(method) == "PUT"
            ? !sbi_core::http2::parse_json_body<sbi_gen::RacsProvisioningData>(req, err).has_value()
            : !json::accept(req.body) || !json::parse(req.body).is_object()) {
        return std::string(method) == "PUT"
                   ? err
                   : problem_response(
                         400, "Bad Request", "the body is no JSON object", "INVALID_MSG_FORMAT");
    }
    const auto body = json::parse(req.body);
    if (!body.contains("racsConfigs")) {
        return problem_response(400,
                                "Bad Request",
                                "racsConfigs is needed",
                                "MANDATORY_IE_MISSING",
                                {sbi_core::invalid_body_ie(json::json_pointer("/racsConfigs"))});
    }
    auto kept = store_.get(af, id);
    if (!kept.has_value() || !kept->contains("ucmf")) {
        return no_such();
    }
    const auto resp = ask(method,
                          kept->at("ucmf").get<std::string>(),
                          json{{"racsConfigs", body.at("racsConfigs")}}.dump());
    if (!resp.has_value() || resp->status != 200) {
        return resp.has_value() ? relayed(*resp) : resp.error();
    }
    const auto data = for_af(resp->body, kept->at("data").at("self").get<std::string>());
    kept->at("data") = data;
    kept->at("data").erase("racsReports");
    store_.put(af, id, *kept);
    return Response::json(200, data.dump());
}

sbi_core::http2::Response RacsProvisioning::remove(const Request& req) {
    const auto& af = req.path_params.at("scsAsId");
    const auto& id = req.path_params.at("provisioningId");
    const auto kept = store_.get(af, id);
    if (!kept.has_value() || !kept->contains("ucmf")) {
        return no_such();
    }
    const auto resp = ask("DELETE", kept->at("ucmf").get<std::string>());
    if (!resp.has_value()) {
        return resp.error();
    }
    if (resp->status != 204 && resp->status != 404) { // 404: it is gone there already
        return relayed(*resp);
    }
    store_.remove(af, id);
    Response out;
    out.status = 204;
    return out;
}

void RacsProvisioning::add_routes(sbi_core::http2::Server& server) {
    const auto one = std::string(kCollection) + "/{provisioningId}";
    server.add_route("GET", kCollection, [this](const Request& req) {
        json out = json::array();
        for (const auto& kept : store_.list(req.path_params.at("scsAsId"))) {
            if (kept.contains("data")) {
                out.push_back(kept.at("data"));
            }
        }
        return Response::json(200, out.dump());
    });
    server.add_route("POST", kCollection, [this](const Request& req) { return create(req); });
    server.add_route("GET", one, [this](const Request& req) {
        const auto kept =
            store_.get(req.path_params.at("scsAsId"), req.path_params.at("provisioningId"));
        return kept.has_value() && kept->contains("data")
                   ? Response::json(200, kept->at("data").dump())
                   : no_such();
    });
    server.add_route("PUT", one, [this](const Request& req) { return change(req, "PUT"); });
    server.add_route("PATCH", one, [this](const Request& req) { return change(req, "PATCH"); });
    server.add_route("DELETE", one, [this](const Request& req) { return remove(req); });
}

} // namespace nef
