#include "applications.hpp"

#include "sbi_core/datetime.hpp"

#include "TS29392_MMTel_DCAppManagement.hpp"
#include "aka_crypto/eap_aka_prime.hpp"

namespace mmtel {

using nlohmann::json;
using Status = sbi_gen::Status_MMTel_DCAppManagement;

namespace {

json failed(const char* name, const std::string& id, const std::string& why) {
    return {{name, id}, {"status", Status::FAILED}, {"failureCause", why}};
}
bool over(const json& profile, Applications::Clock::time_point now) {
    const auto until = sbi_core::parse_rfc3339(profile.value("appVal", ""));
    return until && *until <= now;
}

} // namespace

Applications::Applications(nf_config::StateMap& state, Settings settings)
    : settings_(settings), all_(state, settings.most) {}

std::optional<json> Applications::of(const std::string& provider, const std::string& id) const {
    auto kept = all_.get(id);
    return kept && kept->at("provider") == provider ? std::move(kept) : std::nullopt;
}

std::optional<std::string> Applications::wrong(const json& profile) const {
    if (profile.contains("appVal") &&
        !sbi_core::parse_rfc3339(profile.at("appVal").get<std::string>())) {
        return "appVal is not a date and time";
    }
    if (profile.contains("appPkg")) {
        // The YAML has "binary", which JSON cannot carry: base64, as for Bytes of TS 29.571.
        const auto package =
            aka_crypto::eap::base64_decode(profile.at("appPkg").get<std::string>());
        if (!package || package->empty()) {
            return "appPkg is not base64";
        }
        if (package->size() > settings_.most_octets) {
            return "appPkg has more than " + std::to_string(settings_.most_octets) + " octets";
        }
    }
    return std::nullopt;
}

json Applications::configure(const std::string& provider, const json& wanted) {
    json out = json::array();
    for (const auto& one : wanted.at("dcAppConfigParamList")) {
        const auto index = one.at("appIndex").get<std::string>();
        if (const auto why = wrong(one)) {
            out.push_back(failed("appIndex", index, *why));
            continue;
        }
        auto profile = one;
        profile.erase("appIndex");
        const auto id = all_.add({{"provider", provider}, {"profile", profile}});
        out.push_back(id ? json{{"appIndex", index}, {"status", Status::SUCCESS}, {"appId", *id}}
                         : failed("appIndex", index, "there is no room for more applications"));
    }
    return {{"dcAppConfigRespList", out}};
}

json Applications::update(const std::string& provider, const json& wanted) {
    json out = json::array();
    for (const auto& one : wanted.at("dcAppUpdateParamList")) {
        const auto id = one.at("appId").get<std::string>();
        auto kept = of(provider, id);
        if (!kept) {
            out.push_back(failed("appId", id, "there is no such application"));
            continue;
        }
        if (const auto why = wrong(one)) {
            out.push_back(failed("appId", id, *why));
            continue;
        }
        for (const auto& [name, value] : one.items()) {
            if (name != "appId") {
                (*kept)["profile"][name] = value;
            }
        }
        out.push_back(all_.replace(id, *kept)
                          ? json{{"appId", id}, {"status", Status::SUCCESS}}
                          : failed("appId", id, "there is no such application"));
    }
    return {{"dcAppStatRespList", out}};
}

json Applications::remove(const std::string& provider, const json& wanted) {
    json out = json::array();
    for (const auto& id : wanted.at("appIdList").get<std::vector<std::string>>()) {
        out.push_back(of(provider, id) && all_.remove(id)
                          ? json{{"appId", id}, {"status", Status::SUCCESS}}
                          : failed("appId", id, "there is no such application"));
    }
    return {{"dcAppStatRespList", out}};
}

json Applications::retrieve(const std::string& provider, const json& wanted) const {
    json found = json::array();
    for (const auto& id : wanted.at("appIdList").get<std::vector<std::string>>()) {
        const auto kept = of(provider, id);
        if (!kept) {
            return {{"status", Status::FAILED}, {"failureCause", "there is no application " + id}};
        }
        auto profile = kept->at("profile");
        profile.erase("appPkg"); // the NOTE of table 6.1.6.2.11-1
        profile["appId"] = id;
        found.push_back(std::move(profile));
    }
    return {{"status", Status::SUCCESS}, {"dcAppInfoList", found}};
}

std::optional<std::string> Applications::unusable(const std::string& provider,
                                                  const std::string& id,
                                                  Clock::time_point now) const {
    const auto kept = of(provider, id);
    return !kept                            ? std::optional("there is no application " + id)
           : over(kept->at("profile"), now) ? std::optional("the application has ended (appVal)")
                                            : std::nullopt;
}

std::optional<Applications::Package> Applications::package(const std::string& id,
                                                           Clock::time_point now) const {
    const auto kept = all_.get(id);
    if (!kept || !kept->at("profile").contains("appPkg") || over(kept->at("profile"), now)) {
        return std::nullopt;
    }
    const auto octets =
        aka_crypto::eap::base64_decode(kept->at("profile").at("appPkg").get<std::string>());
    Package out{.type = "application/octet-stream",
                .body = octets ? std::string(octets->begin(), octets->end()) : std::string{}};
    // 3GPP does not say of what kind a package is: a page for the phone, or a ZIP.
    if (const auto first = out.body.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
        first != std::string::npos && out.body[first] == '<') {
        out.type = "text/html; charset=utf-8";
    } else if (out.body.starts_with("PK\x03\x04")) {
        out.type = "application/zip";
    }
    return out;
}

} // namespace mmtel
