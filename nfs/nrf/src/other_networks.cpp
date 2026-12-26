#include "other_networks.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>
#include <utility>

#include "form.hpp"

namespace nrf {
namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

constexpr const char* kDiscovery = "/nnrf-disc/v1/nf-instances";
constexpr const char* kToken = "/oauth2/token";
constexpr const char* kSubscriptions = "/nnrf-nfm/v1/subscriptions";
constexpr const char* kSubscription = "/nnrf-nfm/v1/subscriptions/{subscriptionID}";
constexpr const char* kTargetApiRoot = "3gpp-Sbi-Target-apiRoot";
constexpr std::chrono::milliseconds kTimeout{5000};

std::string lower(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string header(const Request& request, const std::string& name) {
    const auto wanted = lower(name);
    for (const auto& [key, value] : request.headers) {
        if (lower(key) == wanted) {
            return value;
        }
    }
    return {};
}

bool digits(const std::string& text) {
    return std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

json checked_plmn(const json& plmn_id) {
    const auto back = plmn_of_network_id(network_id(plmn_id));
    if (!back.has_value()) {
        throw std::invalid_argument("nrf: '" + plmn_id.dump() + "' is not a PLMN");
    }
    return *back;
}

template <typename Pairs> std::string encoded(const Pairs& pairs) {
    std::string out;
    for (const auto& [name, value] : pairs) {
        out += (out.empty() ? "" : "&") + name + "=" + sbi_core::uri::encode_query_value(value);
    }
    return out;
}

// The scheme, host and port of a URI, and the rest.
std::pair<std::string, std::string> split(const std::string& uri) {
    const auto host = uri.find("://");
    const auto path = uri.find('/', host == std::string::npos ? 0 : host + 3);
    return {uri.substr(0, path), path == std::string::npos ? "" : uri.substr(path)};
}

Response refused(const std::string& detail) {
    return problem_response(403, "Forbidden", detail, std::nullopt);
}

Response token_error(const std::string& error, const std::string& description) {
    auto out =
        Response::json(400, json{{"error", error}, {"error_description", description}}.dump());
    out.headers.emplace("cache-control", "no-store");
    out.headers.emplace("pragma", "no-cache");
    return out;
}

Response passed_on(const sbi_core::http2::ClientResponse& answer) {
    Response out;
    out.status = static_cast<int>(answer.status);
    out.body = answer.body;
    for (const auto* name : {"content-type", "cache-control", "pragma"}) {
        if (const auto it = answer.headers.find(name); it != answer.headers.end()) {
            out.headers.emplace(name, it->second);
        }
    }
    return out;
}

void without_addresses(json& service) {
    const auto fqdn = service.find("interPlmnFqdn");
    if (fqdn != service.end()) {
        service["fqdn"] = *fqdn;
        service.erase("interPlmnFqdn");
    } else {
        service.erase("fqdn"); // for this network only; the profile's applies
    }
    if (const auto points = service.find("ipEndPoints"); points != service.end()) {
        for (auto& point : *points) {
            point.erase("ipv4Address");
            point.erase("ipv6Address");
        }
    }
}

} // namespace

std::string network_id(const json& plmn_id) {
    return plmn_id.is_object()
               ? plmn_id.value("mcc", std::string{}) + "-" + plmn_id.value("mnc", std::string{})
               : std::string{};
}

std::optional<json> plmn_of_network_id(const std::string& header) {
    const auto text = header.substr(0, header.find_first_of("; "));
    // An SNPN has a third part, the NID: no partner here is one.
    if ((text.size() != 6 && text.size() != 7) || text[3] != '-' || !digits(text.substr(0, 3)) ||
        !digits(text.substr(4))) {
        return std::nullopt;
    }
    return std::make_optional<json>({{"mcc", text.substr(0, 3)}, {"mnc", text.substr(4)}});
}

bool NetworkSettings::is_home(const json& plmn_id) const {
    return std::ranges::any_of(
        home_plmns, [&](const json& own) { return network_id(own) == network_id(plmn_id); });
}

const OtherNetwork* NetworkSettings::partner(const json& plmn_id) const {
    const auto found = std::ranges::find_if(partners, [&](const OtherNetwork& one) {
        return network_id(one.plmn_id) == network_id(plmn_id);
    });
    return found == partners.end() ? nullptr : &*found;
}

NetworkSettings parse_networks(const json& config) {
    NetworkSettings out;
    for (const auto& plmn : config.at("home_plmns")) {
        out.home_plmns.push_back(checked_plmn(plmn));
    }
    if (out.home_plmns.empty()) {
        throw std::invalid_argument("nrf: home_plmns is empty");
    }
    out.sepp_base_url = config.value("sepp_base_url", std::string{});
    for (const auto& name : config.value("sepp_certificate_names", json::array({"sepp"}))) {
        out.sepp_certificate_names.push_back(lower(name.get<std::string>()));
    }
    for (const auto& one : config.value("partner_networks", json::array())) {
        OtherNetwork network{.plmn_id = checked_plmn(one.at("plmn")),
                             .nrf_api_root = one.at("nrf_api_root").get<std::string>()};
        if (out.is_home(network.plmn_id) || out.partner(network.plmn_id) != nullptr) {
            throw std::invalid_argument("nrf: partner_networks has " + network_id(network.plmn_id) +
                                        " twice, or it is a home network");
        }
        if (!network.nrf_api_root.starts_with("https://")) {
            throw std::invalid_argument("nrf: the nrf_api_root of " + network_id(network.plmn_id) +
                                        " is no https URI");
        }
        out.partners.push_back(std::move(network));
    }
    return out;
}

std::optional<json> profile_for_other_network(json profile) {
    const bool reachable = profile.contains("interPlmnFqdn");
    for (const auto* key : {"nfServices", "nfServiceList"}) {
        const auto services = profile.find(key);
        if (services == profile.end() || !services->is_structured()) {
            continue;
        }
        // An FQDN of the profile holds for every service without one of its own.
        json kept = services->is_array() ? json::array() : json::object();
        for (const auto& [name, service] : services->items()) {
            if (!reachable && !service.contains("interPlmnFqdn")) {
                continue;
            }
            auto shown = service;
            without_addresses(shown);
            if (kept.is_array()) {
                kept.push_back(std::move(shown));
            } else {
                kept[name] = std::move(shown);
            }
        }
        if (kept.empty()) {
            profile.erase(services);
        } else {
            *services = std::move(kept);
        }
    }
    if (!reachable && !profile.contains("nfServices") && !profile.contains("nfServiceList")) {
        return std::nullopt;
    }
    if (reachable) {
        profile["fqdn"] = profile["interPlmnFqdn"];
        profile.erase("interPlmnFqdn");
    } else {
        profile.erase("fqdn");
    }
    profile.erase("ipv4Addresses");
    profile.erase("ipv6Addresses");
    return std::make_optional<json>(std::move(profile));
}

OtherNetworks::OtherNetworks(NetworkSettings settings,
                             std::string instance_id,
                             Send send,
                             Local local)
    : settings_(std::move(settings)), instance_id_(std::move(instance_id)), send_(std::move(send)),
      local_(std::move(local)) {}

bool OtherNetworks::from_sepp(const Request& request) const {
    const auto known = [this](const std::string& name) {
        return std::ranges::find(settings_.sepp_certificate_names, lower(name)) !=
               settings_.sepp_certificate_names.end();
    };
    return known(request.peer_cert_cn) || std::ranges::any_of(request.peer_cert_dns_names, known);
}

Response OtherNetworks::handle(const Request& request,
                               const std::string& route,
                               const sbi_core::http2::Handler& handler) {
    if (const auto from = header(request, sbi_core::headers::kOriginatingNetworkId);
        !from.empty() && from_sepp(request)) {
        const auto plmn_id = plmn_of_network_id(from);
        if (route == "/bootstrapping") {
            return handler(request);
        }
        if (!plmn_id.has_value() || settings_.partner(*plmn_id) == nullptr) {
            return refused("network " + from + " is no partner of this one");
        }
        return from_other_network(request, *plmn_id, route, handler);
    }
    if (route == kDiscovery && request.method == "GET") {
        return discover(request, handler);
    }
    if (route == kToken) {
        const auto fields = parse_form_urlencoded(request.body);
        const Form form(fields.begin(), fields.end());
        const auto target = form.find("targetPlmn");
        if (target != form.end() &&
            !settings_.is_home(json::parse(target->second, nullptr, false))) {
            return get_token(request, form);
        }
    }
    if (route == kSubscriptions && request.method == "POST") {
        auto data = json::parse(request.body, nullptr, false);
        if (data.is_object() && data.contains("plmnId") && !settings_.is_home(data["plmnId"])) {
            return subscribe(request, std::move(data));
        }
    }
    if (route == kSubscription) {
        // TS 29.510 5.2.2.5.3: <MCC><MNC>-<the ID in the other network>.
        const auto& id = request.path_params.at("subscriptionID");
        const auto dash = id.find('-');
        const auto network = std::ranges::find_if(settings_.partners, [&](const auto& one) {
            const auto text = network_id(one.plmn_id);
            return id.substr(0, dash) == text.substr(0, 3) + text.substr(4);
        });
        if (dash != std::string::npos && network != settings_.partners.end()) {
            const auto answer = ask(*network,
                                    request.method,
                                    std::string(kSubscriptions) + "/" +
                                        sbi_core::uri::encode_path_segment(id.substr(dash + 1)),
                                    request.body,
                                    header(request, "content-type"));
            return answer.has_value() ? passed_on(*answer) : answer.error();
        }
    }
    return handler(request);
}

Response OtherNetworks::from_other_network(const Request& request,
                                           const json& plmn_id,
                                           const std::string& route,
                                           const sbi_core::http2::Handler& handler) {
    if (route == kToken) {
        const auto fields = parse_form_urlencoded(request.body);
        return local_.foreign_token(Form(fields.begin(), fields.end()), plmn_id);
    }
    auto changed = request;
    if (route == kDiscovery && request.method == "GET") {
        std::map<std::string, std::string> query(request.query_params.begin(),
                                                 request.query_params.end());
        query.erase("target-plmn-list");
        query.erase("hnrf-uri");
        query.erase("requester-plmn-list");
        query.emplace("requester-plmn-list", json::array({plmn_id}).dump());
        changed.path = std::string(kDiscovery) + "?" + encoded(query);
        changed.query_params = {query.begin(), query.end()};
        auto answer = handler(changed);
        if (answer.status == 200) {
            auto result = json::parse(answer.body);
            json shown = json::array();
            for (auto& profile : result.at("nfInstances")) {
                if (auto one = profile_for_other_network(std::move(profile))) {
                    shown.push_back(std::move(*one));
                }
            }
            result["nfInstances"] = std::move(shown);
            // The stored search has the profiles as this network sees them.
            result.erase("searchId");
            answer.body = result.dump();
        }
        return answer;
    }
    if (route == kSubscriptions && request.method == "POST") {
        auto data = json::parse(request.body, nullptr, false);
        if (data.is_object()) {
            data["reqPlmnList"] = json::array({plmn_id});
            changed.body = data.dump();
        }
        return handler(changed);
    }
    if (route == kSubscription) {
        const auto data = local_.subscription(request.path_params.at("subscriptionID"));
        const auto whose = data.has_value() ? owner(*data) : std::nullopt;
        if (!whose.has_value() || network_id(*whose) != network_id(plmn_id)) {
            return problem_response(
                404, "Not Found", "No such subscription", "SUBSCRIPTION_NOT_FOUND");
        }
        return handler(request);
    }
    return refused("not for other networks (TS 29.510 5.2.1)");
}

std::optional<json> OtherNetworks::owner(const json& subscription) const {
    const auto list = subscription.value("reqPlmnList", json::array());
    for (const auto& plmn_id : list) {
        if (settings_.is_home(plmn_id)) {
            return std::nullopt;
        }
    }
    for (const auto& plmn_id : list) {
        if (settings_.partner(plmn_id) != nullptr) {
            return std::make_optional<json>(plmn_id);
        }
    }
    return std::nullopt;
}

void OtherNetworks::through_sepp(sbi_core::http2::ClientRequest& request) const {
    request.timeout = kTimeout;
    request.headers.emplace(sbi_core::headers::kOriginatingNetworkId,
                            network_id(settings_.home_plmns.front()));
    if (settings_.sepp_base_url.empty()) {
        return;
    }
    const auto [api_root, path] = split(request.url);
    request.headers.emplace(kTargetApiRoot, api_root);
    request.url = settings_.sepp_base_url + path;
}

tl::expected<std::string, Response> OtherNetworks::token_for(const OtherNetwork& network) {
    const auto id = network_id(network.plmn_id);
    const auto now = std::chrono::steady_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (const auto known = tokens_.find(id);
            known != tokens_.end() && known->second.until > now) {
            return known->second.value;
        }
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = network.nrf_api_root + kToken;
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body = encoded(Form{{"grant_type", "client_credentials"},
                            {"nfInstanceId", instance_id_},
                            {"nfType", "NRF"},
                            {"targetNfType", "NRF"},
                            {"scope", "nnrf-disc nnrf-nfm"},
                            {"requesterPlmn", settings_.home_plmns.front().dump()},
                            {"targetPlmn", network.plmn_id.dump()}});
    through_sepp(req);
    const auto answer = send_(req);
    const auto body = answer.has_value() ? json::parse(answer->body, nullptr, false) : json();
    if (!answer.has_value() || answer->status != 200 || !body.is_object() ||
        !body.contains("access_token")) {
        const auto why = answer.has_value() ? std::to_string(answer->status) + " " + answer->body
                                            : answer.error();
        spdlog::warn("nrf: no token from the NRF of network {}: {}", id, why);
        return tl::make_unexpected(problem_response(504,
                                                    "Gateway Timeout",
                                                    "the NRF of network " + id + " gives no token",
                                                    "TARGET_NF_NOT_REACHABLE"));
    }
    const std::chrono::seconds lifetime(body.value("expires_in", 60));
    auto token = body.at("access_token").get<std::string>();
    const std::lock_guard lock(mutex_);
    tokens_[id] = {token, now + lifetime * 9 / 10};
    return token;
}

tl::expected<sbi_core::http2::ClientResponse, Response>
OtherNetworks::ask(const OtherNetwork& network,
                   const std::string& method,
                   const std::string& path,
                   const std::string& body,
                   const std::string& type) {
    const auto id = network_id(network.plmn_id);
    for (const bool again : {true, false}) {
        const auto token = token_for(network);
        if (!token.has_value()) {
            return tl::make_unexpected(token.error());
        }
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = network.nrf_api_root + path;
        req.headers.emplace("authorization", "Bearer " + *token);
        if (!body.empty()) {
            req.headers.emplace("content-type", type);
            req.body = body;
        }
        through_sepp(req);
        auto answer = send_(req);
        if (!answer.has_value()) {
            spdlog::warn("nrf: the NRF of network {} gives no answer: {}", id, answer.error());
            break;
        }
        if (answer->status == 401 && again) {
            // Its key or its NRF changed since the token was given.
            const std::lock_guard lock(mutex_);
            tokens_.erase(id);
            continue;
        }
        return *answer;
    }
    return tl::make_unexpected(problem_response(504,
                                                "Gateway Timeout",
                                                "the NRF of network " + id + " gives no answer",
                                                "TARGET_NF_NOT_REACHABLE"));
}

Response OtherNetworks::discover(const Request& request, const sbi_core::http2::Handler& handler) {
    const auto wanted = request.query_params.find("target-plmn-list");
    if (wanted == request.query_params.end()) {
        return handler(request);
    }
    const auto plmns = json::parse(wanted->second, nullptr, false);
    if (!plmns.is_array() || plmns.empty()) {
        return problem_response(
            400,
            "Invalid query parameter",
            "target-plmn-list must be a JSON array",
            "OPTIONAL_QUERY_PARAM_INCORRECT",
            {sbi_core::invalid_query_param("target-plmn-list", "not a JSON array")});
    }
    const auto here = std::ranges::count_if(
        plmns, [this](const json& plmn_id) { return settings_.is_home(plmn_id); });
    std::optional<Response> first;
    json found = json::array();
    if (here > 0) {
        first = handler(request);
        if (here == std::ssize(plmns) || first->status != 200) {
            return *first;
        }
        found = json::parse(first->body).at("nfInstances");
    }
    std::map<std::string, std::string> query(request.query_params.begin(),
                                             request.query_params.end());
    query.erase("target-plmn-list"); // "not required" for the other NRF: it is the target
    query.erase("hnrf-uri");         // only the address in the settings is used
    query["requester-plmn-list"] = json::array({settings_.home_plmns.front()}).dump();
    json result{{"validityPeriod", 60}};
    std::set<std::string> asked;
    bool answered = here > 0;
    for (const auto& plmn_id : plmns) {
        if (settings_.is_home(plmn_id) || !asked.insert(network_id(plmn_id)).second) {
            continue;
        }
        const auto* network = settings_.partner(plmn_id);
        if (network == nullptr) {
            first = problem_response(
                404, "Not Found", "no agreement with network " + network_id(plmn_id), std::nullopt);
            continue;
        }
        const auto answer = ask(*network, "GET", std::string(kDiscovery) + "?" + encoded(query));
        if (!answer.has_value()) {
            first = answer.error();
            continue;
        }
        if (answer->status != 200) {
            first = passed_on(*answer);
            continue;
        }
        const auto there = json::parse(answer->body, nullptr, false);
        if (!there.is_object() || !there.contains("nfInstances")) {
            continue;
        }
        answered = true;
        for (const auto& profile : there.at("nfInstances")) {
            found.push_back(profile);
        }
        result["validityPeriod"] =
            std::min(result["validityPeriod"].get<int>(), there.value("validityPeriod", 60));
    }
    if (!answered && first.has_value()) {
        return *first;
    }
    result["searchId"] = local_.keep_search(found);
    result["nfInstances"] = std::move(found);
    return Response::json(200, result.dump());
}

Response OtherNetworks::get_token(const Request& request, const Form& form) {
    const auto target = json::parse(form.at("targetPlmn"), nullptr, false);
    const auto* network = settings_.partner(target);
    if (network == nullptr) {
        return token_error("invalid_request", "no agreement with network " + form.at("targetPlmn"));
    }
    // TS 33.501 13.4.1.2.2 step 2: the other network relies on this check.
    if (const auto wrong = local_.wrong_requester(form, request)) {
        return token_error("invalid_client", *wrong);
    }
    if (const auto own = form.find("requesterPlmn");
        own != form.end() && !settings_.is_home(json::parse(own->second, nullptr, false))) {
        return token_error("invalid_request", "requesterPlmn is not this network");
    }
    auto passed = form;
    passed.erase("hnrfAccessTokenUri");
    passed["requesterPlmn"] = settings_.home_plmns.front().dump();
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = network->nrf_api_root + kToken;
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body = encoded(passed);
    through_sepp(req);
    const auto answer = send_(req);
    if (!answer.has_value()) {
        return problem_response(504,
                                "Gateway Timeout",
                                "the NRF of network " + network_id(target) + " gives no answer",
                                "TARGET_NF_NOT_REACHABLE");
    }
    return passed_on(*answer);
}

Response OtherNetworks::subscribe(const Request& request, json data) {
    const auto plmn_id = data["plmnId"];
    const auto* network = settings_.partner(plmn_id);
    if (network == nullptr) {
        return problem_response(
            404, "Not Found", "no agreement with network " + network_id(plmn_id), std::nullopt);
    }
    data.erase("hnrfUri");
    data["reqPlmnList"] = json::array({settings_.home_plmns.front()});
    const auto answer = ask(*network, "POST", kSubscriptions, data.dump(), "application/json");
    if (!answer.has_value()) {
        return answer.error();
    }
    auto created = json::parse(answer->body, nullptr, false);
    if (answer->status != 201 || !created.is_object() || !created.contains("subscriptionId")) {
        return passed_on(*answer);
    }
    const auto id = network->plmn_id.at("mcc").get<std::string>() +
                    network->plmn_id.at("mnc").get<std::string>() + "-" +
                    created.at("subscriptionId").get<std::string>();
    created["subscriptionId"] = id;
    auto out = Response::json(201, created.dump());
    out.headers.emplace("location", "https://" + request.authority + kSubscriptions + "/" + id);
    return out;
}

} // namespace nrf
