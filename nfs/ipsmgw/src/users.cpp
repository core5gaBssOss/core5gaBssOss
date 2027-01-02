#include "users.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace ipsmgw {

using nlohmann::json;
using sbi_core::http2::ClientRequest;

namespace {

// "tel:+97150..." -> "msisdn-97150...". Empty for another identity.
std::string gpsi_of(const std::string& impu) {
    if (!impu.starts_with("tel:+")) {
        return {};
    }
    const auto digits = impu.substr(5);
    return !digits.empty() &&
                   std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })
               ? "msisdn-" + digits
               : std::string{};
}

} // namespace

json Users::ask_hss(const std::string& impu, const std::string& what) {
    ClientRequest req;
    req.method = "GET";
    req.url = settings_.hss_base + "/nhss-ims-sdm/v1/" +
              sbi_core::uri::encode_path_segment("impu-" + impu) + "/identities/" + what;
    const auto resp = send_(req);
    if (!resp || resp->status != 200) {
        spdlog::warn("ipsmgw: the HSS does not tell the {} of a user: {}",
                     what,
                     resp ? "HTTP " + std::to_string(resp->status) : resp.error());
        return {};
    }
    return json::parse(resp->body, nullptr, false);
}

bool Users::tell_udm(const std::string& supi, bool here) {
    ClientRequest req;
    req.method = here ? "PUT" : "DELETE";
    req.url = settings_.udm_base + "/nudm-uecm/v1/" + sbi_core::uri::encode_path_segment(supi) +
              "/registrations/ip-sm-gw";
    if (here) {
        req.headers.emplace("content-type", "application/json");
        req.body = json{
            {"ipsmgwIpv4", settings_.ipv4},
            {"nfInstanceId", settings_.instance_id},
            {"ipSmGwSbiSupInd",
             true}}.dump();
    }
    const auto resp = send_(req);
    if (resp && (resp->status < 300 || (!here && resp->status == 404))) {
        return true;
    }
    spdlog::warn("ipsmgw: the UDM did not take the {} of a user: {}",
                 here ? "registration" : "deregistration",
                 resp ? "HTTP " + std::to_string(resp->status) : resp.error());
    return false;
}

bool Users::registered(const std::string& impu, const resip::Uri& scscf) {
    const std::scoped_lock one(order_);
    User user{.supi = {}, .impu = impu, .impus = {impu}, .scscf = scscf};
    std::vector<std::string> names{impu};
    try {
        for (const auto& id :
             ask_hss(impu, "private-identities").value("privateIdentities", json::array())) {
            if (id.at("privateIdentityType") == "IMSI") {
                user.supi = "imsi-" + id.at("privateIdentity").get<std::string>();
                break;
            }
        }
        if (user.supi.empty()) {
            return false;
        }
        const auto all = ask_hss(impu, "ims-associated-identities");
        for (const auto& id : all.at("publicIdentities").at("publicIdentities")) {
            user.impus.push_back(id.at("imsPublicId").get<std::string>());
            names.push_back(user.impus.back());
        }
    } catch (const json::exception& e) {
        spdlog::warn("ipsmgw: the HSS's answer for a user is not understood: {}", e.what());
        return false;
    }
    for (const auto& name : user.impus) {
        if (auto gpsi = gpsi_of(name); !gpsi.empty()) {
            names.push_back(std::move(gpsi));
        }
    }
    const auto supi = user.supi;
    {
        const std::scoped_lock lock(mutex_);
        if (!by_supi_.contains(supi) && by_supi_.size() >= settings_.most) {
            spdlog::warn("ipsmgw: {} users are here, no more fit", by_supi_.size());
            return false;
        }
        std::erase_if(supi_of_, [&supi](const auto& one) { return one.second == supi; });
        for (const auto& name : names) {
            supi_of_.insert_or_assign(name, supi);
        }
        by_supi_.insert_or_assign(supi, std::move(user));
    }
    return tell_udm(supi, true);
}

bool Users::left(const std::string& impu) {
    const std::scoped_lock one(order_);
    std::string supi;
    {
        const std::scoped_lock lock(mutex_);
        const auto it = supi_of_.find(impu);
        if (it == supi_of_.end()) {
            return true;
        }
        supi = it->second;
        by_supi_.erase(supi);
        std::erase_if(supi_of_, [&supi](const auto& name) { return name.second == supi; });
    }
    return tell_udm(supi, false);
}

std::optional<User> Users::find(const std::string& gpsi, const std::string& supi) const {
    const std::scoped_lock lock(mutex_);
    auto it = by_supi_.find(supi);
    if (it == by_supi_.end()) {
        const auto name = supi_of_.find(gpsi);
        it = name == supi_of_.end() ? by_supi_.end() : by_supi_.find(name->second);
    }
    return it == by_supi_.end() ? std::nullopt : std::optional(it->second);
}

std::size_t Users::size() const {
    const std::scoped_lock lock(mutex_);
    return by_supi_.size();
}

} // namespace ipsmgw
