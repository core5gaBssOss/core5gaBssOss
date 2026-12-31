#include "sbi_core/nf_profile.hpp"

#include <array>
#include <cstdlib>
#include <mutex>
#include <regex>
#include <stdexcept>
#include <utility>

#include "nf_config/nf_config.hpp"

namespace sbi_core::nrf {

using nlohmann::json;

namespace {

enum class Kind : std::uint8_t { Text, Texts, Patterns, Plmns, Snssais };

struct Attribute {
    const char* managed;    // TS 28.541 ManagedNFProfile
    const char* registered; // TS 29.510 NFProfile
    Kind kind;
};

// Those that something here acts on: the NRF, in discovery and before it issues a token.
constexpr std::array<Attribute, 7> kAttributes{{
    {"nfInstanceName", "nfInstanceName", Kind::Text},
    {"allowedNfTypes", "allowedNfTypes", Kind::Texts},
    {"allowedNfDomains", "allowedNfDomains", Kind::Patterns},
    {"allowedPLMNs", "allowedPlmns", Kind::Plmns},
    {"allowedNSSAIs", "allowedNssais", Kind::Snssais},
    {"nfSetIdList", "nfSetIdList", Kind::Texts},
    {"servingScope", "servingScope", Kind::Texts},
}};

bool matches(const json& object, const char* key, const char* pattern) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() &&
           std::regex_match(it->get<std::string>(), std::regex(pattern));
}

bool good_entry(const json& entry, Kind kind) {
    switch (kind) {
        case Kind::Text:
        case Kind::Texts:
            return entry.is_string() && !entry.get_ref<const std::string&>().empty();
        case Kind::Patterns:
            if (!entry.is_string() || entry.get_ref<const std::string&>().empty()) {
                return false;
            }
            try {
                static_cast<void>(std::regex(entry.get<std::string>(), std::regex::ECMAScript));
                return true;
            } catch (const std::regex_error&) {
                return false;
            }
        case Kind::Plmns:
            return entry.is_object() && matches(entry, "mcc", "[0-9]{3}") &&
                   matches(entry, "mnc", "[0-9]{2,3}");
        case Kind::Snssais:
            return entry.is_object() && entry.contains("sst") &&
                   entry.at("sst").is_number_integer() && entry.at("sst") >= 0 &&
                   entry.at("sst") <= 255 &&
                   (!entry.contains("sd") || matches(entry, "sd", "[A-Fa-f0-9]{6}"));
    }
    return false;
}

json understood(const json& managed) {
    if (managed.is_null()) {
        return json::object();
    }
    if (!managed.is_object()) {
        throw std::runtime_error("managedNFProfile: no object");
    }
    json out = json::object();
    for (const auto& [name, value] : managed.items()) {
        const auto* const found = std::ranges::find_if(
            kAttributes, [&](const Attribute& a) { return name == a.managed; });
        if (found == kAttributes.end()) {
            throw std::runtime_error("managedNFProfile: " + name + " is not supported");
        }
        const bool list = found->kind != Kind::Text;
        if (list ? !value.is_array() : !value.is_string()) {
            throw std::runtime_error("managedNFProfile: " + name + " has the wrong type");
        }
        if (list ? value.empty() : value.get_ref<const std::string&>().empty()) {
            continue;
        }
        if (list ? !std::ranges::all_of(
                       value, [&](const json& entry) { return good_entry(entry, found->kind); })
                 : !good_entry(value, found->kind)) {
            throw std::runtime_error("managedNFProfile: " + name + " has a value that is none");
        }
        out[found->registered] = value;
    }
    return out;
}

std::string checked(const std::string& fqdn) {
    // TS29571_CommonData.yaml, Fqdn
    static const std::regex pattern(
        R"(^([0-9A-Za-z]([-0-9A-Za-z]{0,61}[0-9A-Za-z])?\.)+[A-Za-z]{2,63}\.?$)");
    if (!fqdn.empty() &&
        (fqdn.size() < 4 || fqdn.size() > 253 || !std::regex_match(fqdn, pattern))) {
        throw std::runtime_error("advertised_fqdn: " + fqdn + " is no FQDN (TS 29.571)");
    }
    return fqdn;
}

struct State {
    std::mutex mutex;
    json set = json::object(); // as NFProfile names them
    std::string fqdn;

    // nf_config::load() hands the settings over in the environment, as it does the others of this
    // library. A list of who may use this NF that is not understood must not be left out silently.
    State() {
        try {
            if (const char* const env = std::getenv("SBI_NF_PROFILE")) {
                set = understood(json::parse(env));
            }
            if (const char* const env = std::getenv("SBI_ADVERTISED_FQDN")) {
                fqdn = checked(env);
            }
        } catch (const std::exception& e) {
            nf_config::fatal(e.what());
        }
    }
};

State& state() {
    static State* const only = new State; // outlives every thread
    return *only;
}

} // namespace

void use_profile_settings(const json& managed) {
    auto set = understood(managed);
    const std::scoped_lock lock(state().mutex);
    state().set = std::move(set);
}

void use_fqdn(const std::string& fqdn) {
    auto name = checked(fqdn);
    const std::scoped_lock lock(state().mutex);
    state().fqdn = std::move(name);
}

std::string own_fqdn() {
    const std::scoped_lock lock(state().mutex);
    return state().fqdn;
}

json registered_profile(json profile) {
    const std::scoped_lock lock(state().mutex);
    if (!state().fqdn.empty()) {
        profile["fqdn"] = state().fqdn;
    }
    profile.update(state().set);
    return profile;
}

} // namespace sbi_core::nrf
