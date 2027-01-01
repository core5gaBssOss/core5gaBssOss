#include "core_data.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <set>
#include <utility>

namespace adaes {

using nlohmann::json;

namespace {

constexpr const char* kSlice = "slice:";
constexpr const char* kOrder = "order:";
// Features of table 5.6.4-1 of TS 29.522: 1, UE mobility, 11, DN performance, and 33, network
// slice load.
constexpr const char* kUeMobility = "1";
constexpr const char* kDnPerformance = "400";
constexpr const char* kSliceLoad = "100000000";

std::string name_of(const Service& service, const std::string& phone) {
    return service.id + " " + phone;
}

} // namespace

CoreData::CoreData(Settings settings,
                   ue_tracking::Resources& subscriptions,
                   nf_config::StateMap& kept,
                   const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), subscriptions_(subscriptions), kept_(kept), client_(tls),
      token_(client_,
             settings_.nrf_base + "/oauth2/token",
             settings_.instance_id,
             "3gpp-analyticsexposure",
             "NEF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
    for (const auto& [name, text] : kept_.load()) {
        const auto stored = json::parse(text);
        if (name.starts_with(kSlice)) {
            slices_[name.substr(std::string(kSlice).size())] = slice_history_of(stored);
        } else if (name.starts_with(kOrder)) {
            orders_[name.substr(std::string(kOrder).size())] = {
                .key = stored.at("key").get<std::string>(),
                .location = stored.at("location").get<std::string>(),
                .rates =
                    stored.contains("average")
                        ? std::optional(Rates{.average = stored.at("average").get<std::int64_t>(),
                                              .highest = stored.at("highest").get<std::int64_t>()})
                        : std::nullopt};
        }
    }
}

json CoreData::to_json(const Order& order) {
    json out{{"key", order.key}, {"location", order.location}};
    if (order.rates.has_value()) {
        out["average"] = order.rates->average;
        out["highest"] = order.rates->highest;
    }
    return out;
}

std::optional<json> CoreData::slice(const json& subscription) const {
    const std::lock_guard lock(mutex_);
    const auto found = slices_.find(slice_key(subscription.at("sliceId")));
    return found == slices_.end() ? std::nullopt : slice_usage(subscription, found->second);
}

std::optional<json> CoreData::application(const json& subscription) const {
    std::map<std::string, Rates> by_phone;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& phone : phones_of(subscription)) {
            const auto order =
                orders_.find(subscription.at("valServiceId").get<std::string>() + " " + phone);
            if (order != orders_.end() && order->second.rates.has_value()) {
                by_phone[phone] = *order->second.rates;
            }
        }
    }
    return performance(subscription, by_phone);
}

std::optional<json> CoreData::api(const json& subscription) const {
    const std::lock_guard lock(mutex_);
    const auto found = apis_.find(subscription.at("serviceApiName").get<std::string>());
    return found == apis_.end()
               ? std::nullopt
               : std::optional<json>(std::in_place, api_analytics(subscription, found->second));
}

std::optional<json> CoreData::groups(const json& subscription) const {
    const std::lock_guard lock(mutex_);
    return group_routes(subscription, ways_);
}

bool CoreData::reported(const std::string& key, const json& notification) {
    const auto rates = rates_of(notification);
    const std::lock_guard lock(mutex_);
    const auto order =
        std::ranges::find_if(orders_, [&](const auto& one) { return one.second.key == key; });
    if (order == orders_.end()) {
        return false;
    }
    if (rates.has_value()) {
        order->second.rates = rates;
        kept_.put(kOrder + order->first, to_json(order->second).dump());
    }
    return true;
}

std::optional<sbi_core::http2::ClientResponse>
CoreData::nef(const char* method, const std::string& url, const json& body) {
    const auto bearer = token_.get_bearer_token();
    if (!bearer.has_value()) {
        spdlog::warn("adaes: no token for the NEF: {}", bearer.error());
        return std::nullopt;
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.headers.emplace("authorization", "Bearer " + *bearer);
    if (!body.is_null()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
    }
    auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::warn("adaes: the NEF does not answer: {}", resp.error());
        return std::nullopt;
    }
    return *resp;
}

