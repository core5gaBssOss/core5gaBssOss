#include "capif_access.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <array>

namespace capif {

namespace {

constexpr std::string_view kDiscriminator = "3gpp#";

std::vector<std::string_view> split(std::string_view text, char by) {
    std::vector<std::string_view> out;
    while (true) {
        const auto at = text.find(by);
        out.push_back(text.substr(0, at));
        if (at == std::string_view::npos) {
            return out;
        }
        text.remove_prefix(at + 1);
    }
}

bool plain(std::string_view name) {
    return !name.empty() && name.find_first_of("#:,; ") == std::string_view::npos;
}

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

std::optional<Scope> parse_scope(std::string_view text) {
    if (!text.starts_with(kDiscriminator)) {
        return std::nullopt;
    }
    text.remove_prefix(kDiscriminator.size());
    Scope out;
    for (const auto section : split(text, ';')) {
        const auto colon = section.find(':');
        if (colon == std::string_view::npos || !plain(section.substr(0, colon))) {
            return std::nullopt;
        }
        auto& names = out[std::string(section.substr(0, colon))];
        for (const auto name : split(section.substr(colon + 1), ',')) {
            if (!plain(name)) {
                return std::nullopt;
            }
            names.emplace(name);
        }
    }
    return out;
}

std::string format_scope(const Scope& scope) {
    std::string out(kDiscriminator);
    bool first_aef = true;
    for (const auto& [aef, names] : scope) {
        if (names.empty()) {
            continue;
        }
        out += first_aef ? "" : ";";
        first_aef = false;
        out += aef;
        char sep = ':';
        for (const auto& name : names) {
            out += sep;
            out += name;
            sep = ',';
        }
    }
    return out;
}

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
    for (const auto& api : apis) {
        if (!api.apiId || !api.aefProfiles || (info.apiId && info.apiId != api.apiId)) {
            continue;
        }
        for (const auto& profile : *api.aefProfiles) {
            auto offered = profile.securityMethods;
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
        }
    }
    for (const auto& m : info.prefSecurityMethods) {
        if (common && common->contains(m.value) && supported.contains(m.value)) {
            out.method = m.value;
            break;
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
