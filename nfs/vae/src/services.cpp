#include "services.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/ip/address.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <future>
#include <iterator>
#include <memory>

namespace vae {

using nlohmann::json;
using Api = Services::Api;
using Method = app_keys::PhoneCaller::Method;

namespace {

constexpr std::size_t kMostMembers = 1000; // of a dynamic group

const json& data_of(const json& kept) {
    return kept.at("data");
}

bool past(const json& data) {
    if (!data.contains("duration")) {
        return false;
    }
    const auto until = sbi_core::parse_rfc3339(data.at("duration").get<std::string>());
    return !until.has_value() || *until <= std::chrono::system_clock::now();
}

std::vector<std::string> plmns_of(const json& data, const Pc5Parameters& parameters) {
    if (!data.contains("plmnList")) {
        return parameters.plmns;
    }
    std::vector<std::string> out;
    for (const auto& plmn : data.at("plmnList")) {
        const auto id = plmn.at("mcc").get<std::string>() + plmn.at("mnc").get<std::string>();
        if (std::ranges::find(parameters.plmns, id) != parameters.plmns.end()) {
            out.push_back(id);
        }
    }
    return out;
}

Services::Answer result(const std::string& name, bool well, std::vector<Element> more = {}) {
    Element message{.name = name, .children = std::move(more)};
    message.children.push_back(leaf("result", well ? "success" : "failure"));
    return {.status = 200, .message = std::move(message)};
}

} // namespace

Services::Services(Settings settings, Peers peers, Stores stores, Vehicles& vehicles)
    : settings_(std::move(settings)), peers_(std::move(peers)), stores_(stores),
      vehicles_(vehicles) {}

ue_tracking::Resources& Services::resources(Api api) {
    switch (api) {
        case Api::Messages:
            return stores_.messages;
        case Api::Groups:
            return stores_.groups;
        case Api::Sessions:
            return stores_.sessions;
        case Api::V2v:
            return stores_.v2v;
        case Api::Pc5:
            return stores_.pc5;
        case Api::V2p:
            return stores_.v2p;
        case Api::Requirements:
            return stores_.requirements;
        default:
            return stores_.control;
    }
}

std::string Services::uri_of(Api api, const std::string& id) const {
    switch (api) {
        case Api::Messages:
            return settings_.self_base + "/vae-message-delivery/v1/subscriptions/" + id;
        case Api::Groups:
            return settings_.self_base + "/vae-dynamic-group/v1/group-configurations/" + id;
        case Api::Sessions: // the capital letter is in the YAML
            return settings_.self_base + "/vae-session-Oriented-service/v1/subscriptions/" + id;
        case Api::Pc5:
            return settings_.self_base + "/vae-pc5-prov-req/v1/subscriptions/" + id;
        case Api::Requirements:
            return settings_.self_base + "/vae-app-req/v1/application-requirements/" + id;
        default: // these are never named in a notification
            return {};
    }
}

// The vehicles of a V2X UE ID, a group or a service (V2X UE IDs).
std::set<std::string> Services::ues_of(const json& target) const {
    if (target.contains("ueId")) {
        return {target.at("ueId").get<std::string>()};
    }
    std::set<std::string> out;
    if (target.contains("groupId")) {
        const auto wanted = target.at("groupId").get<std::string>();
        if (const auto fixed = settings_.groups.find(wanted); fixed != settings_.groups.end()) {
            out.insert(fixed->second.begin(), fixed->second.end());
        }
        for (const auto& [id, kept] : stores_.groups.all()) {
            if (data_of(kept).at("groupId") == wanted) {
                out.merge(kept.at("members").get<std::set<std::string>>());
            }
        }
        return out;
    }
    const auto wanted = target.value("serviceId", std::string{});
    for (const auto& [gpsi, vehicle] : vehicles_.all(Vehicles::Clock::now())) {
        if (vehicle.services.contains(wanted)) {
            out.insert(vehicle.ue_id);
        }
    }
    return out;
}

bool Services::matches(const json& target,
                       const std::string& ue,
                       const std::string& service) const {
    return target.contains("serviceId") ? target.at("serviceId") == service
                                        : ues_of(target).contains(ue);
}

std::optional<unsigned> Services::free_layer2_group() const {
    std::set<unsigned> used;
    for (const auto& [id, kept] : stores_.groups.all()) {
        used.insert(kept.at("layer2").get<unsigned>());
    }
    for (auto id = settings_.first_layer2_group; id <= settings_.last_layer2_group; ++id) {
        if (!used.contains(id)) {
            return id;
        }
    }
    return std::nullopt;
}

tl::expected<void, Services::Wrong> Services::check(Api api, const json& data) const {
    const auto wrong = [](std::string where, std::string why, int status = 400) {
        return tl::make_unexpected(Wrong{std::move(where), std::move(why), status});
    };
    const auto known = [&](const char* name) {
        return !data.contains(name) || !peers_.gpsi_of(data.at(name).get<std::string>()).empty();
    };
    const bool one = data.contains("ueId");
    const bool group = data.contains("groupId");
    if (!known("ueId")) {
        return wrong("/ueId", "the V2X UE is not known", 403);
    }
    if (past(data)) {
        return wrong("/duration", "this time is over");
    }
    if (group && api != Api::Groups && ues_of({{"groupId", data.at("groupId")}}).empty()) {
        return wrong("/groupId", "the group is not known", 403);
    }
    switch (api) {
        case Api::Groups:
            if (!known("leaderId")) {
                return wrong("/leaderId", "the V2X UE is not known", 403);
            }
            if (!ues_of({{"groupId", data.at("groupId")}}).empty()) {
                return wrong("/groupId", "there is a group of this ID", 403);
            }
            break;
        case Api::V2v:
            if (!group && !data.contains("serviceId")) {
                return wrong("", "groupId or serviceId is needed");
            }
            break;
        case Api::Pc5: {
            if (one && group) {
                return wrong("", "either ueId or groupId is possible");
            }
            const auto parameters = settings_.pc5.find(data.at("serviceId").get<std::string>());
            if (parameters == settings_.pc5.end()) {
                return wrong("/serviceId", "the operator has no PC5 parameters for it", 403);
            }
            if (plmns_of(data, parameters->second).empty()) {
                return wrong("/plmnList", "the PC5 parameters are for none of these", 403);
            }
            break;
        }
        case Api::V2p:
            if (group == data.contains("serviceId")) {
                return wrong("", "either serviceId or groupId is needed");
            }
            if (data.at("trafficPattern").at("timeWindows").empty()) {
                return wrong("/trafficPattern/timeWindows", "at least one is needed");
            }
            break;
        case Api::Requirements: {
            if (one == group) {
                return wrong("", "either ueId or groupId is needed");
            }
            const auto level = data.at("appRequirement").value("serviceLevel", std::string{});
            if (!settings_.qos.contains(level)) {
                return wrong("/appRequirement/serviceLevel", "there is no QoS for it");
            }
            if (!settings_.addresses.contains(data.at("serviceId").get<std::string>())) {
                return wrong("/serviceId", "the address of its V2X AS is not known", 403);
            }
            break;
        }
        case Api::Control: {
            const auto& target = data.at("subscTarget");
            if (target.contains("ueId") + target.contains("groupId") +
                    target.contains("serviceId") !=
                1) {
                return wrong("/subscTarget", "one of groupId, serviceId and ueId is needed");
            }
            if (target.contains("ueId") &&
                peers_.gpsi_of(target.at("ueId").get<std::string>()).empty()) {
                return wrong("/subscTarget/ueId", "the V2X UE is not known", 403);
            }
            break;
        }
        default:
            break;
    }
    return {};
}

// To each vehicle its messages, one after the other; `done` once, with those that did not agree to
// all.
void Services::tell(const std::set<std::string>& ues,
                    const std::function<std::vector<Element>(const std::string&)>& messages,
                    const Agreed& done,
                    Method method) {
    struct Batch {
        std::mutex mutex;
        std::size_t left = 0;
        std::vector<std::string> failed;
    };
    if (ues.empty()) {
        done({});
        return;
    }
    const auto batch = std::make_shared<Batch>();
    batch->left = ues.size();
    const auto finished = [batch, done](const std::string& ue, bool well) {
        {
            const std::lock_guard lock(batch->mutex);
            if (!well) {
                batch->failed.push_back(ue);
            }
            if (--batch->left > 0) {
                return;
            }
        }
        done(batch->failed);
    };
    // The next message goes out when the vehicle has agreed to the one before.
    using Queue = std::shared_ptr<std::vector<std::string>>;
    const auto next = std::make_shared<std::function<void(std::string, Queue, std::size_t)>>();
    *next = [this, finished, method, weak = std::weak_ptr(next)](
                const std::string& ue, const Queue& queue, std::size_t at) {
        peers_.send(peers_.gpsi_of(ue),
                    (*queue)[at],
                    [finished, ue, queue, at, again = weak.lock()](
                        const app_keys::PhoneSender::Reply& reply) {
                        if (!reply.has_value() || !agreed(*reply)) {
                            finished(ue, false);
                        } else if (at + 1 == queue->size()) {
                            finished(ue, true);
                        } else {
                            (*again)(ue, queue, at + 1);
                        }
                    },
                    method,
                    {});
    };
    for (const auto& ue : ues) {
        const auto queue = std::make_shared<std::vector<std::string>>();
        for (auto& message : messages(ue)) {
            queue->push_back(write_message(std::move(message)));
        }
        (*next)(ue, queue, 0);
    }
}

std::optional<std::string> Services::create(Api api, const json& data) {
    json kept{{"data", data}};
    std::optional<std::string> id;
    {
        const std::lock_guard lock(mutex_);
        if (api == Api::Groups) {
            const auto layer2 = free_layer2_group();
            if (!layer2.has_value()) {
                return std::nullopt;
            }
            kept["layer2"] = *layer2;
            kept["members"] = json::array({data.at("leaderId")});
        } else if (api == Api::Requirements) {
            kept["sessions"] = json::object();
        }
        id = resources(api).add(kept);
    }
    if (id.has_value()) {
        start(api, *id, kept, false);
    }
    return id;
}

void Services::start(Api api, const std::string& id, const json& kept, bool update) {
    const auto& data = data_of(kept);
    switch (api) {
        case Api::Groups:
            tell(
                {data.at("leaderId").get<std::string>()},
                [&](const std::string&) {
                    return std::vector{messages::group(data, kept.at("layer2").get<unsigned>())};
                },
                [](const auto& failed) { // an empty 200 is enough here
                    if (!failed.empty()) {
                        spdlog::info("vae: the leader of a group has not confirmed its ID");
                    }
                },
                Method::Put);
            break;
        case Api::Sessions:
            tell(
                {data.at("ueId").get<std::string>()},
                [&](const std::string& ue) {
                    std::vector<Element> out;
                    if (!update) {
                        out.push_back(
                            messages::session(ue, data.at("serviceId").get<std::string>(), id));
                        if (data.contains("appQosReq")) {
                            out.back().children.push_back(messages::qos(data.at("appQosReq")));
                        }
                    } else {
                        out.push_back(
                            messages::session_change(id, data.value("appQosReq", json::object())));
                    }
                    return out;
                },
                [this, id, update, uri = data.at("notifUri").get<std::string>()](
                    const auto& failed) {
                    if (failed.empty() && !update) {
                        const std::lock_guard lock(mutex_);
                        if (auto now = stores_.sessions.get(id)) {
                            (*now)["established"] = true;
                            stores_.sessions.replace(id, *now);
                            tell_steered(data_of(*now).at("ueId").get<std::string>());
                        }
                    }
                    peers_.notify(uri,
                                  {{"resourceUri", uri_of(Api::Sessions, id)},
                                   {"action", update ? "UPDATE" : "ESTABLISHMENT"},
                                   {"result", failed.empty() ? "SUCCESS" : "FAIL"}});
                });
            break;
        case Api::V2v: {
            const auto policies = settings_.pc5.find(data.value("serviceId", std::string{}));
            tell(
                ues_of(data),
                [&](const std::string&) {
                    return std::vector{messages::v2v(
                        settings_.server_id,
                        data,
                        &data,
                        data.value("canUeIds", std::vector<std::string>{}),
                        policies == settings_.pc5.end() ? std::string{}
                                                        : policies->second.provisioning_policies)};
                },
                [](const auto& failed) {
                    if (!failed.empty()) {
                        spdlog::info("vae: {} vehicles did not take a V2V configuration",
                                     failed.size());
                    }
                });
            break;
        }
        case Api::Pc5: {
            const auto service = data.at("serviceId").get<std::string>();
            const auto parameters = settings_.pc5.find(service);
            if (parameters == settings_.pc5.end()) {
                break;
            }
            const auto ues = ues_of(data);
            const auto told = [this, id, uri = data.at("notifUri").get<std::string>()](bool well) {
                peers_.notify(
                    uri,
                    {{"resourceUri", uri_of(Api::Pc5, id)}, {"result", well ? "SUCCESS" : "FAIL"}});
            };
            if (ues.empty()) { // no vehicle has registered for this service
                told(false);
                break;
            }
            tell(
                ues,
                [&](const std::string& ue) {
                    return std::vector{messages::pc5_status(settings_.server_id, service),
                                       messages::pc5_parameters(ue,
                                                                service,
                                                                parameters->second,
                                                                plmns_of(data, parameters->second),
                                                                std::chrono::system_clock::now())};
                },
                [told](const auto& failed) { told(failed.empty()); });
            break;
        }
        case Api::V2p:
            tell(
                ues_of(data),
                [&](const std::string&) {
                    return std::vector{messages::v2p(settings_.server_id, data)};
                },
                [](const auto& failed) {
                    if (!failed.empty()) {
                        spdlog::info("vae: {} road users did not take a V2P schedule",
                                     failed.size());
                    }
                });
            break;
        case Api::Requirements:
            reserve(id, data);
            break;
        default: // nothing goes out
            break;
    }
}

tl::expected<bool, Services::Wrong>
Services::replace(Api api, const std::string& id, const json& data) {
    json before;
    json kept;
    {
        const std::lock_guard lock(mutex_);
        const auto now = resources(api).get(id);
        if (!now.has_value()) {
            return false;
        }
        before = data_of(*now);
        if (api == Api::Sessions) { // TS 29.486 5.9.2.3: these stay
            for (const char* name : {"ueId", "serviceId", "appSerId"}) {
                if (data.at(name) != before.at(name)) {
                    return tl::make_unexpected(
                        Wrong{std::string("/") + name, "it cannot be changed", 403});
                }
            }
        }
        kept = *now;
        kept["data"] = data;
        if (!resources(api).replace(id, kept)) {
            return false;
        }
    }
    if (api == Api::V2v) {
        auto left = ues_of(before);
        for (const auto& ue : ues_of(data)) {
            left.erase(ue);
        }
        tell(
            left,
            [&](const std::string&) {
                return std::vector{messages::v2v(settings_.server_id, before, nullptr, {}, {})};
            },
            [](const auto&) {});
    }
    start(api, id, kept, true);
    return true;
}

void Services::tell_steered(const std::string& ue) {
    if (peers_.fact) {
        peers_.fact(peers_.gpsi_of(ue),
                    "person-steers",
                    std::ranges::any_of(stores_.sessions.all(), [&](const auto& one) {
                        return one.second.value("established", false) &&
                               data_of(one.second).at("ueId") == ue;
                    }));
    }
}

Services::Removed Services::remove(Api api, const std::string& id) {
    const auto kept = resources(api).get(id);
    if (!kept.has_value()) {
        return Removed::NotThere;
    }
    const auto& data = data_of(*kept);
    if (api == Api::Sessions && kept->value("established", false)) {
        // TS 29.486 5.9.2.4: 204 when the vehicle has ended it. One that is gone has.
        const auto ue = data.at("ueId").get<std::string>();
        if (vehicles_.get(peers_.gpsi_of(ue), Vehicles::Clock::now()).has_value()) {
            const auto ended = std::make_shared<std::promise<bool>>();
            auto answer = ended->get_future();
            tell(
                {ue},
                [&](const std::string&) { return std::vector{messages::session_end(id)}; },
                [ended](const auto& failed) { ended->set_value(failed.empty()); });
            if (answer.wait_for(settings_.answer) != std::future_status::ready || !answer.get()) {
                return Removed::NotAgreed;
            }
        }
    }
    json last;
    {
        const std::lock_guard lock(mutex_);
        const auto now = resources(api).get(id); // a session at the NEF may have come since
        if (!now.has_value() || !resources(api).remove(id)) {
            return Removed::NotThere;
        }
        last = *now;
        reservations_.erase(id);
        if (api == Api::Sessions && last.value("established", false)) {
            tell_steered(data_of(last).at("ueId").get<std::string>());
        }
        if (api == Api::Messages) {
            for (const auto& [delivery, one] : stores_.deliveries.all()) {
                if (one.at("subscription") == id) {
                    stores_.deliveries.remove(delivery);
                    reports_.erase(delivery);
                }
            }
        }
    }
    if (api == Api::V2v) {
        tell(
            ues_of(data),
            [&](const std::string&) {
                return std::vector{messages::v2v(settings_.server_id, data, nullptr, {}, {})};
            },
            [](const auto&) {});
    } else if (api == Api::Groups && peers_.fact) {
        peers_.fact(data.at("groupId").get<std::string>(), "vehicles", nullptr);
    } else if (api == Api::Requirements) {
        for (const auto& [ue, uri] : last.at("sessions").items()) {
            if (peers_.fact) { // nobody watches it any more
                peers_.fact(peers_.gpsi_of(ue), "quality-missed", nullptr);
            }
            peers_.later([this, uri = uri.get<std::string>()] { peers_.release(uri); });
        }
    }
    return Removed::Yes;
}

// TS 23.286 9.4.3.2, TS 29.486 5.2.2.6.
tl::expected<std::optional<std::string>, Services::Wrong> Services::deliver(const std::string& id,
                                                                            const json& delivery) {
    const auto subscription = stores_.messages.get(id);
    if (!subscription.has_value()) {
        return tl::make_unexpected(Wrong{"", "no such subscription", 404});
    }
    if (delivery.contains("ueId") == delivery.contains("groupId")) {
        return tl::make_unexpected(Wrong{"", "either ueId or groupId is needed"});
    }
    if (const auto right = check(Api::Messages, delivery); !right.has_value()) {
        return tl::make_unexpected(right.error());
    }
    const auto& data = data_of(*subscription);
    const auto service = delivery.value("serviceId", data.at("serviceId").get<std::string>());
    if (data.at("serviceId") != service) {
        return tl::make_unexpected(Wrong{"/serviceId", "the subscription is for another", 403});
    }
    const auto geo_id = delivery.value("geoId", data.value("geoId", std::string{}));
    const bool wanted = delivery.value("receptionRepReq", true);
    Waiting waiting{.left = {},
                    .notify =
                        wanted ? delivery.value("notifUri", data.at("notifUri").get<std::string>())
                               : std::string{},
                    .until = std::chrono::steady_clock::now() + settings_.report};
    for (const auto& ue : ues_of(delivery)) {
        // 9.4.3.2 step 2: those that have registered for the service, and are in the area.
        const auto vehicle = vehicles_.get(peers_.gpsi_of(ue), Vehicles::Clock::now());
        if (vehicle.has_value() && vehicle->services.contains(service) &&
            (geo_id.empty() || vehicle->areas.contains(geo_id))) {
            waiting.left.insert(ue);
        }
    }
    const auto to = waiting.left;
    std::optional<std::string> made;
    {
        const std::lock_guard lock(mutex_);
        made = stores_.deliveries.add({{"subscription", id}, {"data", delivery}});
        if (made.has_value() && !to.empty()) {
            reports_.emplace(*made, waiting);
        }
    }
    if (!made.has_value()) {
        return std::optional<std::string>{};
    }
    if (to.empty() && !waiting.notify.empty()) {
        peers_.notify(waiting.notify, "FAIL"); // nobody is there
    }
    const auto report_to = wanted ? settings_.reports_to + *made : std::string{};
    for (const auto& ue : to) {
        peers_.send(peers_.gpsi_of(ue),
                    write_message(messages::delivery(delivery,
                                                     ue,
                                                     service,
                                                     geo_id,
                                                     delivery.at("payload").get<std::string>(),
                                                     report_to)),
                    [this, made, ue, wanted](const app_keys::PhoneSender::Reply& reply) {
                        // Its report comes on its own (6.5.1.3), or in the 200 already.
                        if (!reply.has_value() ||
                            (wanted && !reply->empty() && read_message(*reply))) {
                            reported(*made, ue, reply.has_value() && agreed(*reply));
                        }
                    },
                    Method::Post,
                    {});
    }
    return made;
}

void Services::reported(const std::string& delivery, const std::string& ue, bool well) {
    std::optional<Waiting> over;
    {
        const std::lock_guard lock(mutex_);
        const auto it = reports_.find(delivery);
        if (it == reports_.end() || it->second.left.erase(ue) == 0) {
            return;
        }
        it->second.failed = it->second.failed || !well;
        if (it->second.left.empty()) {
            over = it->second;
            reports_.erase(it);
        }
    }
    if (over.has_value() && !over->notify.empty()) {
        peers_.notify(over->notify, over->failed ? "FAIL" : "SUCCESS");
    }
}

// TS 23.286 9.12.3. The QoS comes from the NEF (TS 29.122 AsSessionWithQoS) in place of the SEAL
// server for network resources.
void Services::reserve(const std::string& id, const json& data) {
    const auto ues = ues_of(data);
    {
        const std::lock_guard lock(mutex_);
        reservations_[id] = {.left = ues,
                             .notify = data.at("notifUri").get<std::string>(),
                             .until = std::chrono::steady_clock::now() + settings_.allocation};
    }
    const auto service = data.at("serviceId").get<std::string>();
    const auto reference =
        settings_.qos.at(data.at("appRequirement").at("serviceLevel").get<std::string>());
    for (const auto& ue : ues) {
        const auto vehicle = vehicles_.get(peers_.gpsi_of(ue), Vehicles::Clock::now());
        if (!vehicle.has_value()) { // its address is not known
            reserved(id, ue, false);
            continue;
        }
        const auto& address = vehicle->reception.address;
        const auto server = settings_.addresses.at(service);
        const json body{
            {"notificationDestination",
             settings_.self_base + "/vae-callback/v1/qos/" + id + "/" +
                 sbi_core::uri::encode_path_segment(ue)},
            {address.find(':') == std::string::npos ? "ueIpv4Addr" : "ueIpv6Addr", address},
            {"qosReference", reference},
            {"flowInfo",
             json::array({{{"flowId", 1},
                           {"flowDescriptions",
                            {"permit out ip from " + server + " to " + address,
                             "permit in ip from " + address + " to " + server}}}})},
            {"events",
             {"SUCCESSFUL_RESOURCES_ALLOCATION",
              "FAILED_RESOURCES_ALLOCATION",
              "QOS_GUARANTEED",
              "QOS_NOT_GUARANTEED"}}};
        peers_.later([this, id, ue, body] {
            const auto uri = peers_.reserve(body);
            if (!uri.has_value()) {
                reserved(id, ue, false);
                return;
            }
            {
                const std::lock_guard lock(mutex_);
                if (auto kept = stores_.requirements.get(id)) {
                    (*kept)["sessions"][ue] = *uri;
                    stores_.requirements.replace(id, *kept);
                    return;
                }
            }
            peers_.release(*uri); // it was removed in the meantime
        });
    }
}

void Services::reserved(const std::string& id, const std::string& ue, bool well) {
    std::string uri;
    {
        const std::lock_guard lock(mutex_);
        const auto it = reservations_.find(id);
        if (it == reservations_.end() || it->second.left.erase(ue) == 0) {
            return;
        }
        if (well && !it->second.left.empty()) {
            return;
        }
        uri = it->second.notify; // the first that fails decides
        reservations_.erase(it);
    }
    peers_.notify(uri,
                  {{"resourceUri", uri_of(Api::Requirements, id)},
                   {"result", well ? "SUCCESSFUL" : "FAILURE"}});
}

bool Services::qos_event(const std::string& id, const std::string& ue, const json& notification) {
    const auto kept = stores_.requirements.get(id);
    if (!kept.has_value() || !ues_of(data_of(*kept)).contains(ue)) {
        return false;
    }
    for (const auto& report : notification.at("eventReports")) {
        const auto event = report.at("event").get<std::string>();
        if (event == "SUCCESSFUL_RESOURCES_ALLOCATION") {
            reserved(id, ue, true);
        } else if (event == "FAILED_RESOURCES_ALLOCATION") {
            reserved(id, ue, false);
        } else if (event.starts_with("QOS_NOT_GUARANTEED") || event == "QOS_GUARANTEED") {
            if (peers_.fact) {
                peers_.fact(peers_.gpsi_of(ue), "quality-missed", event != "QOS_GUARANTEED");
            }
            // TS 23.286 9.20.3 step 4: what the network says becomes a level of automation.
            peers_.later([this,
                          ue,
                          service = data_of(*kept).at("serviceId").get<std::string>(),
                          loa = event == "QOS_GUARANTEED"
                                    ? settings_.loa_guaranteed
                                    : settings_.loa_not_guaranteed] { adapt(ue, service, loa); });
        }
    }
    return true;
}

// TS 29.486 5.13.2.5 and 5.13.2.6.
void Services::adapt(const std::string& ue, const std::string& service, const std::string& loa) {
    for (const auto& [id, kept] : stores_.control.all()) {
        const auto& data = data_of(kept);
        if (!matches(data.at("subscTarget"), ue, service)) {
            continue;
        }
        const auto uri = data.at("notifUri").get<std::string>();
        const auto answer = peers_.ask(
            uri + "/req-qos-adapt",
            {{"subscriptionId", id},
             {"adaptReports",
              {{{"ueIdsList", {ue}}, {"serviceId", service}, {"qosChangeInfo", {{"loa", loa}}}}}}});
        if (!answer.has_value() || answer->first / 100 != 2) {
            continue;
        }
        if (answer->first == 200) {
            const auto body = json::parse(answer->second, nullptr, /*allow_exceptions=*/false);
            if (!body.is_object() || body.value("result", json()) != "POSITIVE") {
                continue;
            }
        }
        peers_.notify(
            uri + "/qos-change",
            {{"subscriptionId", id}, {"reports", {{{"ueIdsList", {ue}}, {"serviceId", service}}}}});
    }
}

Services::Answer Services::from_vehicle(const app_keys::PhoneContext& phone,
                                        const Element& message) {
    // The one that TLS has shown, not the one that the message names.
    const auto known = vehicles_.get(phone.gpsi, Vehicles::Clock::now());
    const auto named = id_in(message, "V2X-UE-id");
    const auto& name = message.name;
    if (name == "registration-info") {
        return registration(phone, message);
    }
    if (name == "service-discovery-info") { // before it registers (6.6)
        return peers_.gpsi_of(named) == phone.gpsi ? discovery(named) : result(name, false);
    }
    const bool own = known.has_value() && (named.empty() || peers_.gpsi_of(named) == phone.gpsi);
    if (name == "de-registration-info") {
        return result(name, own && vehicles_.remove(phone.gpsi, ids_in(message, "V2X-service-id")));
    }
    if (name == "location-tracking-info") {
        const auto operation = message.value("operation");
        const auto geo_id = id_in(message, "geo-id");
        const bool well = own && !geo_id.empty() &&
                          (operation == "subscribe"     ? vehicles_.enter(phone.gpsi, geo_id)
                           : operation == "unsubscribe" ? vehicles_.leave(phone.gpsi, geo_id)
                                                        : false);
        return result(name, well, {leaf("operation", operation)});
    }
    if (!own) {
        return {.status = 403};
    }
    if (name == "message-info" && message.child("payload") != nullptr) {
        return uplink(phone.gpsi, known->ue_id, message);
    }
    if (name == "message-info" || name == "reception-report") {
        // To the URI that the message has named: the delivery is its last part.
        const auto slash = phone.path.rfind('/');
        if (slash == std::string::npos || message.child("result") == nullptr) {
            return {.status = 400};
        }
        reported(phone.path.substr(slash + 1), known->ue_id, agreed(write_message(message)));
        return {};
    }
    if (name == "id-list-notification") {
        return group_changed(known->ue_id, message);
    }
    return {.status = 400};
}

Services::Answer Services::registration(const app_keys::PhoneContext& phone,
                                        const Element& message) {
    const auto ue = id_in(message, "V2X-UE-id");
    const auto wanted = ids_in(message, "V2X-service-id");
    const auto uri = message.value("reception-uri");
    auto reception = uri.empty() ? std::optional(Reception{.address = phone.address, .port = 0})
                                 : parse_reception(uri);
    // It gets messages where it calls from, so that nobody has them sent to another.
    if (peers_.gpsi_of(ue) != phone.gpsi || !reception.has_value() ||
        reception->address != phone.address) {
        return result(message.name, false);
    }
    std::set<std::string> services;
    std::ranges::copy_if(wanted, std::inserter(services, services.end()), [&](const auto& id) {
        return settings_.services.empty() || settings_.services.contains(id);
    });
    if (services.empty() || services.size() > 100 ||
        !vehicles_.add(phone.gpsi,
                       {.ue_id = ue,
                        .services = services,
                        .areas = {},
                        .a_kid = phone.id,
                        .reception = *reception,
                        .until = {}},
                       Vehicles::Clock::now())) {
        return result(message.name, false);
    }
    std::vector<Element> accepted;
    if (services != wanted) {
        for (const auto& id : services) {
            accepted.push_back(identity("v2x-service-id", id));
        }
    }
    return result(message.name, true, std::move(accepted));
}

Services::Answer Services::discovery(const std::string& ue) const {
    std::map<std::string, std::vector<Element>> by_address;
    for (const auto& [service, address] : settings_.addresses) {
        by_address[address].push_back(identity("v2x-service-id", service));
    }
    Element data{.name = "service-discovery-data"};
    for (auto& [address, services] : by_address) {
        services.push_back(identity("v2x-as-address", address));
        data.children.push_back({.name = "v2x-service-map", .children = services});
    }
    const bool well = !data.children.empty();
    std::vector<Element> more{identity("v2x-ue-id", ue)};
    if (well) {
        more.push_back(std::move(data));
    }
    return result("service-discovery-info", well, std::move(more));
}

// TS 23.286 9.4.4, TS 29.486 5.2.2.5: to every application that has subscribed to the service, for
// everywhere or for this area.
Services::Answer
Services::uplink(const std::string& gpsi, const std::string& ue, const Element& message) {
    const auto service = id_in(message, "V2X-service-id");
    const auto geo_id = id_in(message, "geo-id");
    bool taken = false;
    for (const auto& [id, kept] : stores_.messages.all()) {
        const auto& data = data_of(kept);
        if ((!service.empty() && data.at("serviceId") != service) ||
            (data.contains("geoId") && data.at("geoId") != geo_id)) {
            continue;
        }
        json notice{{"resourceUri", uri_of(Api::Messages, id)},
                    {"ueId", ue},
                    {"payload", message.value("payload")}};
        if (!service.empty()) {
            notice["serviceId"] = service;
        }
        if (!geo_id.empty()) {
            notice["geoId"] = geo_id;
        }
        peers_.notify(data.at("notifUri").get<std::string>(), std::move(notice));
        taken = true;
    }
    const auto uri = message.value("message-reception-uri");
    if (message.child("message-reception-ind") != nullptr && !uri.empty()) { // 6.5.2.3
        const auto to = parse_reception(uri);
        const auto vehicle = vehicles_.get(gpsi, Vehicles::Clock::now());
        if (to.has_value() && vehicle.has_value() && to->address == vehicle->reception.address &&
            (to->port == vehicle->reception.port || vehicle->reception.port == 0)) {
            peers_.send(
                gpsi,
                write_message({.name = "message-info",
                               .children = {leaf("result", taken ? "success" : "fail")}}),
                [](const auto&) {},
                Method::Post,
                to->path);
        }
    }
    return {};
}

// TS 24.486 6.8.2.2, TS 29.486 5.8.2.5.
Services::Answer Services::group_changed(const std::string& ue, const Element& message) {
    const auto wanted = id_in(message, "dynamic-group-id");
    json joined = json::array();
    json left = json::array();
    json notice;
    std::string uri;
    {
        const std::lock_guard lock(mutex_);
        const auto all = stores_.groups.all();
        const auto it = std::ranges::find_if(
            all, [&](const auto& entry) { return data_of(entry.second).at("groupId") == wanted; });
        if (it == all.end()) {
            return {.status = 404};
        }
        auto kept = it->second;
        const auto leader = data_of(kept).at("leaderId").get<std::string>();
        auto members = kept.at("members").get<std::set<std::string>>();
        for (const auto& child : message.children) {
            const auto member = id_in(child, "v2x-ue-id");
            const auto scope = child.value("group-scope");
            if (member.empty()) {
                continue;
            }
            if (ue != leader && ue != member) { // another's
                return {.status = 403};
            }
            if (scope == "joined" && members.size() < kMostMembers &&
                members.insert(member).second) {
                joined.push_back(member);
            } else if (scope == "left" && members.erase(member) > 0) {
                left.push_back(member);
            }
        }
        if (joined.empty() && left.empty()) {
            return {};
        }
        kept["members"] = members;
        stores_.groups.replace(it->first, kept);
        if (peers_.fact) {
            peers_.fact(wanted, "vehicles", members.size());
        }
        uri = data_of(kept).at("notifUri").get<std::string>();
        notice = {{"resourceUri", uri_of(Api::Groups, it->first)}};
    }
    if (!joined.empty()) {
        notice["joinedUeIds"] = joined;
    }
    if (!left.empty()) {
        notice["leftUeIds"] = left;
    }
    peers_.notify(uri, notice);
    return {};
}

void Services::tick() {
    vehicles_.expire(Vehicles::Clock::now());
    for (const auto& [id, kept] : stores_.deliveries.all()) {
        if (past(data_of(kept))) {
            stores_.deliveries.remove(id);
        }
    }
    for (const auto api : {Api::Groups, Api::Requirements}) {
        for (const auto& [id, kept] : resources(api).all()) {
            if (past(data_of(kept))) {
                remove(api, id);
            }
        }
    }
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::pair<std::string, std::string>> silent;
    std::vector<std::string> quiet;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& [id, waiting] : reports_) {
            for (const auto& ue : waiting.left) {
                if (waiting.until <= now) {
                    silent.emplace_back(id, ue);
                }
            }
        }
        for (const auto& [id, waiting] : reservations_) {
            if (waiting.until <= now) {
                quiet.push_back(id);
            }
        }
    }
    for (const auto& [id, ue] : silent) {
        reported(id, ue, false);
    }
    // Nobody has refused: the QoS is there for all that the NEF has a session of.
    for (const auto& id : quiet) {
        const auto kept = stores_.requirements.get(id);
        for (const auto& ue : kept.has_value() ? ues_of(data_of(*kept)) : std::set<std::string>{}) {
            reserved(id, ue, kept->at("sessions").contains(ue));
        }
    }
}

