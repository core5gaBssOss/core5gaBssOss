#include "quality.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace seal {

using nlohmann::json;

namespace {

constexpr std::array kWho{"valUes", "valGroupId", "valTgtUe"};

Refusal bad(const std::string& why, const std::string& where) {
    return {.status = 400, .why = why, .where = where};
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

std::optional<Refusal> UserQuality::check(json& content) const {
    if (std::ranges::count_if(kWho, [&](const char* who) { return content.contains(who); }) != 1) {
        return bad("it is for users, for a group or for one user", "/valTgtUe");
    }
    if (content.contains("bdtId")) {
        return bad("it is not offered", "/bdtId");
    }
    if (!qualities_.contains(content.value("uniQosReq", std::string{}))) {
        return bad("the operator offers no quality with this name", "/uniQosReq");
    }
    const auto latest = Clock::now() + longest_;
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

Who UserQuality::who(const json& content) const {
    Who out{.group = content.value("valGroupId", std::string{})};
    if (content.contains("valTgtUe")) {
        out.users.push_back(content.at("valTgtUe"));
    }
    for (const auto& id : content.value("valUes", json::array())) {
        out.users.push_back({{"valUeId", id}});
    }
    return out;
}

Clock::time_point UserQuality::until(const json& content) const {
    return sbi_core::parse_rfc3339(content.at("duration").get<std::string>())
        .value_or(Clock::time_point::min());
}

bool UserQuality::same(const json& before, const json& after) const {
    return before.at("uniQosReq") == after.at("uniQosReq");
}

tl::expected<std::string, Refusal> UserQuality::order(const std::string& gpsi,
                                                      const json& content) {
    const auto quality = qualities_.find(content.at("uniQosReq").get<std::string>());
    if (quality == qualities_.end()) { // the operator took it away
        return tl::make_unexpected(
            Refusal{.status = 404, .why = "no such quality any more", .where = ""});
    }
    return orders_.order(gpsi, quality->second);
}

json UserQuality::patched(json content, const json& patch) {
    if (std::ranges::any_of(kWho, [&](const char* who) { return patch.contains(who); })) {
        for (const char* who : kWho) { // another kind takes the place of the present one
            content.erase(who);
        }
    }
    content.merge_patch(patch);
    return content;
}

} // namespace seal
