#include "ue_policy_roaming.hpp"

#include <spdlog/spdlog.h>

#include <vector>

namespace pcf::updp {
namespace {

using nlohmann::json;

constexpr const char* kPolicies = "/npcf-ue-policy-control/v1/policies";

// The path of an absolute or relative Location.
std::string path_of(const std::string& uri) {
    const auto scheme = uri.find("://");
    if (scheme == std::string::npos) {
        return uri;
    }
    const auto slash = uri.find('/', scheme + 3);
    return slash == std::string::npos ? std::string{} : uri.substr(slash);
}

} // namespace

const sbi_core::roaming::Partner* home_of(const sbi_core::roaming::Settings& networks,
                                          const std::string& supi) {
    const auto of = [&supi](const json& plmn) {
        return supi.starts_with("imsi-" + plmn.at("mcc").get<std::string>() +
                                plmn.at("mnc").get<std::string>());
    };
    for (const auto& plmn : networks.home_plmns) {
        if (of(plmn)) {
            return nullptr;
        }
    }
    for (const auto& partner : networks.partners) {
        if (of(partner.plmn_id)) {
            return &partner;
        }
    }
    return nullptr;
}

std::optional<VisitorPolicies::Visitor> VisitorPolicies::get(const std::string& id) const {
    const std::lock_guard lock(mutex_);
    const auto found = visitors_.find(id);
    return found == visitors_.end() ? std::nullopt : std::optional(found->second);
}

bool VisitorPolicies::knows(const std::string& id) const {
    return get(id).has_value();
}

void VisitorPolicies::queue(const std::string& id, std::function<void()> job) {
    if (!worker_.try_post(std::move(job))) {
        spdlog::warn("pcf: UE policy queue full; a message of association {} is lost", id);
    }
}

std::optional<json> VisitorPolicies::create(const std::string& id,
                                            const json& request,
                                            const sbi_core::roaming::Partner& home) {
    auto asked = request;
    // Of the AMF only (TS 29.525 4.2.2.1), and addresses inside this network.
    for (const char* key : {"guami",
                            "servingNfId",
                            "serviceName",
                            "hPcfId",
                            "hPcfUri",
                            "hPcfSetId",
                            "altNotifIpv4Addrs",
                            "altNotifIpv6Addrs",
                            "altNotifFqdns"}) {
        asked.erase(key);
    }
    asked["notificationUri"] = api_root_ + std::string(kNotifyRoot) + "/home/" + id;
    if (!asked.contains("servingPlmn")) {
        asked["servingPlmn"] = networks_.home_plmns.front();
    }
    const auto supi = request.at("supi").get<std::string>();
    {
        // The home PCF may send a policy before its answer arrives here.
        const std::lock_guard lock(mutex_);
        visitors_[id] = {.supi = supi,
                         .amf_uri = request.at("notificationUri").get<std::string>(),
                         .serving_amf = request.value("servingNfId", ""),
                         .home = &home,
                         .at_home = {},
                         .ptis = {}};
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = kPolicies;
    req.headers.emplace("content-type", "application/json");
    req.body = asked.dump();
    const auto answer = partners_(home, std::move(req));
    std::string location;
    json association;
    if (answer.has_value() && answer->status == 201) {
        if (const auto found = answer->headers.find("location"); found != answer->headers.end()) {
            location = path_of(found->second);
        }
        association = json::parse(answer->body, nullptr, false);
    }
    if (location.empty() || !association.is_object()) {
        spdlog::warn("pcf: no UE policy association at the home PCF of {}: {}",
                     supi,
                     answer.has_value() ? "status " + std::to_string(answer->status)
                                        : answer.error());
        const std::lock_guard lock(mutex_);
        visitors_.erase(id);
        return std::nullopt;
    }
    {
        const std::lock_guard lock(mutex_);
        visitors_[id].at_home = location;
    }
    // The UE's answers come from the AMF only after this subscription.
    queue(id, [this, id] { subscribe(deps_, store_, id); });
    if (association.contains("uePolicy")) {
        queue(id, [this, id, policy = association.at("uePolicy").get<std::string>()] {
            pass_on(id, policy);
        });
        association.erase("uePolicy");
    }
    return association;
}

std::optional<json> VisitorPolicies::report(const std::string& id, json request) {
    const auto visitor = get(id);
    if (!visitor.has_value() || visitor->at_home.empty()) {
        return std::nullopt;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = visitor->at_home + "/update";
    req.headers.emplace("content-type", "application/json");
    req.body = request.dump();
    const auto answer = partners_(*visitor->home, std::move(req));
    if (!answer.has_value() || answer->status != 200) {
        spdlog::warn("pcf: the home PCF of {} did not take an update: {}",
                     visitor->supi,
                     answer.has_value() ? "status " + std::to_string(answer->status)
                                        : answer.error());
        return std::nullopt;
    }
    auto update = json::parse(answer->body, nullptr, false);
    if (!update.is_object()) {
        return std::nullopt;
    }
    if (update.contains("uePolicy")) {
        queue(id, [this, id, policy = update.at("uePolicy").get<std::string>()] {
            pass_on(id, policy);
        });
        update.erase("uePolicy");
    }
    return update;
}

std::optional<json> VisitorPolicies::update(const std::string& id, json request) {
    if (request.contains("notificationUri")) { // the UE has another AMF
        const std::lock_guard lock(mutex_);
        if (const auto found = visitors_.find(id); found != visitors_.end()) {
            found->second.amf_uri = request.at("notificationUri").get<std::string>();
            found->second.serving_amf = request.value("servingNfId", "");
        }
    }
    for (const char* key : {"notificationUri",
                            "altNotifIpv4Addrs",
                            "altNotifIpv6Addrs",
                            "altNotifFqdns",
                            "guami",
                            "servingNfId"}) {
        request.erase(key);
    }
    return request.empty() ? std::nullopt : report(id, std::move(request));
}

void VisitorPolicies::remove(const std::string& id) {
    const auto visitor = get(id);
    if (!visitor.has_value()) {
        return;
    }
    {
        const std::lock_guard lock(mutex_);
        visitors_.erase(id);
    }
    queue(id, [this, visitor] {
        sbi_core::http2::ClientRequest req;
        req.method = "DELETE";
        req.url = visitor->at_home;
        const auto answer = partners_(*visitor->home, std::move(req));
        if (!answer.has_value() || (answer->status != 204 && answer->status != 404)) {
            spdlog::warn("pcf: the UE policy association of {} may stay at its home PCF",
                         visitor->supi);
        }
    });
}

bool VisitorPolicies::from_home(const std::string& id,
                                const std::string& network,
                                const json& body,
                                bool ends) {
    const auto visitor = get(id);
    if (!visitor.has_value() ||
        (!network.empty() && network != sbi_core::roaming::network_id(visitor->home->plmn_id))) {
        return false;
    }
    const auto own_uri = deps_.self_base_url + std::string(kPolicies) + "/" + id;
    if (ends) {
        {
            const std::lock_guard lock(mutex_);
            visitors_.erase(id);
        }
        queue(id, [this, uri = visitor->amf_uri, own_uri, cause = body.at("cause")] {
            tell_amf_(uri + "/terminate", {{"resourceUri", own_uri}, {"cause", cause}});
        });
        return true;
    }
    if (body.contains("uePolicy")) {
        queue(id,
              [this, id, policy = body.at("uePolicy").get<std::string>()] { pass_on(id, policy); });
    }
    json for_amf{{"resourceUri", own_uri}};
    for (const char* key : {"triggers", "pras"}) {
        if (body.contains(key)) {
            for_amf[key] = body.at(key);
        }
    }
    if (for_amf.size() > 1) {
        queue(id, [this, uri = visitor->amf_uri, for_amf] { tell_amf_(uri + "/update", for_amf); });
    }
    return true;
}

std::optional<std::uint8_t> VisitorPolicies::own_pti(const std::string& id, std::uint8_t home_pti) {
    const std::lock_guard lock(mutex_);
    const auto found = visitors_.find(id);
    if (found == visitors_.end()) {
        return std::nullopt;
    }
    auto& ptis = found->second.ptis;
    // One of the UE (below 0x80): the answer to its request carries it (TS 24.501 D.1.2).
    if (home_pti < 0x80) {
        ptis[home_pti] = home_pti;
        return home_pti;
    }
    // Sent again by the home PCF: the UE may still answer the first one.
    std::erase_if(ptis, [home_pti](const auto& pti) { return pti.second == home_pti; });
    for (std::uint8_t pti = 0x80; pti < 0xFF; ++pti) {
        if (ptis.emplace(pti, home_pti).second) {
            return pti;
        }
    }
    return std::nullopt;
}

void VisitorPolicies::pass_on(const std::string& id, const std::string& ue_policy) {
    auto message = base64_decode(ue_policy);
    const auto visitor = get(id);
    if (!visitor.has_value()) {
        return;
    }
    if (!message.has_value() || message->size() < 2 || message->size() > kMaxUePolicyOctets) {
        spdlog::warn("pcf: the home PCF of {} sent no usable UE policy message", visitor->supi);
        return;
    }
    if ((*message)[1] == kUePolicyProvisioningReject) { // the UE's own PTI, and no answer to it
        send_to_ue(deps_, visitor->supi, visitor->serving_amf, {}, *message);
        return;
    }
    const auto pti = own_pti(id, (*message)[0]);
    if (!pti.has_value()) {
        spdlog::warn("pcf: no free PTI for {}", visitor->supi);
        return;
    }
    (*message)[0] = *pti;
    if (send_to_ue(deps_, visitor->supi, visitor->serving_amf, id, *message) != N1Send::kOk) {
        not_delivered(id, "UE_NOT_REACHABLE");
        return;
    }
    spdlog::info(
        "pcf: UE policy of the home network sent for {} (PTI {:#04x})", visitor->supi, *pti);
}

void VisitorPolicies::from_ue(const std::string& id, const Bytes& message) {
    if (message.size() < 2) {
        return;
    }
    auto for_home = message;
    const bool request = message[1] == kUePolicyProvisioningRequest;
    if (!request) {
        const std::lock_guard lock(mutex_);
        const auto found = visitors_.find(id);
        const auto pti = found == visitors_.end() ? std::map<std::uint8_t, std::uint8_t>::iterator{}
                                                  : found->second.ptis.find(message[0]);
        if (found == visitors_.end() || pti == found->second.ptis.end()) {
            spdlog::warn("pcf: a UE policy answer of association {} matches no command", id);
            return;
        }
        for_home[0] = pti->second;
        found->second.ptis.erase(pti);
    }
    queue(id, [this, id, request, body = base64_encode(for_home)] {
        report(id,
               {{"triggers", json::array({"UE_POLICY"})},
                {request ? "uePolReq" : "uePolDelResult", body}});
    });
}

void VisitorPolicies::not_delivered(const std::string& id, const std::string& cause) {
    json ptis = json::array();
    {
        const std::lock_guard lock(mutex_);
        const auto found = visitors_.find(id);
        if (found == visitors_.end()) {
            return;
        }
        for (const auto& [ours, theirs] : found->second.ptis) {
            ptis.push_back(theirs);
        }
        found->second.ptis.clear();
    }
    if (ptis.empty()) {
        return;
    }
    queue(id, [this, id, cause, ptis] {
        report(id,
               {{"triggers", json::array({"UE_POLICY"})},
                {"uePolTransFailNotif", {{"cause", cause}, {"ptis", ptis}}}});
    });
}

} // namespace pcf::updp
