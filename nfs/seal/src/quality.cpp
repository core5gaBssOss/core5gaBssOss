#include "quality.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <exception>
#include <optional>
#include <utility>

#include "places.hpp"

namespace seal {

using nlohmann::json;

namespace {

Refusal bad(const std::string& why, const std::string& where) {
    return {.status = 400, .why = why, .where = where};
}
Refusal gone() {
    return {.status = 404, .why = "no such subscription", .where = ""};
}
bool is_over(const json& kept) {
    return kept.at("over").get<bool>() ||
           sbi_core::parse_rfc3339(kept.at("content").at("duration").get<std::string>())
                   .value_or(Clock::time_point::min()) <= Clock::now();
}

} // namespace

tl::expected<Qualities, std::string> parse_qualities(const json& setting) {
    Qualities out;
    try {
        for (const auto& entry : setting) {
            const auto name = entry.at("name").get<std::string>();
            Quality quality{.reference = entry.at("qos_reference").get<std::string>(),
                            .dnn = entry.value("dnn", ""),
                            .snssai = nullptr};
            if (entry.contains("sst")) {
                quality.snssai = {{"sst", entry.at("sst").get<int>()}};
                if (const auto sd = entry.value("sd", ""); !sd.empty()) {
                    quality.snssai["sd"] = sd;
                }
            }
            if (name.empty() || quality.reference.empty() ||
                !out.emplace(name, std::move(quality)).second) {
                return tl::make_unexpected("each quality needs a name of its own and a reference");
            }
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

tl::expected<std::string, Refusal> NefQuality::order(const std::string& gpsi,
                                                     const Quality& quality) {
    json body{{"gpsi", gpsi},
              {"qosReference", quality.reference},
              {"notificationDestination", callback_},
              {"supportedFeatures", "0"}};
    if (!quality.dnn.empty()) {
        body["dnn"] = quality.dnn;
    }
    if (!quality.snssai.is_null()) {
        body["snssai"] = quality.snssai;
    }
    return nef_.create("subscriptions", body);
}

bool NefQuality::cancel(const std::string& uri) {
    const auto ended = nef_.send("DELETE", uri, json());
    return ended.has_value() || ended.error().status == 404;
}

NetworkQuality::NetworkQuality(nf_config::StateMap& state,
                               Settings settings,
                               Services services,
                               const Groups& groups,
                               Qualities qualities,
                               QualityOrders& orders)
    : settings_(settings), services_(std::move(services)), groups_(groups),
      qualities_(std::move(qualities)), orders_(orders), subscriptions_(state, settings.most),
      settling_([this](const std::stop_token& stop) { settle_all(stop); }) {}

std::optional<Refusal> NetworkQuality::check(const std::string& caller, json& content) const {
    if (services_of(*services_(), caller).empty()) {
        return Refusal{.status = 403, .why = "the caller acts for no service", .where = ""};
    }
    constexpr std::array kWho{"valUes", "valGroupId", "valTgtUe"};
    if (std::ranges::count_if(kWho, [&](const char* who) { return content.contains(who); }) != 1) {
        return bad("it is for users, for a group or for one user", "/valTgtUe");
    }
    if (content.contains("bdtId")) {
        return bad("it is not offered", "/bdtId");
    }
    if (!qualities_.contains(content.value("uniQosReq", std::string{}))) {
        return bad("the operator offers no quality with this name", "/uniQosReq");
    }
    const auto latest = Clock::now() + settings_.longest;
    content["duration"] = sbi_core::format_rfc3339(std::min(
        latest,
        sbi_core::parse_rfc3339(content.value("duration", std::string{})).value_or(latest)));
    if (content.contains("suppFeat")) {
        const auto asked = content.at("suppFeat").get<std::string>();
        // Table 7.4.1.6-1: enNB (5), for more than one user.
        const bool ennb =
            asked.size() > 1 && std::stoi(asked.substr(asked.size() - 2, 1), nullptr, 16) % 2 == 1;
        content["suppFeat"] = ennb ? "10" : "0";
    }
    content.erase("reqTestNotif"); // features 1 and 2 are not offered
    content.erase("wsNotifCfg");
    return std::nullopt;
}

tl::expected<std::set<std::string>, Refusal> NetworkQuality::phones_of(const std::string& caller,
                                                                       const json& content) const {
    const auto services = services_();
    const auto mine = services_of(*services, caller);
    std::set<std::string> out;
    if (content.contains("valGroupId")) {
        const auto known =
            groups_.list(*services, caller, content.at("valGroupId").get<std::string>(), "");
        if (known.empty()) {
            return tl::make_unexpected(Refusal{.status = 404, .why = "no such group", .where = ""});
        }
        for (const auto& [id, document] : known) {
            for (const auto& member : document.value("members", json::array())) {
                if (auto gpsi = gpsi_of(*services, mine, member)) {
                    out.insert(*std::move(gpsi));
                }
            }
        }
        return out;
    }
    json users = json::array();
    if (content.contains("valTgtUe")) {
        users.push_back(content.at("valTgtUe"));
    }
    for (const auto& id : content.value("valUes", json::array())) {
        users.push_back({{"valUeId", id}});
    }
    for (const auto& user : users) {
        auto gpsi = gpsi_of(*services, mine, user);
        if (!gpsi.has_value()) {
            return tl::make_unexpected(Refusal{
                .status = 404, .why = "no phone of its services: " + user.dump(), .where = ""});
        }
        out.insert(*std::move(gpsi));
    }
    return out;
}

tl::expected<NetworkQuality::Phones, Refusal>
NetworkQuality::order(const std::set<std::string>& gpsis, const Quality& quality) {
    Phones made;
    for (const auto& gpsi : gpsis) {
        auto uri = orders_.order(gpsi, quality);
        if (!uri.has_value()) {
            cancel(made);
            if (!made.empty()) {
                spdlog::error("seal: {} orders stay at the NEF until they end", made.size());
            }
            return tl::make_unexpected(uri.error());
        }
        made[gpsi] = *std::move(uri);
    }
    return made;
}

void NetworkQuality::cancel(Phones& phones) {
    std::erase_if(phones, [&](const auto& one) { return orders_.cancel(one.second); });
}

tl::expected<NetworkQuality::Subscription, Refusal>
NetworkQuality::create(const std::string& caller, json content) {
    if (auto wrong = check(caller, content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const auto gpsis = phones_of(caller, content);
    if (!gpsis.has_value()) {
        return tl::make_unexpected(gpsis.error());
    }
    const std::lock_guard lock(changing_);
    auto phones = order(*gpsis, qualities_.at(content.at("uniQosReq").get<std::string>()));
    if (!phones.has_value()) {
        return tl::make_unexpected(phones.error());
    }
    const auto id = subscriptions_.add({{"owner", caller},
                                        {"content", content},
                                        {"phones", *phones},
                                        {"leaving", json::array()},
                                        {"over", false}});
    if (!id.has_value()) {
        cancel(*phones);
        return tl::make_unexpected(
            Refusal{.status = 500, .why = "too many subscriptions", .where = ""});
    }
    return Subscription{.id = *id, .content = std::move(content)};
}

tl::expected<json, Refusal> NetworkQuality::read(const std::string& caller,
                                                 const std::string& id) const {
    const auto kept = subscriptions_.get(id);
    if (!kept.has_value() || is_over(*kept)) {
        return tl::make_unexpected(gone());
    }
    if (kept->at("owner") != caller) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "it is another server's", .where = ""});
    }
    return kept->at("content");
}

tl::expected<json, Refusal>
NetworkQuality::replace(const std::string& caller, const std::string& id, json content) {
    if (const auto before = read(caller, id); !before.has_value()) {
        return before;
    }
    if (auto wrong = check(caller, content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const auto gpsis = phones_of(caller, content);
    if (!gpsis.has_value()) {
        return tl::make_unexpected(gpsis.error());
    }
    const std::lock_guard lock(changing_);
    auto kept = subscriptions_.get(id);
    if (!kept.has_value() || is_over(*kept)) {
        return tl::make_unexpected(gone());
    }
    const auto& wanted = content.at("uniQosReq");
    auto old = kept->at("phones").get<Phones>();
    auto leaving = kept->at("leaving").get<std::set<std::string>>();
    Phones phones;
    auto missing = *gpsis;
    if (kept->at("content").at("uniQosReq") == wanted) {
        for (const auto& gpsi : *gpsis) { // these stay as they are
            if (auto one = old.extract(gpsi)) {
                missing.erase(gpsi);
                phones.insert(std::move(one));
            }
        }
    }
    auto made = order(missing, qualities_.at(wanted.get<std::string>()));
    if (!made.has_value()) {
        return tl::make_unexpected(made.error()); // the old quality stays
    }
    phones.merge(*made);
    cancel(old);
    for (const auto& [gpsi, uri] : old) {
        leaving.insert(uri);
    }
    subscriptions_.replace(id,
                           {{"owner", caller},
                            {"content", content},
                            {"phones", phones},
                            {"leaving", leaving},
                            {"over", false}});
    return content;
}

tl::expected<json, Refusal>
NetworkQuality::change(const std::string& caller, const std::string& id, const json& patch) {
    auto content = read(caller, id);
    if (!content.has_value()) {
        return content;
    }
    for (const char* who : {"valUes", "valGroupId", "valTgtUe"}) {
        if (patch.contains(who)) { // another kind takes the place of the present one
            for (const char* other : {"valUes", "valGroupId", "valTgtUe"}) {
                content->erase(other);
            }
        }
    }
    content->merge_patch(patch);
    return replace(caller, id, *std::move(content));
}

tl::expected<void, Refusal> NetworkQuality::end(const std::string& caller, const std::string& id) {
    if (const auto before = read(caller, id); !before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    {
        const std::lock_guard lock(changing_);
        auto kept = subscriptions_.get(id);
        if (!kept.has_value()) {
            return tl::make_unexpected(gone());
        }
        (*kept)["over"] = true;
        subscriptions_.replace(id, *std::move(kept));
    }
    look_soon();
    return {};
}

void NetworkQuality::look_soon() {
    {
        const std::lock_guard lock(waking_);
        look_ = true;
    }
    wake_.notify_all();
}

bool NetworkQuality::settle(const std::string& id, json kept) {
    const bool over = is_over(kept);
    auto phones = kept.at("phones").get<Phones>();
    auto leaving = kept.at("leaving").get<std::set<std::string>>();
    std::set<std::string> wanted;
    if (!over) {
        const auto known = phones_of(kept.at("owner").get<std::string>(), kept.at("content"));
        if (known.has_value()) { // otherwise its group or its user is gone
            wanted = *known;
        }
    }
    for (auto it = phones.begin(); it != phones.end();) {
        const auto one = it++;
        if (!wanted.contains(one->first)) {
            leaving.insert(one->second);
            phones.erase(one);
        }
    }
    bool done = true;
    const auto quality = qualities_.find(kept.at("content").at("uniQosReq").get<std::string>());
    for (const auto& gpsi : wanted) {
        if (phones.contains(gpsi)) {
            continue;
        }
        const auto uri = quality == qualities_.end()
                             ? tl::expected<std::string, Refusal>(tl::make_unexpected(gone()))
                             : orders_.order(gpsi, quality->second);
        if (uri.has_value()) {
            phones[gpsi] = *uri;
        } else {
            done = false;
        }
    }
    std::erase_if(leaving, [&](const std::string& uri) { return orders_.cancel(uri); });
    if (over && leaving.empty()) {
        subscriptions_.remove(id);
        return true;
    }
    auto after = kept;
    after["phones"] = phones;
    after["leaving"] = leaving;
    if (after != kept) {
        subscriptions_.replace(id, std::move(after));
    }
    return done && leaving.empty();
}

void NetworkQuality::settle_all(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        {
            std::unique_lock lock(waking_);
            wake_.wait_for(lock, stop, settings_.again, [this] { return look_; });
            look_ = false;
        }
        for (const auto& [id, _] : subscriptions_.all()) {
            if (stop.stop_requested()) {
                return;
            }
            const std::lock_guard lock(changing_);
            const auto kept = subscriptions_.get(id);
            if (!kept.has_value()) {
                continue;
            }
            try {
                if (!settle(id, *kept)) {
                    spdlog::warn("seal: the quality of {} is not in order, it is tried again", id);
                }
            } catch (const std::exception& e) {
                spdlog::error("seal: the quality of {}: {}", id, e.what());
            }
        }
    }
}

} // namespace seal
