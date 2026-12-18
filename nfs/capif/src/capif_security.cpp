#include "capif_security.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <jwt-cpp/jwt.h>
#include <jwt-cpp/traits/nlohmann-json/traits.h>
#include <sstream>
#include <stdexcept>

#include "capif_logic.hpp"

namespace capif {

namespace {

// The methods an AEF profile supports on an interface: the interface's own when it lists them,
// else the profile's (table 8.2.4.2.3-1).
std::vector<sbi_gen::SecurityMethod> methods_at(const sbi_gen::AefProfile& p,
                                                const sbi_gen::InterfaceDescription* iface) {
    if (iface != nullptr && iface->securityMethods) {
        return *iface->securityMethods;
    }
    return p.securityMethods.value_or(std::vector<sbi_gen::SecurityMethod>{});
}

// `acc` narrowed to the methods also in `more` (the first call sets it).
void narrow(std::optional<std::vector<sbi_gen::SecurityMethod>>& acc,
            const std::vector<sbi_gen::SecurityMethod>& more) {
    if (!acc) {
        acc = more;
        return;
    }
    std::erase_if(*acc,
                  [&more](const auto& m) { return std::ranges::find(more, m) == more.end(); });
}

// Whether `name` may stand as an AEF ID or API name in a scope: non-empty, without spaces or the
// delimiters "#", ":", ",", ";" (table 8.5.4.2.6-1).
bool scope_token(std::string_view name) {
    return !name.empty() && name.find_first_of(" #:,;") == std::string_view::npos;
}

std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> out;
    std::size_t from = 0;
    while (true) {
        const auto at = s.find(sep, from);
        out.push_back(
            s.substr(from, at == std::string_view::npos ? std::string_view::npos : at - from));
        if (at == std::string_view::npos) {
            return out;
        }
        from = at + 1;
    }
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("capif: cannot open the token signing key " + path);
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

std::optional<sbi_gen::SecurityMethod>
select_method(const std::vector<sbi_gen::SecurityMethod>& preferred,
              const std::vector<sbi_gen::SecurityMethod>& aef_supports,
              const std::set<std::string>& ccf_supports) {
    for (const auto& m : preferred) {
        if (ccf_supports.contains(m.value) &&
            std::ranges::find(aef_supports, m) != aef_supports.end()) {
            return m;
        }
    }
    return std::nullopt;
}

bool same_interface(const sbi_gen::InterfaceDescription& a,
                    const sbi_gen::InterfaceDescription& b) {
    return a.ipv4Addr == b.ipv4Addr && a.ipv6Addr == b.ipv6Addr && a.fqdn == b.fqdn &&
           a.port == b.port && a.apiPrefix == b.apiPrefix;
}

std::variant<InvalidIe, SettledSecurity>
settle_security(sbi_gen::ServiceSecurity request,
                const std::vector<sbi_gen::ServiceAPIDescription>& allowed,
                const std::set<std::string>& ccf_supports) {
    const auto features = negotiate_features(request.supportedFeatures, kSecurityFeatures);
    const bool per_api = has_feature(features, kFeatureSecurityInfoPerApi);
    if (request.securityInfo.empty()) {
        return InvalidIe{"/securityInfo", "at least one entry"};
    }
    if (!absolute_https_uri(request.notificationDestination)) {
        return InvalidIe{"/notificationDestination",
                         "not an absolute https URI (CAPIF notifications are sent over TLS)"};
    }
    SettledSecurity out;
    for (std::size_t i = 0; i < request.securityInfo.size(); ++i) {
        auto& e = request.securityInfo[i];
        const std::string at = "/securityInfo/" + std::to_string(i);
        if (e.aefId.has_value() == e.interfaceDetails.has_value()) {
            return InvalidIe{at,
                             "exactly one of aefId and interfaceDetails (TS 29.222 table "
                             "8.5.4.2.3-1 NOTE)"};
        }
        if (e.prefSecurityMethods.empty()) {
            return InvalidIe{at + "/prefSecurityMethods", "at least one method"};
        }
        if (!per_api) {
            e.apiId = std::nullopt;
        }
        e.grantType = std::nullopt; // RNAA
        e.selSecurityMethod = std::nullopt;
        e.authenticationInfo = std::nullopt;
        e.authorizationInfo = std::nullopt;

        std::optional<std::string> aef = e.aefId;
        std::optional<std::vector<sbi_gen::SecurityMethod>> common;
        for (const auto& api : allowed) {
            if (e.apiId && api.apiId != e.apiId) {
                continue;
            }
            for (const auto& p : api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
                if (e.aefId) {
                    if (p.aefId == *e.aefId) {
                        narrow(common, methods_at(p, nullptr));
                    }
                    continue;
                }
                for (const auto& iface : p.interfaceDescriptions.value_or(
                         std::vector<sbi_gen::InterfaceDescription>{})) {
                    if (same_interface(iface, *e.interfaceDetails)) {
                        if (aef && *aef != p.aefId) {
                            return InvalidIe{at + "/interfaceDetails",
                                             "the interface is published for more than one AEF",
                                             true};
                        }
                        aef = p.aefId;
                        narrow(common, methods_at(p, &iface));
                    }
                }
            }
        }
        if (common) {
            e.selSecurityMethod = select_method(e.prefSecurityMethods, *common, ccf_supports);
        }
        out.aefs.push_back(aef);
    }
    request.requestTestNotification = std::nullopt; // Notification_test_event not supported
    request.websockNotifConfig = std::nullopt;      // Notification_websocket not supported
    request.supportedFeatures = features;
    out.body = std::move(request);
    return out;
}

ScopeMap granted(const SettledSecurity& ctx,
                 const std::vector<sbi_gen::ServiceAPIDescription>& allowed,
                 const std::vector<Revocation>& revoked,
                 bool only_oauth) {
    ScopeMap out;
    for (std::size_t i = 0; i < ctx.body.securityInfo.size() && i < ctx.aefs.size(); ++i) {
        const auto& e = ctx.body.securityInfo[i];
        const auto& aef = ctx.aefs[i];
        if (!aef || !e.selSecurityMethod) {
            continue;
        }
        if (only_oauth && e.selSecurityMethod->value != sbi_gen::SecurityMethod::OAUTH) {
            continue;
        }
        for (const auto& api : allowed) {
            if (!api.apiId || (e.apiId && api.apiId != e.apiId)) {
                continue;
            }
            if (std::ranges::find(revoked, Revocation{*aef, *api.apiId}) != revoked.end()) {
                continue;
            }
            const auto profiles = api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{});
            if (std::ranges::any_of(profiles, [&aef](const auto& p) { return p.aefId == *aef; }) &&
                scope_token(*aef) && scope_token(api.apiName)) {
                out[*aef].insert(api.apiName);
            }
        }
    }
    return out;
}

std::string format_scope(const ScopeMap& scope) {
    std::string out;
    for (const auto& [aef, names] : scope) {
        if (names.empty()) {
            continue;
        }
        out += out.empty() ? "3gpp#" : ";";
        out += aef + ":";
        bool first = true;
        for (const auto& n : names) {
            out += (first ? "" : ",") + n;
            first = false;
        }
    }
    return out;
}

std::optional<ScopeMap> parse_scope(const std::string& scope) {
    constexpr std::string_view kDisc = "3gpp#";
    if (!scope.starts_with(kDisc)) {
        return std::nullopt;
    }
    ScopeMap out;
    for (const auto section : split(std::string_view(scope).substr(kDisc.size()), ';')) {
        const auto colon = section.find(':');
        if (colon == std::string_view::npos) {
            return std::nullopt;
        }
        const auto aef = section.substr(0, colon);
        if (!scope_token(aef)) {
            return std::nullopt;
        }
        for (const auto name : split(section.substr(colon + 1), ',')) {
            if (!scope_token(name)) {
                return std::nullopt;
            }
            out[std::string(aef)].insert(std::string(name));
        }
    }
    return out;
}

bool scope_within(const ScopeMap& requested, const ScopeMap& granted_scope) {
    for (const auto& [aef, names] : requested) {
        const auto it = granted_scope.find(aef);
        if (it == granted_scope.end()) {
            return false;
        }
        for (const auto& n : names) {
            if (!it->second.contains(n)) {
                return false;
            }
        }
    }
    return true;
}

std::optional<std::map<std::string, std::string>> parse_form(std::string_view body) {
    const auto decode = [](std::string_view in) -> std::optional<std::string> {
        std::string out;
        for (std::size_t i = 0; i < in.size(); ++i) {
            if (in[i] == '+') {
                out += ' ';
            } else if (in[i] == '%') {
                if (i + 2 >= in.size() || !std::isxdigit(static_cast<unsigned char>(in[i + 1])) ||
                    !std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
                    return std::nullopt;
                }
                out += static_cast<char>(std::stoi(std::string(in.substr(i + 1, 2)), nullptr, 16));
                i += 2;
            } else {
                out += in[i];
            }
        }
        return out;
    };
    std::map<std::string, std::string> out;
    if (body.empty()) {
        return out;
    }
    for (const auto pair : split(body, '&')) {
        if (pair.empty()) {
            continue;
        }
        const auto eq = pair.find('=');
        const auto name = decode(pair.substr(0, eq));
        const auto value =
            decode(eq == std::string_view::npos ? std::string_view{} : pair.substr(eq + 1));
        if (!name || !value || !out.emplace(*name, *value).second) {
            return std::nullopt;
        }
    }
    return out;
}

TokenSigner::TokenSigner(const std::string& private_key_pem_path)
    : private_key_pem_(read_file(private_key_pem_path)) {}

std::string TokenSigner::sign(const std::string& api_invoker_id,
                              const std::string& scope,
                              std::chrono::system_clock::time_point exp) const {
    using Traits = ::jwt::traits::nlohmann_json;
    return ::jwt::create<Traits>()
        .set_issuer(api_invoker_id)
        .set_payload_claim("client_id", ::jwt::basic_claim<Traits>(api_invoker_id))
        .set_payload_claim("scope", ::jwt::basic_claim<Traits>(scope))
        .set_expires_at(exp)
        .sign(::jwt::algorithm::es256("", private_key_pem_, "", ""));
}

} // namespace capif
