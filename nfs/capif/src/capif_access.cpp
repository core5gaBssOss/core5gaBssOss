#include "capif_access.hpp"

#include "sbi_core/datetime.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>

namespace capif {

namespace {

std::set<std::string> values(const std::vector<sbi_gen::SecurityMethod>& methods) {
    std::set<std::string> out;
    for (const auto& m : methods) {
        out.insert(m.value);
    }
    return out;
}

bool listed(const std::optional<std::vector<std::string>>& wanted, const std::string& id) {
    return !wanted || std::ranges::find(*wanted, id) != wanted->end();
}

bool about_api_only(const std::string& e) {
    using E = sbi_gen::CAPIFEvent;
    return e == E::SERVICE_API_AVAILABLE || e == E::SERVICE_API_UNAVAILABLE ||
           e == E::SERVICE_API_UPDATE;
}

bool about_invoker(const std::string& e) {
    using E = sbi_gen::CAPIFEvent;
    return e == E::API_INVOKER_ONBOARDED || e == E::API_INVOKER_OFFBOARDED ||
           e == E::API_INVOKER_UPDATED || e == E::API_INVOKER_AUTHORIZATION_REVOKED;
}

bool of_own_apis(const std::string& e) {
    using E = sbi_gen::CAPIFEvent;
    return e == E::SERVICE_API_INVOCATION_SUCCESS || e == E::SERVICE_API_INVOCATION_FAILURE ||
           e == E::ACCESS_CONTROL_POLICY_UPDATE || e == E::ACCESS_CONTROL_POLICY_UNAVAILABLE;
}

} // namespace

bool same_interface(const sbi_gen::InterfaceDescription& a,
                    const sbi_gen::InterfaceDescription& b) {
    return a.ipv4Addr == b.ipv4Addr && a.ipv6Addr == b.ipv6Addr && a.fqdn == b.fqdn &&
           a.port == b.port && a.apiPrefix.value_or("") == b.apiPrefix.value_or("");
}

SecurityChoice choose(const sbi_gen::SecurityInformation& info,
                      const std::vector<sbi_gen::ServiceAPIDescription>& apis,
                      const std::set<std::string>& supported) {
    SecurityChoice out;
    out.aef_id = info.aefId.value_or("");
    std::optional<std::set<std::string>> common;
    std::optional<std::set<std::string>> grants;
    for (const auto& api : apis) {
        if (!api.apiId || !api.aefProfiles || (info.apiId && info.apiId != api.apiId)) {
            continue;
        }
        for (const auto& profile : *api.aefProfiles) {
            auto offered = profile.securityMethods;
            auto offered_grants = profile.grantTypes;
            if (info.interfaceDetails) {
                const auto& interfaces = profile.interfaceDescriptions;
                if (!interfaces) {
                    continue;
                }
                const auto it = std::ranges::find_if(*interfaces, [&](const auto& i) {
                    return same_interface(i, *info.interfaceDetails);
                });
                if (it == interfaces->end()) {
                    continue;
                }
                if (it->securityMethods) {
                    offered = it->securityMethods;
                }
                if (it->grantTypes) {
                    offered_grants = it->grantTypes;
                }
                out.aef_id = profile.aefId;
            } else if (profile.aefId != out.aef_id) {
                continue;
            }
            out.api_ids.insert(*api.apiId);
            const auto here =
                values(offered.value_or(std::vector<sbi_gen::SecurityMethod>{}));
            if (!common) {
                common = here;
            } else {
                std::erase_if(*common, [&](const auto& m) { return !here.contains(m); });
            }
            std::set<std::string> flows;
            for (const auto& g : offered_grants.value_or(std::vector<sbi_gen::OAuthGrantType>{})) {
                flows.insert(g.value);
            }
            if (!grants) {
                grants = std::move(flows);
            } else {
                std::erase_if(*grants, [&](const auto& g) { return !flows.contains(g); });
            }
        }
    }
    for (const auto& m : info.prefSecurityMethods) {
        if (common && common->contains(m.value) && supported.contains(m.value)) {
            out.method = m.value;
            break;
        }
    }
    out.grants = grants.value_or(std::set<std::string>{});
    return out;
}

std::string code_challenge(const std::string& verifier) {
    const bool good = verifier.size() >= 43 && verifier.size() <= 128 &&
                      std::ranges::all_of(verifier, [](char c) {
                          return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                 (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
                                 c == '~';
                      });
    if (!good) {
        return {};
    }
    std::array<unsigned char, 32> hash{};
    unsigned int n = 0;
    if (EVP_Digest(verifier.data(), verifier.size(), hash.data(), &n, EVP_sha256(), nullptr) != 1) {
        return {};
    }
    std::array<unsigned char, 48> text{};
    const int len = EVP_EncodeBlock(text.data(), hash.data(), static_cast<int>(hash.size()));
    std::string out(text.begin(), text.begin() + len);
    std::ranges::replace(out, '+', '-');
    std::ranges::replace(out, '/', '_');
    std::erase(out, '=');
    return out;
}

nlohmann::json claims_of(std::string part) {
    std::ranges::replace(part, '-', '+');
    std::ranges::replace(part, '_', '/');
    const auto padding = (4 - (part.size() % 4)) % 4;
    part.append(padding, '=');
    std::string out(part.size(), '\0');
    const int n = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(out.data()),
                                  reinterpret_cast<const unsigned char*>(part.data()),
                                  static_cast<int>(part.size()));
    if (n < static_cast<int>(padding)) {
        return nlohmann::json::object();
    }
    out.resize(static_cast<std::size_t>(n) - padding);
    auto claims = nlohmann::json::parse(out, nullptr, false);
    return claims.is_object() ? claims : nlohmann::json::object();
}

Scope common(const Scope& a, const Scope& b) {
    Scope out;
    for (const auto& [aef, apis] : a) {
        const auto there = b.find(aef);
        if (there == b.end()) {
            continue;
        }
        for (const auto& [api, levels] : apis) {
            const auto other = there->second.find(api);
            if (other == there->second.end()) {
                continue;
            }
            if (levels.empty() || other->second.empty() || levels == other->second) {
                out[aef][api] = levels.empty() ? other->second : levels;
            }
        }
    }
    return out;
}

std::optional<std::string> aef_root(const sbi_gen::ServiceAPIDescription& api,
                                    const std::string& aef_id) {
    for (const auto& p : api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
        if (p.aefId != aef_id) {
            continue;
        }
        if (p.interfaceDescriptions && !p.interfaceDescriptions->empty()) {
            const auto& i = p.interfaceDescriptions->front();
            std::string host = i.fqdn       ? *i.fqdn
                               : i.ipv4Addr ? *i.ipv4Addr
                               : i.ipv6Addr ? "[" + *i.ipv6Addr + "]"
                                            : std::string{};
            if (host.empty()) {
                return std::nullopt;
            }
            return "https://" + host + (i.port ? ":" + std::to_string(*i.port) : "") +
                   i.apiPrefix.value_or("");
        }
        if (p.domainName) {
            return "https://" + *p.domainName;
        }
    }
    return std::nullopt;
}

std::optional<std::string> check(const PolicyRule& rule) {
    const auto& p = rule.policy;
    if (p.allowedTotalInvocations.value_or(0) < 0 || p.allowedInvocationsPerSecond.value_or(0) < 0) {
        return "a number of invocations is negative";
    }
    for (const auto& r :
         p.allowedInvocationTimeRangeList.value_or(std::vector<sbi_gen::TimeRangeList>{})) {
        const auto from = r.startTime ? sbi_core::parse_rfc3339(*r.startTime) : std::nullopt;
        const auto to = r.stopTime ? sbi_core::parse_rfc3339(*r.stopTime) : std::nullopt;
        if (!from || !to || *from >= *to) {
            return "a time range needs a startTime before its stopTime (RFC 3339)";
        }
    }
    return std::nullopt;
}

std::optional<sbi_gen::ApiInvokerPolicy> policy_of(const std::vector<PolicyRule>& rules,
                                                   const std::string& api_name,
                                                   const std::string& invoker_id) {
    const std::array<std::pair<std::string, std::string>, 4> order{
        {{api_name, invoker_id}, {"*", invoker_id}, {api_name, "*"}, {"*", "*"}}};
    for (const auto& [api, invoker] : order) {
        for (const auto& r : rules) {
            if (r.api_name == api && r.api_invoker_id == invoker) {
                auto out = r.policy;
                out.apiInvokerId = invoker_id;
                return out;
            }
        }
    }
    return std::nullopt;
}

bool may_subscribe(const EventSubscriber& who, const std::string& event) {
    using E = sbi_gen::CAPIFEvent;
    if (about_api_only(event) || about_invoker(event)) {
        return true;
    }
    return !who.provider_domain.empty() &&
           (of_own_apis(event) || event == E::API_TOPOLOGY_HIDING_CREATED ||
            event == E::API_TOPOLOGY_HIDING_REVOKED);
}

bool wants(const EventSubscriber& who,
           const std::vector<sbi_gen::CAPIFEvent>& events,
           const std::vector<sbi_gen::CAPIFEventFilter>& filters,
           const Event& event) {
    if (!may_subscribe(who, event.type)) {
        return false;
    }
    if (who.provider_domain.empty() && about_invoker(event.type) && event.invoker_id != who.id) {
        return false;
    }
    if (of_own_apis(event.type) && event.provider_domain != who.provider_domain) {
        return false;
    }
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i].value != event.type) {
            continue;
        }
        if (i >= filters.size()) {
            return true;
        }
        // An attribute that this event does not have cannot narrow it (TS 29.222 5.4.2.2.2 lists
        // which one belongs to which event).
        const auto& f = filters[i];
        if ((event.api_id.empty() || listed(f.apiIds, event.api_id)) &&
            (event.invoker_id.empty() || listed(f.apiInvokerIds, event.invoker_id)) &&
            (event.aef_id.empty() || listed(f.aefIds, event.aef_id))) {
            return true;
        }
    }
    return false;
}