std::optional<json> CoreData::fetch(const json& request) {
    const auto resp = nef("POST",
                          settings_.nef_base + "/3gpp-analyticsexposure/v1/" +
                              sbi_core::uri::encode_path_segment(settings_.af_id) + "/fetch",
                          request);
    if (!resp.has_value() || resp->status == 204) { // it has no data
        return std::nullopt;
    }
    if (resp->status != 200) {
        spdlog::warn("adaes: the NEF does not tell {}: HTTP {}",
                     request.at("analyEvent").get<std::string>(),
                     resp->status);
        return std::nullopt;
    }
    return std::optional<json>(std::in_place, json::parse(resp->body));
}

void CoreData::get_way(const std::string& phone) {
    const auto data = fetch(
        {{"analyEvent", "UE_MOBILITY"}, {"tgtUe", {{"gpsi", phone}}}, {"suppFeat", kUeMobility}});
    if (!data.has_value()) {
        return;
    }
    auto way = way_of(*data);
    if (way.empty()) {
        spdlog::warn("adaes: the NEF names no cells: it has to show the network area to this "
                     "server (network_area_consumers)");
    }
    const std::lock_guard lock(mutex_);
    ways_[phone] = std::move(way);
}

void CoreData::get_slice(const std::string& key, const json& snssai) {
    const auto data = fetch({{"analyEvent", "NS_LOAD_LEVEL"},
                             {"analyEventFilter", {{"snssais", json::array({snssai})}}},
                             {"suppFeat", kSliceLoad}});
    if (!data.has_value()) {
        return;
    }
    for (const auto& one : data->value("nsLoadLevelData", json::array())) {
        if (slice_key(one.at("snssai")) != key) {
            continue;
        }
        const std::lock_guard lock(mutex_);
        note_load(slices_[key],
                  one.at("loadLevelInformation").get<std::int64_t>(),
                  Clock::now(),
                  settings_.history);
        kept_.put(kSlice + key, adaes::to_json(slices_[key]).dump());
    }
}

void CoreData::keep_order(const std::string& name,
                          const std::string& phone,
                          const Service& service) {
    Order order;
    {
        const std::lock_guard lock(mutex_);
        auto& mine = orders_[name];
        if (mine.key.empty()) {
            mine.key = sbi_core::generate_uuid_v4();
            kept_.put(kOrder + name, to_json(mine).dump());
        }
        order = mine;
    }
    if (!order.location.empty()) {
        const auto resp = nef("GET", order.location);
        if (!resp.has_value() || resp->status != 404) {
            return;
        }
    }
    json filter{{"dnn", service.dnn}};
    if (!service.snssai.is_null()) {
        filter["snssai"] = service.snssai;
    }
    const auto resp = nef(
        "POST",
        settings_.nef_base + "/3gpp-analyticsexposure/v1/" +
            sbi_core::uri::encode_path_segment(settings_.af_id) + "/subscriptions",
        {{"analyEventsSubs",
          json::array({json{{"analyEvent", "DN_PERFORMANCE"},
                            {"analyEventFilter", std::move(filter)},
                            {"tgtUe", {{"gpsi", phone}}}}})},
         {"analyRepInfo", {{"notifMethod", "PERIODIC"}, {"repPeriod", settings_.period.count()}}},
         {"notifUri", settings_.callback_base + "/" + order.key},
         {"notifId", order.key},
         {"suppFeat", kDnPerformance}});
    if (!resp.has_value() || resp->status != 201 || !resp->headers.contains("location")) {
        spdlog::warn("adaes: the NEF does not report the data rates of a phone{}",
                     resp.has_value() ? ": HTTP " + std::to_string(resp->status) : "");
        return;
    }
    const auto& at = resp->headers.find("location")->second;
    const std::lock_guard lock(mutex_);
    auto& mine = orders_[name];
    mine.location = at.starts_with("/") ? settings_.nef_base + at : at;
    kept_.put(kOrder + name, to_json(mine).dump());
}

