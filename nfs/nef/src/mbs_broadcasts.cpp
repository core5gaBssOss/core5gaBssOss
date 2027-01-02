#include "mbs_broadcasts.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace nef {
namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;
using sbi_core::http2::problem_response;
using Response = sbi_core::http2::Response;
using Kind = MbsBroadcasts::Kind;

const char* collection_of(Kind kind) { // at the MBSF, TS 29.580
    switch (kind) {
        case Kind::Service:
            return "/nmbsf-mbs-us/v1/mbs-user-services";
        case Kind::Session:
            return "/nmbsf-mbs-ud-ingest/v1/sessions";
        case Kind::Subscription:
            break;
    }
    return "/nmbsf-mbs-ud-ingest/v1/status-subscriptions";
}
const char* name_of(Kind kind) {
    return kind == Kind::Service ? "service" : kind == Kind::Session ? "session" : "subscription";
}
Response not_there() {
    return problem_response(404,
                            "Not Found",
                            "the application function has no such resource",
                            "RESOURCE_URI_STRUCTURE_NOT_FOUND");
}
Response incorrect(const std::string& why) {
    return problem_response(400, "Bad Request", why, "OPTIONAL_IE_INCORRECT");
}
Response not_available() {
    return problem_response(
        500, "Internal Server Error", "the broadcast cannot be had now", "SYSTEM_FAILURE");
}

// The refusal of the MBSF goes on to the application function, with the causes of each part.
Response refusal_of(const std::optional<ClientResponse>& resp) {
    const auto status = resp.has_value() ? static_cast<int>(resp->status) : 0;
    const bool known = status == 400 || status == 403 || status == 404;
    const auto problem = known ? json::parse(resp->body, nullptr, false) : json();
    if (!problem.is_object()) {
        spdlog::warn("nef: the MBSF did not do a request (status={})", status);
        return not_available();
    }
    Response out;
    out.status = status;
    out.headers.emplace("content-type", "application/problem+json");
    out.body = problem.dump();
    return out;
}

} // namespace

MbsBroadcasts::MbsBroadcasts(nf_config::StateMap& kept,
                             Settings settings,
                             MbsTmgis::Send send,
                             MbsTmgis::Notify notify,
                             Payer payer)
    : settings_(std::move(settings)), send_(std::move(send)), notify_(std::move(notify)),
      payer_(std::move(payer)), kept_(kept, settings_.most) {}

std::optional<MbsBroadcasts::Found>
MbsBroadcasts::find(Kind kind, const std::string& caller, const std::string& id) const {
    for (auto& [key, record] : kept_.all()) {
        if (record.at("kind") == name_of(kind) && record.at("caller") == caller &&
            record.at("id") == id) {
            return Found{.key = key, .record = record};
        }
    }
    return std::nullopt;
}

std::size_t MbsBroadcasts::count(Kind kind, const std::string& caller) const {
    const auto all = kept_.all();
    return static_cast<std::size_t>(std::ranges::count_if(all, [&](const auto& one) {
        return one.second.at("kind") == name_of(kind) && one.second.at("caller") == caller;
    }));
}

std::optional<std::string> MbsBroadcasts::mbsf() const {
    const auto found = send_("GET",
                             settings_.nrf_base +
                                 "/nnrf-disc/v1/nf-instances?target-nf-type=MBSF&requester-nf-type="
                                 "NEF&service-names=nmbsf-mbs-us",
                             "");
    const auto search = found.has_value() && found->status == 200
                            ? json::parse(found->body, nullptr, false)
                            : json();
    if (search.is_object()) {
        for (const auto& profile : search.value("nfInstances", json::array())) {
            for (const char* key : {"nfServiceList", "nfServices"}) {
                for (const auto& service : profile.value(key, json::array())) {
                    if (service.value("serviceName", "") == "nmbsf-mbs-us") {
                        if (auto root = sbi_core::nrf::service_api_root(profile, service)) {
                            return root;
                        }
                    }
                }
            }
        }
    }
    spdlog::warn("nef: the NRF named no MBSF (status={})", found ? found->status : 0);
    return std::nullopt;
}