tl::expected<Services::Settings, std::string> parse_settings(const json& config) {
    Services::Settings out;
    try {
        for (const auto& [geo_id, services] : config.at("service_areas").items()) {
            out.services.merge(services.get<std::set<std::string>>());
        }
        out.groups = config.at("v2x_groups").get<std::map<std::string, std::vector<std::string>>>();
        out.addresses =
            config.at("v2x_service_addresses").get<std::map<std::string, std::string>>();
        for (const auto& [service, address] : out.addresses) {
            boost::system::error_code wrong;
            boost::asio::ip::make_address(address, wrong);
            if (wrong) {
                return tl::make_unexpected("v2x_service_addresses: " + address +
                                           " is no IP address");
            }
        }
        const auto& pool = config.at("layer2_groups");
        out.first_layer2_group = pool.at("first").get<unsigned>();
        out.last_layer2_group = pool.at("last").get<unsigned>();
        if (out.first_layer2_group > out.last_layer2_group || out.last_layer2_group > 0xFFFFFF) {
            return tl::make_unexpected(std::string("layer2_groups: 24 bits, the first below"));
        }
        for (const auto& [service, one] : config.at("pc5_parameters").items()) {
            Pc5Parameters parameters{
                .plmns = one.at("plmns").get<std::vector<std::string>>(),
                .layer2_ids = one.at("layer2_ids").get<std::vector<std::string>>(),
                .radio_parameters = one.at("radio_parameters").get<std::vector<std::string>>(),
                .area = {},
                .not_served_by_eutran = one.at("authorized_when_not_served").get<bool>(),
                .provisioning_policies = one.value("provisioning_policies", ""),
                .valid = std::chrono::hours(one.at("valid_hours").get<int>())};
            for (const auto& corner : one.at("area")) {
                parameters.area.push_back({.latitude = corner.at("latitude").get<double>(),
                                           .longitude = corner.at("longitude").get<double>()});
            }
            if (parameters.plmns.empty() || parameters.layer2_ids.empty() ||
                parameters.radio_parameters.empty() || parameters.area.size() < 3 ||
                parameters.area.size() > 15) {
                return tl::make_unexpected("pc5_parameters: " + service +
                                           " needs PLMNs, layer 2 IDs, radio parameters and an "
                                           "area of 3 to 15 corners");
            }
            out.pc5.emplace(service, std::move(parameters));
        }
        out.qos = config.at("service_levels").get<std::map<std::string, std::string>>();
        out.loa_guaranteed =
            config.at("levels_of_automation").at("qos_guaranteed").get<std::string>();
        out.loa_not_guaranteed =
            config.at("levels_of_automation").at("qos_not_guaranteed").get<std::string>();
        out.report =
            std::chrono::seconds(config.at("vehicle_messages").at("report_seconds").get<int>());
        out.allocation = std::chrono::seconds(config.at("qos_allocation_seconds").get<int>());
    } catch (const json::exception& e) {
        return tl::make_unexpected(std::string(e.what()));
    }
    return out;
}

} // namespace vae
