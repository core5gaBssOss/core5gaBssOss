#include "sms_routing/sms_routing.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>

#include "TS29577_Nipsmgw_SMService.hpp"

namespace sms_routing {

using nlohmann::json;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::ClientResponse;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

constexpr const char* kPayloadId = "smsPayload";

sbi_core::multipart::Encoded encode(const json& root, const Bytes& payload) {
    sbi_core::multipart::Part first;
    first.content_type = "application/json";
    first.body = root.dump();
    sbi_core::multipart::Part second;
    second.content_type = "application/vnd.3gpp.sms";
    second.content_id = kPayloadId;
    second.body.assign(payload.begin(), payload.end());
    return sbi_core::multipart::encode({first, second});
}

// The binary part that the first part names.
tl::expected<Bytes, std::string> binary_part(const std::multimap<std::string, std::string>& headers,
                                             const std::string& body) {
    const auto type = headers.find("content-type");
    if (type == headers.end()) {
        return tl::unexpected("no content-type");
    }
    const auto parts = sbi_core::multipart::parse(type->second, body);
    if (!parts || parts->empty()) {
        return tl::unexpected("it is not multipart/related");
    }
    const auto root = json::parse(parts->front().body, nullptr, false);
    const auto named = root.is_object() ? root.value("smsPayload", json()) : json();
    const auto id = named.is_object() ? named.value("contentId", json()) : json();
    if (!id.is_string()) {
        return tl::unexpected("no smsPayload.contentId");
    }
    for (const auto& part : *parts) {
        if (part.content_id == id.get<std::string>()) {
            return Bytes(part.body.begin(), part.body.end());
        }
    }
    return tl::unexpected("the named part is not there");
}

std::string cause_of(const std::string& body) {
    const auto problem = json::parse(body, nullptr, false);
    const auto cause = problem.is_object() ? problem.value("cause", json()) : json();
    return cause.is_string() ? cause.get<std::string>() : std::string{};
}

} // namespace

std::optional<std::string>
Finder::root(const std::string& nf_type, const std::string& service, const std::string& instance) {
    const auto key = nf_type + ' ' + service + ' ' + instance;
    {
        const std::scoped_lock lock(mutex_);
        if (const auto it = known_.find(key);
            it != known_.end() && it->second.until > Clock::now()) {
            return it->second.root;
        }
    }
    ClientRequest ask;
    ask.method = "GET";
    ask.url = nrf_base_ + "/nnrf-disc/v1/nf-instances?target-nf-type=" + nf_type +
              "&requester-nf-type=" + requester_ + "&service-names=" + service;
    if (!instance.empty()) {
        ask.url += "&target-nf-instance-id=" + sbi_core::uri::encode_path_segment(instance);
    }
    const auto resp = send_(ask);
    const auto found =
        resp && resp->status == 200 ? json::parse(resp->body, nullptr, false) : json();
    if (found.is_object()) {
        for (const auto& profile : found.value("nfInstances", json::array())) {
            for (const char* list : {"nfServiceList", "nfServices"}) {
                for (const auto& one : profile.value(list, json::array())) {
                    if (one.value("serviceName", "") != service) {
                        continue;
                    }
                    if (auto root = sbi_core::nrf::service_api_root(profile, one)) {
                        const std::scoped_lock lock(mutex_);
                        if (known_.size() >= kMost) {
                            known_.clear();
                        }
                        known_.insert_or_assign(key, Known{*root, Clock::now() + keep_});
                        return root;
                    }
                }
            }
        }
    }
    spdlog::warn("sms-routing: the NRF names no {} with {} (status {})",
                 nf_type,
                 service,
                 resp ? resp->status : 0);
    return std::nullopt;
}

Routes::Put Routes::put(const std::string& gpsi, Route route, Clock::time_point now) {
    const std::scoped_lock lock(mutex_);
    const auto it = entries_.find(gpsi);
    if (it == entries_.end() && entries_.size() >= most_) {
        return Put::Full;
    }
    const bool updated = it != entries_.end() && it->second.until > now;
    entries_.insert_or_assign(gpsi, Entry{std::move(route), now + keep_});
    return updated ? Put::Updated : Put::Created;
}

std::optional<Route> Routes::get(const std::string& gpsi, Clock::time_point now) {
    const std::scoped_lock lock(mutex_);
    const auto it = entries_.find(gpsi);
    return it != entries_.end() && it->second.until > now ? std::optional(it->second.route)
                                                          : std::nullopt;
}

void Routes::sweep(Clock::time_point now) {
    const std::scoped_lock lock(mutex_);
    std::erase_if(entries_, [now](const auto& entry) { return entry.second.until <= now; });
}

std::size_t Routes::size() const {
    const std::scoped_lock lock(mutex_);
    return entries_.size();
}

