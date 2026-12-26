#include "ims_events.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <utility>

#include "TS29562_Nhss_imsEE.hpp"
#include "TS29562_Nhss_imsUECM.hpp"

namespace hss {

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kUecm = "/nhss-ims-uecm/v1";
constexpr const char* kEe = "/nhss-ims-ee/v1";

http2::Response status_only(int status) {
    http2::Response r;
    r.status = status;
    return r;
}

http2::Response user_not_found(const std::string& ue_id) {
    return http2::problem_response(
        404, "Not Found", "no IMS public identity " + ue_id + " in this HSS", "USER_NOT_FOUND");
}

http2::Response incorrect(const std::string& pointer, const std::string& reason) {
    return http2::problem_response(
        400,
        "Bad Request",
        pointer + ": " + reason,
        "MANDATORY_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), reason)});
}

// ImsReportingOptions.expiry of a subscription, "the time at which monitoring shall cease".
bool has_expired(const json& subscription) {
    const auto at =
        subscription.value("imsReportingOptions", json::object()).value("expiry", std::string{});
    const auto time = at.empty() ? std::nullopt : sbi_core::parse_rfc3339(at);
    return time && *time <= std::chrono::system_clock::now();
}

// TS 29.503 6.4.6.3.2: a Reference ID is a 64-bit unsigned integer, here as the key of a map.
std::optional<http2::Response> bad_events(const json& subscription) {
    const auto& events = subscription.at("subscrImsEvents");
    if (events.empty()) {
        return incorrect("/subscrImsEvents", "empty");
    }
    for (const auto& [key, event] : events.items()) {
        std::uint64_t number = 0;
        const auto* end = key.data() + key.size();
        if (const auto r = std::from_chars(key.data(), end, number);
            r.ec != std::errc{} || r.ptr != end) {
            return incorrect("/subscrImsEvents", "a key is not a 64-bit unsigned integer");
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<std::vector<std::string>> ImsEvents::members(const std::string& ue_id) const {
    if (!ue_id.starts_with("impu-")) {
        return std::nullopt; // 5.2.2.2.3, 5.7.2.2.2: "which shall be an IMPU"
    }
    const auto view = ims_.view(ue_id);
    if (!view) {
        return std::nullopt;
    }
    std::vector<std::string> out;
    for (const auto& identity : view->subscription.sets[view->set].impus) {
        out.push_back(identity.impu);
    }
    return out;
}

std::mutex& ImsEvents::user_lock(const std::string& key) {
    return user_locks_[std::hash<std::string>{}(key) % user_locks_.size()];
}

std::vector<std::string> ImsEvents::assigned(const std::string& key) const {
    const std::scoped_lock lock(mutex_);
    std::vector<std::string> out;
    if (const auto it = by_set_.find(key); it != by_set_.end()) {
        for (const auto& [instance, registration] : it->second) {
            out.push_back(instance);
        }
    }
    return out;
}

http2::Response ImsEvents::put_as(const std::string& ue_id,
                                  const std::string& instance,
                                  const json& registration,
                                  const std::string& location) {
    const auto set = members(ue_id);
    if (!set) {
        return user_not_found(ue_id);
    }
    if (registration.at("imsasInstanceId") != instance) {
        return incorrect("/imsasInstanceId", "not the one of the resource");
    }
    std::vector<std::pair<std::string, json>> notices;
    bool created = false;
    {
        const std::scoped_lock lock(mutex_);
        auto& servers = by_set_[set->front()];
        const auto type = registration.value("asType", "");
        const bool beside = registration.value("asReassignementInd", false);
        for (auto it = servers.begin(); it != servers.end();) {
            const auto& [other, old] = *it;
            if (other == instance || old.value("asType", "") != type) {
                ++it;
                continue;
            }
            // 5.2.2.2.3 step 2b: the old one stays for its sessions, or it is deregistered.
            const auto uri =
                old.value(beside ? "asReassignmentCallbackUri" : "deregCallbackUri", "");
            if (!uri.empty()) {
                notices.emplace_back(
                    uri,
                    beside ? json{{"imsasInstanceId", instance}, {"impu", ue_id.substr(5)}}
                           : json{{"asDeregReason",
                                   sbi_gen::AsDeregistrationReason::NEW_SERVER_ASSIGNED},
                                  {"impu", ue_id.substr(5)}});
            }
            it = beside ? std::next(it) : servers.erase(it);
        }
        created = servers.insert_or_assign(instance, registration).second;
    }
    for (const auto& [url, body] : notices) {
        notify_(url, body);
    }
    if (!created) {
        return status_only(204);
    }
    auto resp = http2::Response::json(201, registration.dump());
    resp.headers.emplace("location", location);
    return resp;
}

http2::Response ImsEvents::get_as(const std::string& ue_id, const std::string& instance) const {
    const auto set = members(ue_id);
    if (!set) {
        return user_not_found(ue_id);
    }
    const std::scoped_lock lock(mutex_);
    if (const auto servers = by_set_.find(set->front()); servers != by_set_.end()) {
        if (const auto it = servers->second.find(instance); it != servers->second.end()) {
            return http2::Response::json(200, it->second.dump());
        }
    }
    return http2::problem_response(
        404, "Not Found", "this IMS AS is not registered for " + ue_id, "CONTEXT_NOT_FOUND");
}

http2::Response ImsEvents::list_as(const std::string& ue_id,
                                   const std::optional<std::string>& type) const {
    const auto set = members(ue_id);
    if (!set) {
        return user_not_found(ue_id);
    }
    json list = json::array();
    {
        const std::scoped_lock lock(mutex_);
        if (const auto servers = by_set_.find(set->front()); servers != by_set_.end()) {
            for (const auto& [instance, registration] : servers->second) {
                if (!type || registration.value("asType", "") == *type) {
                    list.push_back(registration);
                }
            }
        }
    }
    if (list.empty()) { // ImsAsRegistrationInfo has at least one
        return http2::problem_response(
            404, "Not Found", "no IMS AS is registered for " + ue_id, "CONTEXT_NOT_FOUND");
    }
    return http2::Response::json(200, json{{"imsAsRegistrationList", list}}.dump());
}

http2::Response ImsEvents::delete_as(const std::string& ue_id, const std::string& instance) {
    const auto set = members(ue_id);
    if (!set) {
        return user_not_found(ue_id);
    }
    const std::scoped_lock lock(mutex_);
    const auto servers = by_set_.find(set->front());
    if (servers == by_set_.end() || servers->second.erase(instance) == 0) {
        return http2::problem_response(
            404, "Not Found", "this IMS AS is not registered for " + ue_id, "CONTEXT_NOT_FOUND");
    }
    if (servers->second.empty()) {
        by_set_.erase(servers);
    }
    return status_only(204);
}

// AD.3.2 steps 3 to 5: to each assigned application server the events that its profile names.
ImsEvents::Result
ImsEvents::give(const std::string& ue_id, const std::string& key, const json& body) {
    Result result{.events = json::object(), .reports = json::array(), .given = {}, .asked = false};
    for (const auto& instance : assigned(key)) {
        result.asked = true;
        const auto servers = as_.find(instance);
        if (!servers || servers->empty()) {
            continue;
        }
        const auto& found = servers->front();
        json events = json::object();
        for (const auto& [reference, event] : body.at("subscrImsEvents").items()) {
            if (found.events.contains(event.at("imsEvent").get<std::string>())) {
                events[reference] = event;
            }
        }
        if (events.empty()) {
            continue;
        }
        json request{{"eventList", events},
                     {"subscriberId", ue_id.substr(5)}, // ImsPublicId: the bare URI
                     {"notificationURI", body.at("notificationURI")},
                     {"notificationCorrelationId", body.at("notifId")}};
        if (body.contains("imsReportingOptions")) {
            request["imsReportingOptions"] = body.at("imsReportingOptions");
        }
        const auto answer = as_.subscribe(found.root, request);
        if (!answer || answer->status != 201 || !answer->body.is_object() ||
            !answer->body.contains("imsEventsSubscription") || answer->location.empty()) {
            spdlog::warn("hss: IMS AS {} did not take an event subscription: {}",
                         instance,
                         answer ? "HTTP " + std::to_string(answer->status) : "no answer");
            continue;
        }
        result.over = result.over || has_expired(answer->body.at("imsEventsSubscription"));
        result.events.update(
            answer->body.at("imsEventsSubscription").value("eventList", json::object()));
        for (const auto& report : answer->body.value("eventReports", json::array())) {
            result.reports.push_back(report);
        }
        result.given.push_back({instance, answer->location});
    }
    return result;
}

http2::Response ImsEvents::subscribe(const std::string& ue_id,
                                     const std::string& consumer,
                                     const json& subscription,
                                     const std::string& collection) {
    const auto set = members(ue_id);
    if (!set) {
        return user_not_found(ue_id);
    }
    if (auto bad = bad_events(subscription)) {
        return *bad;
    }
    const std::scoped_lock user(user_lock(set->front()));
    auto result = give(ue_id, set->front(), subscription);
    if (result.asked && result.events.empty()) {
        return http2::problem_response(403,
                                       "Forbidden",
                                       "the IMS AS of the user took none of the events",
                                       "OPERATION_NOT_ALLOWED");
    }
    auto stored = subscription;
    if (result.asked) {
        stored["subscrImsEvents"] = result.events; // "successfully configured"
    }
    const auto id = subscriptions_.create(consumer, {ue_id, stored});
    if (!id) {
        for (const auto& given : result.given) {
            as_.unsubscribe(given.location);
        }
        return http2::problem_response(500,
                                       "Internal Server Error",
                                       "this HSS's store limit is reached",
                                       "INSUFFICIENT_RESOURCES");
    }
    {
        const std::scoped_lock lock(mutex_);
        given_[*id] = std::move(result.given);
    }
    json created{{"imsEeSubscription", stored}};
    if (!result.reports.empty()) {
        created["statusEvents"] = result.reports;
    }
    auto resp = http2::Response::json(201, created.dump());
    resp.headers.emplace("location", collection + "/" + *id);
    return resp;
}

http2::Response
ImsEvents::modify(const std::string& ue_id, const std::string& id, const http2::Request& request) {
    const auto set = members(ue_id);
    if (!set) {
        return user_not_found(ue_id);
    }
    const std::scoped_lock user(user_lock(set->front()));
    const auto current = subscriptions_.get(ue_id, id);
    if (!current) {
        return http2::problem_response(
            404, "Not Found", "no such subscription", "CONTEXT_NOT_FOUND");
    }
    const auto patched = http2::apply_json_patch_body(request, current->data);
    if (!patched) {
        return patched.error();
    }
    try {
        static_cast<void>(patched->get<sbi_gen::ImsEeSubscription>());
    } catch (const json::exception& e) {
        return http2::problem_response(
            400,
            "Bad Request",
            std::string("the patched subscription is not an ImsEeSubscription: ") + e.what(),
            http2::dto_error_cause(e));
    }
    if (auto bad = bad_events(*patched)) {
        return *bad;
    }
    auto result = give(ue_id, set->front(), *patched);
    if (result.asked && result.events.empty()) {
        return http2::problem_response(403,
                                       "Forbidden",
                                       "the IMS AS of the user took none of the events",
                                       "OPERATION_NOT_ALLOWED");
    }
    auto stored = *patched;
    if (result.asked) {
        stored["subscrImsEvents"] = result.events;
    }
    subscriptions_.replace(ue_id, id, stored);
    std::vector<Given> before;
    {
        const std::scoped_lock lock(mutex_);
        before = std::exchange(given_[id], result.given);
    }
    for (const auto& old : before) { // an AS keeps the resource of the same consumer and ID
        if (std::ranges::none_of(result.given,
                                 [&](const Given& g) { return g.location == old.location; })) {
            as_.unsubscribe(old.location);
        }
    }
    return http2::Response::json(200, json{{"imsEeSubscription", stored}}.dump());
}

http2::Response ImsEvents::unsubscribe(const std::string& ue_id, const std::string& id) {
    const auto set = members(ue_id);
    if (!set) {
        return user_not_found(ue_id);
    }
    const std::scoped_lock user(user_lock(set->front()));
    if (!subscriptions_.remove(ue_id, id)) {
        return http2::problem_response(
            404, "Not Found", "no such subscription", "CONTEXT_NOT_FOUND");
    }
    std::vector<Given> given;
    {
        const std::scoped_lock lock(mutex_);
        if (auto node = given_.extract(id); !node.empty()) {
            given = std::move(node.mapped());
        }
    }
    for (const auto& g : given) {
        as_.unsubscribe(g.location);
    }
    return status_only(204);
}

void ImsEvents::hand_over(const std::string& ue_id) {
    const auto set = members(ue_id);
    if (!set) {
        return;
    }
    const std::scoped_lock user(user_lock(set->front()));
    for (const auto& impu : *set) {
        const auto member = "impu-" + impu;
        for (const auto& [id, body] : subscriptions_.of_ue(member)) {
            Result result;
            result.over = has_expired(body);
            if (!result.over) {
                result = give(member, set->front(), body);
            }
            std::vector<Given> before;
            const auto serving = assigned(set->front());
            {
                const std::scoped_lock lock(mutex_);
                before = std::exchange(given_[id], result.given);
                if (result.over) {
                    given_.erase(id);
                }
            }
            if (result.over) {
                subscriptions_.remove(member, id);
                before.insert(before.end(), result.given.begin(), result.given.end());
            }
            for (const auto& old : before) {
                if (result.over || std::ranges::find(serving, old.instance) == serving.end()) {
                    as_.unsubscribe(old.location);
                }
            }
        }
    }
}

void add_ims_event_routes(http2::Server& server,
                          ImsEvents& events,
                          sbi_core::BoundedWorker& worker,
                          std::string self_base) {
    const auto registrations = std::string(kUecm) + "/{imsUeId}/imsas-registrations";
    const auto one = registrations + "/{instanceId}";
    server.add_route("GET", registrations, [&events](const http2::Request& req) {
        const auto it = req.query_params.find("asType");
        return events.list_as(req.path_params.at("imsUeId"),
                              it == req.query_params.end() ? std::nullopt
                                                           : std::optional(it->second));
    });
    server.add_route("GET", one, [&events](const http2::Request& req) {
        return events.get_as(req.path_params.at("imsUeId"), req.path_params.at("instanceId"));
    });
    server.add_route("PUT", one, [&events, &worker, self_base](const http2::Request& req) {
        http2::Response err;
        const auto body = http2::parse_json_body<sbi_gen::ImsasRegistration>(req, err);
        if (!body) {
            return err;
        }
        const auto ue_id = req.path_params.at("imsUeId");
        const auto instance = req.path_params.at("instanceId");
        auto resp =
            events.put_as(ue_id,
                          instance,
                          json(*body),
                          self_base + kUecm + "/" + sbi_core::uri::encode_path_segment(ue_id) +
                              "/imsas-registrations/" + instance);
        // The IMS AS waits for this answer: its subscriptions follow it.
        if (resp.status < 300 && !worker.try_post([&events, ue_id] { events.hand_over(ue_id); })) {
            spdlog::warn("hss: too many registrations of IMS ASs at once, event subscriptions "
                         "wait for the user's next one");
        }
        return resp;
    });
    server.add_route("DELETE", one, [&events](const http2::Request& req) {
        return events.delete_as(req.path_params.at("imsUeId"), req.path_params.at("instanceId"));
    });

    const auto subscriptions = std::string(kEe) + "/{imsUeId}/ee-subscriptions";
    server.add_route("POST", subscriptions, [&events, self_base](const http2::Request& req) {
        http2::Response err;
        const auto body = http2::parse_json_body<sbi_gen::ImsEeSubscription>(req, err);
        if (!body) {
            return err;
        }
        const auto& ue_id = req.path_params.at("imsUeId");
        return events.subscribe(ue_id,
                                req.token_sub,
                                json(*body),
                                self_base + kEe + "/" + sbi_core::uri::encode_path_segment(ue_id) +
                                    "/ee-subscriptions");
    });
    server.add_route(
        "PATCH", subscriptions + "/{subscriptionId}", [&events](const http2::Request& req) {
            return events.modify(
                req.path_params.at("imsUeId"), req.path_params.at("subscriptionId"), req);
        });
    server.add_route(
        "DELETE", subscriptions + "/{subscriptionId}", [&events](const http2::Request& req) {
            return events.unsubscribe(req.path_params.at("imsUeId"),
                                      req.path_params.at("subscriptionId"));
        });
}

} // namespace hss