std::optional<Response>
MbsBroadcasts::name_payer(const std::string& caller, json& session, const json& before) const {
    const auto infos = session.find("mbsDisSessInfos");
    if (infos == session.end() || !infos->is_object()) {
        return std::nullopt;
    }
    const auto known = before.value("mbsDisSessInfos", json::object());
    for (auto& [name, info] : infos->items()) {
        if (!info.is_object()) {
            continue; // null in a merge patch: it goes
        }
        const auto service = info.find("mbsServInfo");
        if (service == info.end()) {
            if (known.contains(name)) {
                continue;
            }
            // As the MBSF asks for it when there is none (ADR-1099), and with who pays.
            json media{{"mbsMedType", "DATA"}};
            if (info.contains("maxContBitRate")) {
                media["maxReqMbsBwDl"] = info.at("maxContBitRate");
            }
            info["mbsServInfo"] = {
                {"mbsMediaComps", {{"1", {{"mbsMedCompNum", 1}, {"mbsMediaInfo", media}}}}},
                {"afAppId", payer_(caller, "").value_or(caller)}};
            continue;
        }
        if (!service->is_object()) {
            return incorrect("mbsServInfo of " + name + " says who pays and cannot be removed");
        }
        const auto wanted = service->find("afAppId");
        if (wanted == service->end()) {
            if (!known.contains(name)) {
                (*service)["afAppId"] = payer_(caller, "").value_or(caller);
            }
        } else if (!wanted->is_string() ||
                   !payer_(caller, wanted->get<std::string>()).has_value()) {
            return problem_response(403,
                                    "Forbidden",
                                    "the caller may not act as the application function of " + name,
                                    "MBS_SERVICE_INFO_NOT_AUTHORIZED");
        }
    }
    return std::nullopt;
}

Response
MbsBroadcasts::create(Kind kind, const std::string& caller, const std::string& path, json body) {
    if (count(kind, caller) >= settings_.most_of_one) {
        list(kind, caller); // forgets what the MBSF has ended
        if (count(kind, caller) >= settings_.most_of_one) {
            return problem_response(403,
                                    "Forbidden",
                                    "the application function has reached its number of them",
                                    "QUOTA_EXCEEDED"); // TS 29.122
        }
    }
    // A session belongs to a service, and a subscription to a session: of the same caller.
    std::string root;
    if (kind == Kind::Service) {
        const auto found = mbsf();
        if (!found.has_value()) {
            return not_available();
        }
        root = *found;
    } else {
        const bool session = kind == Kind::Session;
        const char* name = session ? "mbsUserServId" : "mbsIngSessionId";
        const auto parent =
            find(session ? Kind::Service : Kind::Session, caller, body.at(name).get<std::string>());
        if (!parent.has_value()) {
            return incorrect("the application function has no such " + std::string(name));
        }
        const auto url = parent->record.at("url").get<std::string>();
        root = url.substr(0, url.find("/nmbsf-mbs-"));
    }
    json record{{"kind", name_of(kind)}, {"caller", caller}};
    if (kind == Kind::Session) {
        if (auto no = name_payer(caller, body, json::object())) {
            return *no;
        }
    } else if (kind == Kind::Subscription) {
        record["hook"] = sbi_core::generate_uuid_v4();
        record["notifUri"] = body.at("notifUri");
        body["notifUri"] = settings_.self_base + "/nnef-callback/v1/mbs-ingest-notify/" +
                           record.at("hook").get<std::string>();
    }
    const auto resp = send_("POST", root + collection_of(kind), body.dump());
    if (!resp.has_value() || resp->status != 201) {
        return refusal_of(resp);
    }
    auto answer = json::parse(resp->body, nullptr, false);
    const auto at = resp->headers.find("location");
    if (!answer.is_object() || at == resp->headers.end()) {
        return not_available();
    }
    const auto url = at->second.starts_with('/') ? root + at->second : at->second;
    const auto id = url.substr(url.rfind('/') + 1);
    record["id"] = id;
    record["url"] = url;
    if (!kept_.add(record).has_value()) {
        send_("DELETE", url, "");
        return problem_response(500,
                                "Internal Server Error",
                                "the NEF has no room for more broadcasts",
                                "INSUFFICIENT_RESOURCES");
    }
    if (kind == Kind::Subscription) {
        answer["notifUri"] = record.at("notifUri");
    }
    auto created = Response::json(201, answer.dump());
    created.headers.emplace("location", settings_.self_base + path + "/" + id);
    return created;
}