tl::expected<Route, Response> read_route(const Request& req) {
    Response no;
    const auto data = sbi_core::http2::parse_json_body<sbi_gen::CreateRoutingData>(req, no);
    if (!data) {
        return tl::unexpected(std::move(no));
    }
    Route route;
    if (data->supi) {
        route.supi = json(*data->supi).get<std::string>();
    }
    // The registrations say which access; smsfId is for older peers (TS 29.577 5.2.2.2.1 NOTE).
    const auto add = [&route](const std::string& id) {
        if (!id.empty() && std::ranges::find(route.smsfs, id) == route.smsfs.end()) {
            route.smsfs.push_back(id);
        }
    };
    if (data->smsf3Gpp) {
        add(data->smsf3Gpp->smsfInstanceId);
    }
    if (data->smsfNon3Gpp) {
        add(data->smsfNon3Gpp->smsfInstanceId);
    }
    add(data->smsfId);
    return route;
}

tl::expected<MtSms, Response> read_sms(const Request& req) {
    auto payload = binary_part(req.headers, req.body);
    if (!payload || payload->empty()) {
        return tl::unexpected(problem_response(400,
                                               "Bad Request",
                                               payload ? "the SMS payload is empty"
                                                       : "no SMS payload: " + payload.error(),
                                               "SMS_PAYLOAD_MISSING"));
    }
    const auto wrong = [](const std::string& why) {
        return tl::unexpected(problem_response(400, "Bad Request", why, "SMS_PAYLOAD_ERROR"));
    };
    const auto cp = sms_core::decode_cp(*payload);
    if (!cp) {
        return wrong(cp.error());
    }
    if (cp->type != sms_core::CpMessageType::Data) {
        return wrong("the SMS payload is not CP-DATA");
    }
    const auto rp = sms_core::decode_rp(cp->rpdu);
    if (!rp) {
        return wrong(rp.error());
    }
    if (rp->mti != sms_core::RpMti::DataNetworkToMs || !rp->user_data) {
        return wrong("the SMS payload is not an RP-DATA to a phone");
    }
    return MtSms{.payload = std::move(*payload), .cp = *cp, .rp = *rp};
}

ClientRequest sms_request(std::string url, const Bytes& payload) {
    const auto encoded = encode({{"smsPayload", {{"contentId", kPayloadId}}}}, payload);
    ClientRequest req;
    req.method = "POST";
    req.url = std::move(url);
    req.headers.emplace("content-type", encoded.content_type_header);
    req.body = encoded.body;
    return req;
}

Response sms_answer(const Bytes& payload) {
    const auto encoded = encode({{"smsPayload", {{"contentId", kPayloadId}}}}, payload);
    Response resp;
    resp.status = 200;
    resp.headers.emplace("content-type", encoded.content_type_header);
    resp.body = encoded.body;
    return resp;
}

tl::expected<Bytes, std::string> read_report(const ClientResponse& resp) {
    return binary_part(resp.headers, resp.body);
}

bool acknowledged(const Outcome& outcome) {
    if (!outcome) {
        return false;
    }
    const auto cp = sms_core::decode_cp(*outcome);
    if (!cp || cp->type != sms_core::CpMessageType::Data) {
        return false;
    }
    const auto rp = sms_core::decode_rp(cp->rpdu);
    return rp && rp->mti == sms_core::RpMti::AckMsToNetwork;
}

Outcome forward_to_smsf(const Send& send,
                        Finder& finder,
                        const Route& route,
                        const Bytes& payload,
                        std::chrono::milliseconds answer_time) {
    if (route.supi.empty() || route.smsfs.empty()) {
        return tl::unexpected(NotDelivered{404, "ROUTING_INFO_NOT_FOUND"});
    }
    NotDelivered last{504, "TARGET_NF_NOT_REACHABLE"};
    for (const auto& smsf : route.smsfs) {
        const auto root = finder.root("SMSF", "nsmsf-sms", smsf);
        if (!root) {
            continue;
        }
        auto req = sms_request(*root + "/nsmsf-sms/v2/ue-contexts/" +
                                   sbi_core::uri::encode_path_segment(route.supi) + "/send-mt-sms",
                               payload);
        req.timeout = answer_time;
        const auto resp = send(req);
        if (!resp) {
            spdlog::warn("sms-routing: MtForwardSm at SMSF {}: {}", smsf, resp.error());
            last = {504, "TARGET_NF_NOT_REACHABLE"};
            continue;
        }
        if (resp->status == 200) {
            if (auto report = read_report(*resp)) {
                return std::move(*report);
            }
            last = {500, "SYSTEM_FAILURE"};
            continue;
        }
        last = {static_cast<int>(resp->status), cause_of(resp->body)};
        if (last.status >= 400 && last.status < 500 && last.status != 404 && last.status != 429) {
            break; // the SMS or the subscription is at fault; another SMSF cannot help
        }
    }
    return tl::unexpected(std::move(last));
}

Response answer(const Outcome& outcome) {
    if (outcome) {
        return sms_answer(*outcome);
    }
    const int status = outcome.error().status;
    return problem_response(status,
                            status == 400   ? "Bad Request"
                            : status == 403 ? "Forbidden"
                            : status == 404 ? "Not Found"
                            : status == 429 ? "Too Many Requests"
                            : status == 503 ? "Service Unavailable"
                            : status == 504 ? "Gateway Timeout"
                                            : "Internal Server Error",
                            "the SMS was not delivered",
                            outcome.error().cause.empty() ? std::nullopt
                                                          : std::optional(outcome.error().cause));
}

} // namespace sms_routing