void CoreData::end_order(const std::string& name) {
    std::string location;
    {
        const std::lock_guard lock(mutex_);
        location = orders_.at(name).location;
    }
    if (!location.empty()) {
        const auto resp = nef("DELETE", location);
        if (!resp.has_value() || (resp->status / 100 != 2 && resp->status != 404)) {
            return; // tried again in the next period
        }
    }
    const std::lock_guard lock(mutex_);
    orders_.erase(name);
    kept_.remove(kOrder + name);
}

void CoreData::get_api(const Ccf& ccf, const std::string& api_name) {
    const auto to = Clock::now();
    const auto from = to - settings_.window;
    const auto resp =
        ccf("/logs/v1/apiInvocationLogs?supported-features=1&api-name=" +
            sbi_core::uri::encode_query_value(api_name) + "&time-range-start=" +
            sbi_core::uri::encode_query_value(sbi_core::format_rfc3339(from)) +
            "&time-range-end=" + sbi_core::uri::encode_query_value(sbi_core::format_rfc3339(to)));
    if (!resp.has_value() || (resp->status != 200 && resp->status != 404)) {
        spdlog::warn("adaes: the CAPIF core function tells no calls of {}: {}",
                     api_name,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return;
    }
    const auto logs = resp->status == 200
                          ? json::parse(resp->body).value("multipleInvocationLogs", json::array())
                          : json::array();
    const std::lock_guard lock(mutex_);
    // 404 says that there is no log. For an API of which there never was one that may also be
    // because this server may not read it, or there is no such API: then nothing is known.
    if (logs.empty() && !apis_.contains(api_name)) {
        return;
    }
    apis_[api_name] = api_usage(logs, from, to);
}

void CoreData::keep_up(const Ccf& ccf) {
    std::map<std::string, json> slices;
    std::map<std::string, std::pair<std::string, const Service*>> phones;
    std::set<std::string> apis;
    std::set<std::string> travellers;
    const auto now = Clock::now();
    for (const auto& [id, stored] : subscriptions_.all()) {
        const auto listener = listener_of(stored);
        if (listener.over(now)) {
            continue;
        }
        if (listener.kind == "slice-usage") {
            const auto& slice = listener.content.at("sliceId");
            slices[slice_key(slice)] = slice;
        } else if (listener.kind == "application") {
            const auto service =
                std::ranges::find(settings_.services,
                                  listener.content.at("valServiceId").get<std::string>(),
                                  &Service::id);
            if (service == settings_.services.end()) {
                continue; // the operator has removed it
            }
            for (const auto& phone : phones_of(listener.content)) {
                phones[name_of(*service, phone)] = {phone, &*service};
            }
        } else if (listener.kind == "service-api") {
            apis.insert(listener.content.at("serviceApiName").get<std::string>());
        } else if (listener.kind == "group-routes") {
            for (const auto& phone : members_of(listener.content)) {
                travellers.insert(phone);
            }
        }
    }
    std::set<std::string> ended;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& [name, unused] : orders_) {
            if (!phones.contains(name)) {
                ended.insert(name);
            }
        }
        std::erase_if(apis_, [&](const auto& one) { return !apis.contains(one.first); });
        std::erase_if(ways_, [&](const auto& one) { return !travellers.contains(one.first); });
    }
    // What one of them answers wrongly must not stop the others.
    const auto try_it = [](const auto& what) {
        try {
            what();
        } catch (const std::exception& e) {
            spdlog::warn("adaes: what came cannot be read: {}", e.what());
        }
    };
    if (!settings_.nef_base.empty()) {
        for (const auto& [key, snssai] : slices) {
            try_it([&] { get_slice(key, snssai); });
        }
        for (const auto& [name, one] : phones) {
            try_it([&] { keep_order(name, one.first, *one.second); });
        }
        for (const auto& name : ended) {
            try_it([&] { end_order(name); });
        }
        for (const auto& phone : travellers) {
            try_it([&] { get_way(phone); });
        }
    }
    if (ccf) {
        for (const auto& name : apis) {
            try_it([&] { get_api(ccf, name); });
        }
    }
}

} // namespace adaes
