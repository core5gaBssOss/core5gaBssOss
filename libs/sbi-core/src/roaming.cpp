#include "sbi_core/roaming.hpp"

#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uri.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <utility>

namespace sbi_core::roaming {
namespace {

using nlohmann::json;

constexpr const char* kTargetApiRoot = "3gpp-Sbi-Target-apiRoot";
constexpr std::chrono::milliseconds kTimeout{5000};
const std::string kNoToken = "no token for network ";

std::string lower(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool digits(const std::string& text) {
    return std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

json checked_plmn(const json& plmn_id) {
    const auto back = plmn_of_network_id(network_id(plmn_id));
    if (!back.has_value()) {
        throw std::invalid_argument("'" + plmn_id.dump() + "' is not a PLMN");
    }
    return *back;
}

// The scheme, host and port of a URI, and the rest.
std::pair<std::string, std::string> split(const std::string& uri) {
    const auto host = uri.find("://");
    const auto path = uri.find('/', host == std::string::npos ? 0 : host + 3);
    return {uri.substr(0, path), path == std::string::npos ? "" : uri.substr(path)};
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

bool Settings::is_home(const json& plmn_id) const {
    return std::ranges::any_of(
        home_plmns, [&](const json& own) { return network_id(own) == network_id(plmn_id); });
}

const Partner* Settings::partner(const json& plmn_id) const {
    const auto found = std::ranges::find_if(partners, [&](const Partner& one) {
        return network_id(one.plmn_id) == network_id(plmn_id);
    });
    return found == partners.end() ? nullptr : &*found;
}

Settings parse_settings(const json& config, const std::string& api_root, bool root_needed) {
    Settings out;
    for (const auto& plmn : config.at("home_plmns")) {
        out.home_plmns.push_back(checked_plmn(plmn));
    }
    if (out.home_plmns.empty()) {
        throw std::invalid_argument("home_plmns is empty");
    }
    out.sepp_base_url = config.value("sepp_base_url", std::string{});
    for (const auto& name : config.value("sepp_certificate_names", json::array({"sepp"}))) {
        out.sepp_certificate_names.push_back(lower(name.get<std::string>()));
    }
    for (const auto& one : config.value("partner_networks", json::array())) {
        Partner network{.plmn_id = checked_plmn(one.at("plmn")),
                        .api_root = root_needed || one.contains(api_root)
                                        ? one.at(api_root).get<std::string>()
                                        : std::string{}};
        if (out.is_home(network.plmn_id) || out.partner(network.plmn_id) != nullptr) {
            throw std::invalid_argument("partner_networks has " + network_id(network.plmn_id) +
                                        " twice, or it is a home network");
        }
        if ((root_needed || !network.api_root.empty()) &&
            !network.api_root.starts_with("https://")) {
            throw std::invalid_argument("the " + api_root + " of " + network_id(network.plmn_id) +
                                        " is no https URI");
        }
        out.partners.push_back(std::move(network));
    }
    return out;
}

std::string Settings::sent_by_network(const http2::Request& request) const {
    const auto known = [this](const std::string& name) {
        return std::ranges::find(sepp_certificate_names, lower(name)) !=
               sepp_certificate_names.end();
    };
    const auto wanted = lower(headers::kOriginatingNetworkId);
    const auto named = std::ranges::find_if(
        request.headers, [&](const auto& one) { return lower(one.first) == wanted; });
    if (named == request.headers.end() ||
        !(known(request.peer_cert_cn) || std::ranges::any_of(request.peer_cert_dns_names, known))) {
        return {};
    }
    return named->second;
}

void Settings::through_sepp(http2::ClientRequest& request) const {
    if (!request.timeout.has_value()) {
        request.timeout = kTimeout;
    }
    request.headers.emplace(headers::kOriginatingNetworkId, network_id(home_plmns.front()));
    if (sepp_base_url.empty()) {
        return;
    }
    const auto [api_root, path] = split(request.url);
    request.headers.emplace(kTargetApiRoot, api_root);
    request.url = sepp_base_url + path;
}

tl::expected<std::string, std::string> PartnerClient::token_for(const Partner& partner) {
    const auto id = network_id(partner.plmn_id);
    const auto now = std::chrono::steady_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (const auto known = tokens_.find(id);
            known != tokens_.end() && known->second.until > now) {
            return known->second.value;
        }
    }
    http2::ClientRequest req;
    req.method = "POST";
    req.url = service_.token_endpoint;
    req.timeout = 2 * kTimeout; // this network's NRF asks the other one
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    for (const auto& [name, value] :
         std::map<std::string, std::string>{{"grant_type", "client_credentials"},
                                            {"nfInstanceId", service_.nf_instance_id},
                                            {"nfType", service_.nf_type},
                                            {"targetNfType", service_.target_nf_type},
                                            {"scope", service_.scope},
                                            {"requesterPlmn", settings_.home_plmns.front().dump()},
                                            {"targetPlmn", partner.plmn_id.dump()}}) {
        req.body += (req.body.empty() ? "" : "&") + name + "=" + uri::encode_query_value(value);
    }
    const auto answer = send_(req);
    if (!answer.has_value()) {
        return tl::make_unexpected(kNoToken + id + ": " + answer.error());
    }
    const auto body = json::parse(answer->body, nullptr, false);
    if (answer->status != 200 || !body.is_object() || !body.contains("access_token")) {
        return tl::make_unexpected(kNoToken + id + ": " + std::to_string(answer->status) + " " +
                                   answer->body);
    }
    const std::chrono::seconds lifetime(body.value("expires_in", 60));
    auto token = body.at("access_token").get<std::string>();
    const std::lock_guard lock(mutex_);
    tokens_[id] = {token, now + lifetime * 9 / 10};
    return token;
}

tl::expected<http2::ClientResponse, std::string> PartnerClient::send(const Partner& partner,
                                                                     http2::ClientRequest request) {
    request.url = partner.api_root + request.url;
    settings_.through_sepp(request);
    for (const bool again : {true, false}) {
        const auto token = token_for(partner);
        if (!token.has_value()) {
            return tl::make_unexpected(token.error());
        }
        request.headers.erase("authorization");
        request.headers.emplace("authorization", "Bearer " + *token);
        auto answer = send_(request);
        if (answer.has_value() && answer->status == 401 && again) {
            // Its key or its NRF changed since the token was given.
            const std::lock_guard lock(mutex_);
            tokens_.erase(network_id(partner.plmn_id));
            continue;
        }
        return answer;
    }
    std::unreachable();
}

bool PartnerClient::never_sent(const std::string& error) {
    return error.starts_with(kNoToken) || http2::Client::never_sent(error);
}

} // namespace sbi_core::roaming