std::optional<sbi_gen::InvocationLog> matching(const sbi_gen::InvocationLog& log,
                                               const LogQuery& q) {
    if ((q.aef_id && *q.aef_id != log.aefId) ||
        (q.api_invoker_id && *q.api_invoker_id != log.apiInvokerId)) {
        return std::nullopt;
    }
    sbi_gen::InvocationLog out = log;
    out.supportedFeatures = std::nullopt;
    std::erase_if(out.logs, [&q](const sbi_gen::Log& l) {
        if (q.from || q.to) {
            const auto at =
                l.invocationTime ? sbi_core::parse_rfc3339(*l.invocationTime) : std::nullopt;
            if (!at || (q.from && *at < *q.from) || (q.to && *at > *q.to)) {
                return true;
            }
        }
        const auto differs = [](const std::optional<std::string>& want, const std::string& have) {
            return want && *want != have;
        };
        return differs(q.api_id, l.apiId) || differs(q.api_name, l.apiName) ||
               differs(q.api_version, l.apiVersion) || differs(q.protocol, l.protocol.value) ||
               differs(q.operation, l.operation ? l.operation->value : std::string{}) ||
               differs(q.result, l.result) || differs(q.resource_name, l.resourceName);
    });
    if (out.logs.empty()) {
        return std::nullopt;
    }
    return out;
}

} // namespace capif
