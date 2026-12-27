#include "edge_discovery.hpp"

#include <algorithm>
#include <charconv>
#include <set>
#include <stdexcept>

#include "ue_ip_pool.hpp"

namespace smf::edge {

using nlohmann::json;

namespace {

[[noreturn]] void wrong(const std::string& what) {
    throw std::invalid_argument("edge_discovery: " + what);
}

std::string text_of(const Ipv4& a) {
    return std::to_string(a[0]) + "." + std::to_string(a[1]) + "." + std::to_string(a[2]) + "." +
           std::to_string(a[3]);
}

struct Parsed {
    Ipv4 address{};
    int length = 32;
};

Parsed cidr(const std::string& text) {
    const auto slash = text.find('/');
    const auto address = UeIpPool::parse(text.substr(0, slash));
    Parsed out;
    if (slash != std::string::npos) {
        const auto* end = text.data() + text.size();
        const auto got = std::from_chars(text.data() + slash + 1, end, out.length);
        if (got.ec != std::errc{} || got.ptr != end || out.length < 0 || out.length > 32) {
            wrong("'" + text + "' is not an IPv4 network");
        }
    }
    if (!address.has_value()) {
        wrong("'" + text + "' is not an IPv4 network");
    }
    out.address = *address;
    return out;
}

Prefix prefix_of(const std::string& text) {
    const auto [address, length] = cidr(text);
    Prefix out{.first = address, .last = address, .text = text};
    for (int bit = length; bit < 32; ++bit) {
        const auto mask = static_cast<std::uint8_t>(0x80 >> (bit % 8));
        auto& first = out.first[static_cast<std::size_t>(bit / 8)];
        auto& last = out.last[static_cast<std::size_t>(bit / 8)];
        first = static_cast<std::uint8_t>(first & ~mask);
        last = static_cast<std::uint8_t>(last | mask);
    }
    return out;
}

Site site_from(const json& j) {
    Site out;
    out.dnai = j.value("dnai", std::string{});
    if (out.dnai.empty()) {
        wrong("a site needs dnai");
    }
    out.domains = j.value("domains", std::vector<std::string>{});
    for (const auto& text : j.value("servers", std::vector<std::string>{})) {
        out.servers.push_back(prefix_of(text));
    }
    if (out.domains.empty() || out.servers.empty()) {
        wrong("site " + out.dnai + " needs domains and servers");
    }
    for (auto& domain : out.domains) {
        while (domain.starts_with('.')) {
            domain.erase(0, 1);
        }
        if (domain.empty()) {
            wrong("site " + out.dnai + " has an empty domain");
        }
    }
    out.dns_servers = j.value("dns_servers", std::vector<std::string>{});
    for (const auto& text : out.dns_servers) {
        if (!UeIpPool::parse(text).has_value()) {
            wrong("dns_servers: '" + text + "' is not an IPv4 address");
        }
    }
    if (const auto subnet = j.value("client_subnet", std::string{}); !subnet.empty()) {
        static_cast<void>(cidr(subnet));
        out.client_subnet = subnet;
    }
    out.rating_group = j.value("rating_group", std::int64_t{0});
    // 1 is the session's own (kDefaultRatingGroup): two UPFs would count against one grant.
    if (out.rating_group <= 1) {
        wrong("site " + out.dnai + " needs a rating_group of its own, not 1");
    }
    out.five_qi = j.value("five_qi", 9);
    out.priority_level = j.value("priority_level", 9);
    if (out.five_qi < 1 || out.five_qi > 255 || out.priority_level < 1 || out.priority_level > 15) {
        wrong("site " + out.dnai + ": five_qi or priority_level cannot be used");
    }
    return out;
}

json patterns(const Site& site) {
    json out = json::array();
    const auto one = [&](const char* op, const std::string& text) {
        out.push_back(
            {{"stringMatchingRule",
              {{"stringMatchingConditions",
                json::array({json{{"matchingString", text}, {"matchingOperator", op}}})}}}});
    };
    for (const auto& domain : site.domains) {
        one("FULL_MATCH", domain);
        one("ENDS_WITH", "." + domain);
    }
    return out;
}

std::string response_rule(const Site& site) {
    return "answers-" + site.dnai;
}

// RFC 6901.
std::string pointer(std::string key) {
    for (const auto& [from, to] : {std::pair{"~", "~0"}, std::pair{"/", "~1"}}) {
        for (std::size_t at = 0; (at = key.find(from, at)) != std::string::npos; at += 2) {
            key.replace(at, 1, to);
        }
    }
    return key;
}

} // namespace

bool Settings::used_for(const std::string& dnn) const {
    return !easdf_base_url.empty() && std::ranges::find(dnns, dnn) != dnns.end();
}

const Site* Settings::site_of(const Ipv4& server) const {
    for (const auto& site : sites) {
        for (const auto& prefix : site.servers) {
            if (prefix.first <= server && server <= prefix.last) {
                return &site;
            }
        }
    }
    return nullptr;
}

const Site* Settings::site(const std::string& dnai) const {
    const auto found = std::ranges::find(sites, dnai, &Site::dnai);
    return found == sites.end() ? nullptr : &*found;
}

Settings parse_settings(const json& smf_config) {
    Settings out;
    const json dns = smf_config.value("dns", json::object());
    for (const auto& [dnn, list] : dns.items()) {
        for (const auto& text : list.get<std::vector<std::string>>()) {
            const auto address = UeIpPool::parse(text);
            if (!address.has_value()) {
                throw std::invalid_argument("dns: '" + text + "' is not an IPv4 address");
            }
            out.dns[dnn].push_back(*address);
        }
    }
    const json edge = smf_config.value("edge_discovery", json::object());
    out.easdf_base_url = edge.value("easdf_base_url", std::string{});
    out.dnns = edge.value("dnns", std::vector<std::string>{});
    std::set<std::string> names;
    std::set<std::int64_t> rating_groups; // the bill tells the sites apart by it
    for (const auto& one : edge.value("sites", json::array())) {
        out.sites.push_back(site_from(one));
        if (!names.insert(out.sites.back().dnai).second) {
            wrong("two sites with dnai " + out.sites.back().dnai);
        }
        if (!rating_groups.insert(out.sites.back().rating_group).second) {
            wrong("two sites with one rating_group");
        }
    }
    return out;
}

json dns_context(const std::string& ue_ipv4,
                 const std::string& dnn,
                 const json& snssai,
                 const std::string& notify_uri,
                 const std::vector<const Site*>& sites) {
    json rules = json::object();
    int number = 0;
    for (const auto* site : sites) {
        json forward{{"applyAction", "FORWARD"}};
        if (!site->dns_servers.empty()) {
            json servers = json::array();
            for (const auto& server : site->dns_servers) {
                servers.push_back({{"ipv4Addr", server}});
            }
            forward["fwdParas"]["dnsServerAddressInfo"]["dnsServerAddressList"] = servers;
        }
        if (site->client_subnet.has_value()) {
            const auto [address, length] = cidr(*site->client_subnet);
            forward["fwdParas"]["ecsOptionInfo"]["ecsOption"] = {
                {"sourcePrefixLength", length}, {"ipAddr", {{"ipv4Addr", text_of(address)}}}};
        }
        ++number;
        rules["queries-" + site->dnai] = {
            {"dnsRuleId", std::to_string(number)},
            {"precedence", number},
            {"dnsQueryMdtList", {{"1", {{"mdtId", "1"}, {"fqdnPatternList", patterns(*site)}}}}},
            {"actionList", {{"1", forward}}}};
        json ranges = json::array();
        for (const auto& prefix : site->servers) {
            ranges.push_back({{"start", text_of(prefix.first)}, {"end", text_of(prefix.last)}});
        }
        ++number;
        // The phone has its answer when its way to the server is there.
        rules[response_rule(*site)] = {
            {"dnsRuleId", std::to_string(number)},
            {"precedence", number},
            {"dnsRspMdtList", {{"1", {{"mdtId", "1"}, {"easIpv4AddrRanges", ranges}}}}},
            {"actionList",
             {{"1", {{"applyAction", "BUFFER"}}},
              {"2", {{"applyAction", "REPORT"}, {"reportingOnceInd", true}}}}}};
    }
    return {{"ueIpv4Addr", ue_ipv4},
            {"dnn", dnn},
            {"sNssai", snssai},
            {"notifyUri", notify_uri},
            {"dnsRules", rules}};
}

json let_through(const Site& site) {
    return json::array({json{{"op", "replace"},
                             {"path", "/dnsRules/" + pointer(response_rule(site)) + "/actionList"},
                             {"value", {{"1", {{"applyAction", "FORWARD"}}}}}}});
}

std::vector<const Site*> sites_in(const Settings& settings, const json& notification) {
    std::vector<const Site*> out;
    for (const auto& report : notification.value("eventreportList", json::array())) {
        const auto response = report.value("dnsRspReport", json::object());
        for (const auto& text : response.value("easIpv4Addresses", std::vector<std::string>{})) {
            const auto address = UeIpPool::parse(text);
            const auto* site = address.has_value() ? settings.site_of(*address) : nullptr;
            if (site != nullptr && std::ranges::find(out, site) == out.end()) {
                out.push_back(site);
            }
        }
    }
    return out;
}

json offloading_allowed(const Settings& settings, const std::string& dnn) {
    if (settings.sites.empty() || std::ranges::find(settings.dnns, dnn) == settings.dnns.end()) {
        return nullptr;
    }
    json list = json::array();
    for (const auto& site : settings.sites) {
        json ranges = json::array();
        for (const auto& prefix : site.servers) {
            ranges.push_back({{"start", text_of(prefix.first)}, {"end", text_of(prefix.last)}});
        }
        list.push_back({{"ipv4AddressRanges", ranges}, {"fqdnPatterns", patterns(site)}});
    }
    json out{{"localOffloadingMgtAllowedInd", true}, {"localOffloadingInfoList", list}};
    if (const auto it = settings.dns.find(dnn); it != settings.dns.end() && !it->second.empty()) {
        out["dnsAddr"] = {{"ipv4Addr", text_of(it->second.front())}};
    }
    return out;
}

bool allows(const json& offloading, const Site& site) {
    std::vector<std::pair<Ipv4, Ipv4>> ranges;
    for (const auto& one : offloading.value("localOffloadingInfoList", json::array())) {
        if (!one.is_object() || !one.value("allowedTraffic", true)) {
            continue;
        }
        for (const auto& range : one.value("ipv4AddressRanges", json::array())) {
            const auto first = UeIpPool::parse(range.value("start", std::string{}));
            const auto last = UeIpPool::parse(range.value("end", std::string{}));
            if (first.has_value() && last.has_value()) {
                ranges.emplace_back(*first, *last);
            }
        }
    }
    return std::ranges::all_of(site.servers, [&](const Prefix& prefix) {
        return std::ranges::any_of(ranges, [&](const auto& range) {
            return range.first <= prefix.first && prefix.last <= range.second;
        });
    });
}

json complete(const json& dns_context) {
    return json::array(
        {json{{"op", "replace"}, {"path", "/ueIpv4Addr"}, {"value", dns_context.at("ueIpv4Addr")}},
         json{{"op", "replace"}, {"path", "/dnsRules"}, {"value", dns_context.at("dnsRules")}}});
}

std::string rule_id(const Site& site) {
    return "edge-" + site.dnai;
}

json policy_for(const Site& site, bool charged) {
    // Before the session's default rule, which has 100: the UPF takes a rule only when its value is
    // lower (TS 29.244 5.2.1). After what the PCF decides for single services.
    constexpr int kPrecedence = 90;
    const auto id = rule_id(site);
    json flows = json::array();
    for (const auto& prefix : site.servers) {
        const auto length = cidr(prefix.text).length;
        flows.push_back({{"flowDescription",
                          "permit out ip from " + text_of(prefix.first) + "/" +
                              std::to_string(length) + " to assigned"},
                         {"flowDirection", "BIDIRECTIONAL"}});
    }
    return {{"pccRules",
             {{id,
               {{"pccRuleId", id},
                {"precedence", kPrecedence},
                {"flowInfos", flows},
                {"refQosData", json::array({id})},
                {"refChgData", json::array({id})},
                {"refTcData", json::array({id})}}}}},
            {"qosDecs",
             {{id,
               {{"qosId", id},
                {"5qi", site.five_qi},
                {"arp",
                 {{"priorityLevel", site.priority_level},
                  {"preemptCap", "NOT_PREEMPT"},
                  {"preemptVuln", "PREEMPTABLE"}}}}}}},
            {"chgDecs",
             {{id, {{"chgId", id}, {"ratingGroup", site.rating_group}, {"online", charged}}}}},
            {"traffContDecs",
             {{id, {{"tcId", id}, {"routeToLocs", json::array({json{{"dnai", site.dnai}}})}}}}}};
}

} // namespace smf::edge