Response MbsBroadcasts::list(Kind kind, const std::string& caller) {
    // One by one: the list of the MBSF has all that came through this NEF, and no IDs.
    auto out = json::array();
    for (const auto& [key, record] : kept_.all()) {
        if (record.at("kind") == name_of(kind) && record.at("caller") == caller) {
            const auto got = one(kind, "GET", caller, record.at("id").get<std::string>());
            if (got.status == 200) {
                out.push_back(json::parse(got.body));
            } else if (got.status != 404) {
                return got;
            }
        }
    }
    return Response::json(200, out.dump());
}

Response MbsBroadcasts::one(Kind kind,
                            const std::string& method,
                            const std::string& caller,
                            const std::string& id,
                            json body) {
    auto found = find(kind, caller, id);
    if (!found.has_value()) {
        return not_there();
    }
    auto& record = found->record;
    const auto url = record.at("url").get<std::string>();
    if (kind == Kind::Session && !body.is_null()) {
        json before = json::object();
        if (method == "PATCH") {
            const auto now = send_("GET", url, "");
            if (!now.has_value() || now->status != 200) {
                return refusal_of(now);
            }
            before = json::parse(now->body, nullptr, false);
            if (!before.is_object()) {
                return not_available();
            }
        } else if (!find(Kind::Service, caller, body.at("mbsUserServId").get<std::string>())) {
            return incorrect("the application function has no such mbsUserServId");
        }
        if (auto no = name_payer(caller, body, before)) {
            return *no;
        }
    }
    auto own_address = record.value("notifUri", json());
    if (kind == Kind::Subscription && body.is_object()) {
        if (const auto it = body.find("notifUri"); it != body.end()) {
            if (!it->is_string()) {
                return incorrect("notifUri is a URI");
            }
            own_address = *it;
            *it = settings_.self_base + "/nnef-callback/v1/mbs-ingest-notify/" +
                  record.at("hook").get<std::string>();
        }
    }
    const auto resp = send_(method, url, body.is_null() ? "" : body.dump());
    const auto status = resp.has_value() ? resp->status : 0;
    if (status == 404 || (method == "DELETE" && status == 204)) {
        kept_.remove(found->key); // over by itself, or now
    }
    if (status == 204) {
        Response out;
        out.status = 204;
        if (method != "DELETE" && own_address != record.value("notifUri", json())) {
            record["notifUri"] = own_address;
            kept_.replace(found->key, record);
        }
        return out;
    }
    auto answer = status == 200 ? json::parse(resp->body, nullptr, false) : json();
    if (!answer.is_object()) {
        return refusal_of(resp);
    }
    if (kind == Kind::Subscription) {
        answer["notifUri"] = own_address;
        if (own_address != record.at("notifUri")) {
            record["notifUri"] = own_address;
            kept_.replace(found->key, record);
        }
    }
    return Response::json(200, answer.dump());
}

Response MbsBroadcasts::notified(const std::string& hook, const json& news) {
    for (const auto& [key, record] : kept_.all()) {
        if (record.value("hook", "") == hook) {
            notify_(record.at("caller").get<std::string>(),
                    record.at("notifUri").get<std::string>(),
                    news);
            Response out;
            out.status = 204;
            return out;
        }
    }
    return not_there(); // also when the news is faster than the answer: it comes again
}

} // namespace nef
