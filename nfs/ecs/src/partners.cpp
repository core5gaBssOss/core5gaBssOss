#include "partners.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace ecs {

using nlohmann::json;

namespace {

constexpr auto kPatience = std::chrono::seconds(2); // a phone waits for all of them
constexpr const char* kPartnerApi = "/eecs-esp/v1";

json list_in(const json& object, const char* name) {
    const auto it = object.find(name);
    return it != object.end() && it->is_array() ? *it : json::array();
}

} // namespace

tl::expected<std::vector<Partner>, std::string> parse_partners(const json& setting) {
    std::vector<Partner> out;
    if (!setting.is_array()) {
        return tl::make_unexpected("no list");
    }
    std::set<std::string> callers;
    try {
        for (const auto& one : setting) {
            Partner partner{
                .name = one.at("name").get<std::string>(),
                .base_url = one.at("ecs_base_url").get<std::string>(),
                .nrf_base = one.value("nrf_base_url", ""),
                .caller = one.value("caller", ""),
                .federation_id = one.value("federation_id", ""),
                .provider = one.value("provider", ""),
                .shares = one.value("shares", std::set<std::string>{}),
                .networks = one.value("networks", std::vector<json>{}),
                .offers = one.value("offers", std::map<std::string, std::vector<std::string>>{}),
                .snssai = one.value("snssai", json()),
                .dnn = one.value("dnn", "")};
            if (!partner.base_url.starts_with("https://")) {
                return tl::make_unexpected(partner.name + ": ecs_base_url is no https address");
            }
            if (!partner.caller.empty() && !callers.insert(partner.caller).second) {
                return tl::make_unexpected(partner.name + ": another partner has this caller");
            }
            for (const auto& network : partner.networks) {
                network.at("mcc").get<std::string>();
                network.at("mnc").get<std::string>();
            }
            if (partner.snssai.is_null() != partner.dnn.empty()) {
                return tl::make_unexpected(partner.name + ": snssai and dnn go together");
            }
            if (std::ranges::any_of(partner.offers,
                                    [](const auto& offer) { return offer.second.empty(); })) {
                return tl::make_unexpected(partner.name + ": a provider without applications");
            }
            out.push_back(std::move(partner));
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

const Partner* partner_of(const std::vector<Partner>& partners, const std::string& caller) {
    const auto it = std::ranges::find_if(partners, [&](const Partner& partner) {
        return !caller.empty() && partner.caller == caller;
    });
    return it == partners.end() ? nullptr : &*it;
}

std::vector<Server> shared_with(const Partner& partner, std::vector<Server> servers) {
    if (!partner.shares.empty()) {
        std::erase_if(servers, [&](const Server& server) {
            return !partner.shares.contains(server.profile.value("provId", ""));
        });
    }
    return servers;
}

bool may_serve(const Partner& partner, const Wanted& wanted) {
    if (!partner.networks.empty() && !wanted.place.plmns.empty() &&
        std::ranges::none_of(partner.networks, [&](const json& network) {
            return std::ranges::find(wanted.place.plmns, network) != wanted.place.plmns.end();
        })) {
        return false;
    }
    if (partner.offers.empty()) {
        return true;
    }
    std::set<std::string> servers;
    for (const auto& client : wanted.ac_profiles) {
        for (const auto& server : list_in(client, "eass")) {
            servers.insert(server.value("easId", ""));
        }
    }
    return std::ranges::any_of(partner.offers, [&](const auto& offer) {
        const auto& [provider, applications] = offer;
        const bool of_provider = wanted.providers.empty() ||
                                 std::ranges::any_of(wanted.providers, [&](const auto& name) {
                                     return name == provider;
                                 });
        return of_provider &&
               (servers.empty() || std::ranges::any_of(applications, [&](const auto& name) {
                    return servers.contains(name);
                }));
    });
}

json ecs_profile(const Partner& partner) {
    json out{{"endPt", {{"uri", partner.base_url}}}};
    if (!partner.provider.empty()) {
        out["ecspId"] = partner.provider;
    }
    json providers = json::array();
    for (const auto& [provider, applications] : partner.offers) {
        providers.push_back({{"ecspId", provider}, {"easIds", applications}});
    }
    for (const auto& network : partner.networks) {
        json one{{"plmnId", network}};
        if (!providers.empty()) {
            one["suppEcsps"] = providers;
        }
        if (!partner.snssai.is_null()) {
            one["pduConf"] = {{"snssai", partner.snssai}, {"dnn", partner.dnn}};
        }
        out["suppPlmns"].push_back(std::move(one));
    }
    return out;
}

std::optional<std::string> partner_not_supported(const json& request) {
    if (request.contains("acProfs") && request.contains("appInfos")) {
        return "acProfs together with appInfos";
    }
    auto clients = list_in(request, "acProfs");
    for (const auto& application : list_in(request, "appInfos")) {
        if (application.contains("appGrpProf")) {
            return "appInfos/appGrpProf";
        }
        clients.push_back(application.at("acProf"));
    }
    if (std::ranges::any_of(clients,
                            [](const json& one) { return one.contains("easBundleInfos"); })) {
        return "easBundleInfos";
    }
    return std::nullopt;
}

Wanted wanted_by_partner(const json& request) {
    // The members have the names of an ECSServProvReq, but for the applications.
    auto same = request;
    if (request.contains("appInfos")) {
        same["appInfo"] = request.at("appInfos");
    }
    auto out = wanted_of(same);
    add_user_location(out.place,
                      request.value("/locInfo/userLocation"_json_pointer, json::object()));
    return out;
}

bool in_federation(const Partner& partner, const json& request) {
    const auto named = list_in(request, "fedInfo");
    return named.empty() || std::ranges::any_of(named, [&](const json& one) {
               return one.at("federationId") == partner.federation_id;
           });
}

Partners::Partners(std::vector<Partner> partners,
                   const std::string& nrf_base,
                   const std::string& instance_id,
                   const sbi_core::http2::TlsConfig& tls)
    : partners_(std::move(partners)), client_(tls) {
    client_.set_timeouts(kPatience, kPatience);
    for (const auto& partner : partners_) {
        tokens_.push_back(std::make_unique<sbi_core::OAuth2Client>(
            client_,
            (partner.nrf_base.empty() ? nrf_base : partner.nrf_base) + "/oauth2/token",
            instance_id,
            "eecs-esp",
            "AF"));
    }
}

json Partners::ask(const Wanted& wanted) {
    json out = json::array();
    json request = json::object();
    if (!wanted.ac_profiles.empty()) {
        request["acProfs"] = wanted.ac_profiles;
    }
    for (const auto& network : wanted.place.plmns) {
        request["connInfo"].push_back({{"plmnId", network}});
    }
    if (!wanted.user_location.empty()) {
        request["locInfo"]["userLocation"] = wanted.user_location;
    }
    for (std::size_t i = 0; i < partners_.size(); ++i) {
        const auto& partner = partners_[i];
        if (!may_serve(partner, wanted)) {
            continue;
        }
        const auto token = tokens_[i]->get_bearer_token();
        if (!token.has_value()) {
            spdlog::warn("ecs: no token for the partner {}: {}", partner.name, token.error());
            continue;
        }
        if (!partner.federation_id.empty()) {
            request["fedInfo"] = json::array({{{"federationId", partner.federation_id}}});
        } else {
            request.erase("fedInfo");
        }
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = partner.base_url + kPartnerApi + "/request";
        req.headers.emplace("authorization", "Bearer " + *token);
        req.headers.emplace("content-type", "application/json");
        req.body = request.dump();
        const auto resp = client_.send(req);
        if (resp.has_value() && resp->status == 404) {
            continue; // it has none
        }
        const auto answer = resp.has_value()
                                ? json::parse(resp->body, nullptr, /*allow_exceptions=*/false)
                                : json();
        if (!resp.has_value() || resp->status != 200 || !answer.is_object()) {
            spdlog::warn("ecs: the partner {} does not answer: {}",
                         partner.name,
                         resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
            continue;
        }
        for (const auto& network : list_in(answer, "ednConfigInfo")) {
            out.push_back(network);
        }
    }
    return out;
}

} // namespace ecs
