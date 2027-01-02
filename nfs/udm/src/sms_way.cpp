#include "sms_way.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <stdexcept>

namespace udm {

using nlohmann::json;

namespace {

bool digits(const std::string& text) {
    return !text.empty() && text.size() <= 15 &&
           std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

// RoutingInfo at `service`: the node's CreatedRoutingData. Nothing: it did not take it.
std::optional<json> give_route(const SmsNodes& nodes,
                               const std::string& url,
                               const std::string& supi,
                               const sms_routing::Send& send) {
    json data{{"supi", supi}};
    if (nodes.smsf_non_3gpp) {
        data["smsfNon3Gpp"] = *nodes.smsf_non_3gpp;
        data["smsfId"] = nodes.smsf_non_3gpp->at("smsfInstanceId");
    }
    if (nodes.smsf_3gpp) {
        data["smsf3Gpp"] = *nodes.smsf_3gpp;
        data["smsfId"] = nodes.smsf_3gpp->at("smsfInstanceId");
    }
    sbi_core::http2::ClientRequest req;
    req.method = "PUT";
    req.url = url;
    req.headers.emplace("content-type", "application/json");
    req.body = data.dump();
    const auto resp = send(req);
    if (!resp || (resp->status != 200 && resp->status != 201 && resp->status != 204)) {
        spdlog::warn("udm: {} does not take routing information for SMS: {}",
                     url.substr(0, url.find("/mt-sm-infos/")),
                     resp ? "HTTP " + std::to_string(resp->status) : resp.error());
        return std::nullopt;
    }
    auto here = json::parse(resp->body, nullptr, false);
    return here.is_object() ? here : json::object();
}

} // namespace

SmsRouterUse::SmsRouterUse(const json& setting) {
    const auto name = setting.at("router").get<std::string>();
    if (name == "EVERYBODY") {
        who = For::Everybody;
    } else if (name == "LISTED") {
        who = For::Listed;
    } else if (name != "NOBODY") {
        throw std::invalid_argument("router must be NOBODY, LISTED or EVERYBODY");
    }
    for (const auto& range : setting.at("private_numbers")) {
        auto first = range.at("first").get<std::string>();
        auto last = range.at("last").get<std::string>();
        if (!digits(first) || first.size() != last.size() || !digits(last) || last < first) {
            throw std::invalid_argument("private_numbers: " + first + " to " + last +
                                        " is not a range of numbers");
        }
        numbers.emplace_back(std::move(first), std::move(last));
    }
}

bool SmsRouterUse::wants(const std::string& gpsi) const {
    if (who != For::Listed) {
        return who == For::Everybody;
    }
    const auto number = gpsi.starts_with("msisdn-") ? gpsi.substr(7) : std::string{};
    return std::ranges::any_of(numbers, [&number](const auto& range) {
        return number.size() == range.first.size() && range.first <= number &&
               number <= range.second;
    });
}

tl::expected<json, SmsWayError> sms_way(const SmsRouterUse& use,
                                        const SmsNodes& nodes,
                                        const std::string& asked_for,
                                        const std::string& supi,
                                        const sms_routing::Send& send,
                                        sms_routing::Finder& finder) {
    const bool smsf = nodes.smsf_3gpp || nodes.smsf_non_3gpp;
    if (!smsf && !nodes.ip_sm_gw) {
        return tl::unexpected(SmsWayError::Absent);
    }
    const auto info = "/mt-sm-infos/" + sbi_core::uri::encode_path_segment(asked_for);
    const bool by_number = asked_for.starts_with("msisdn-") || asked_for.starts_with("extid-");

    // The IP-SM-GW has the phone in the IMS. One that the NRF does not know any more is gone, with
    // what it knew.
    bool gateway_gone = false;
    if (by_number && nodes.ip_sm_gw && nodes.ip_sm_gw->value("ipSmGwSbiSupInd", false) &&
        nodes.ip_sm_gw->contains("nfInstanceId")) {
        const auto root =
            finder.root("IP_SM_GW", "nipsmgw-smservice", nodes.ip_sm_gw->at("nfInstanceId"));
        if (root) {
            if (smsf && !give_route(nodes, *root + "/nipsmgw-smservice/v1" + info, supi, send)) {
                return tl::unexpected(SmsWayError::NodeFailed);
            }
            return json{{"ipSmGw", {{"ipSmGwRegistration", *nodes.ip_sm_gw}}}};
        }
        gateway_gone = true;
        if (!smsf) {
            return tl::unexpected(SmsWayError::Absent);
        }
    }

    if (by_number && smsf && use.wants(asked_for)) {
        const auto root = finder.root("SMS_ROUTER", "nrouter-smservice");
        const auto here =
            root ? give_route(nodes, *root + "/nrouter-smservice/v1" + info, supi, send)
                 : std::nullopt;
        if (!here) {
            return tl::unexpected(SmsWayError::NodeFailed);
        }
        json router = json::object();
        for (const auto& [theirs, ours] : {std::pair{"routerNfInstanceId", "nfInstanceId"},
                                           std::pair{"routerIpv4", "routerIpv4"},
                                           std::pair{"routerIpv6", "routerIpv6"},
                                           std::pair{"routerFqdn", "routerFqdn"}}) {
            if (here->contains(theirs)) {
                router[ours] = here->at(theirs);
            }
        }
        return json{{"smsRouter", router}};
    }

    json out{{"supi", supi}};
    if (nodes.smsf_3gpp) {
        out["smsf3Gpp"] = *nodes.smsf_3gpp;
    }
    if (nodes.smsf_non_3gpp) {
        out["smsfNon3Gpp"] = *nodes.smsf_non_3gpp;
    }
    if (nodes.ip_sm_gw && !gateway_gone) {
        out["ipSmGw"] = {{"ipSmGwRegistration", *nodes.ip_sm_gw}};
    }
    return out;
}

} // namespace udm
