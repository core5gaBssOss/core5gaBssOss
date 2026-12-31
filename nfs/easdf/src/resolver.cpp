#include "resolver.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <charconv>
#include <format>
#include <regex>
#include <set>
#include <utility>

namespace easdf {

using nlohmann::json;

Bytes address_of(const std::string& text) {
    Bytes v4(4), v6(16);
    if (::inet_pton(AF_INET, text.c_str(), &v4[0]) == 1) {
        return v4;
    }
    if (::inet_pton(AF_INET6, text.c_str(), &v6[0]) == 1) {
        return v6;
    }
    return {};
}

std::string text_of(const Bytes& address) {
    std::array<char, INET6_ADDRSTRLEN> out{};
    if (address.size() != 4 && address.size() != 16) {
        return {};
    }
    ::inet_ntop(address.size() == 4 ? AF_INET : AF_INET6, address.data(), out.data(), out.size());
    return out.data();
}

bool Network::has(const Bytes& other) const {
    if (other.size() != address.size()) {
        return false;
    }
    for (std::size_t bit = 0; bit < length; ++bit) {
        if (((address[bit / 8] ^ other[bit / 8]) & (0x80 >> (bit % 8))) != 0) {
            return false;
        }
    }
    return true;
}

std::optional<Network> network_of(const std::string& text) {
    const auto slash = text.find('/');
    Network out{.address = address_of(text.substr(0, slash))};
    out.length = out.address.size() * 8;
    if (slash != std::string::npos) {
        std::size_t length = 0;
        const auto* end = text.data() + text.size();
        const auto got = std::from_chars(text.data() + slash + 1, end, length);
        if (got.ec != std::errc{} || got.ptr != end || length > out.length) {
            return std::nullopt;
        }
        out.length = length;
    }
    return out.address.empty() ? std::nullopt : std::optional(out);
}

namespace {

constexpr int kMostQueries = 3; // further ones for one question of a phone
constexpr const char* kIncorrect = "MANDATORY_IE_INCORRECT";

struct Invalid : std::runtime_error {
    explicit Invalid(const std::string& what, std::string why = kIncorrect)
        : std::runtime_error(what), cause(std::move(why)) {}
    std::string cause;
};

struct Range {
    Bytes first;
    Bytes last;
    [[nodiscard]] bool has(const Bytes& address) const {
        return address.size() == first.size() && first <= address && address <= last;
    }
};

Range prefix_range(const std::string& text) {
    const auto slash = text.find('/');
    Range out{.first = address_of(text.substr(0, slash)), .last = {}};
    int length = -1;
    try {
        length = slash == std::string::npos ? 128 : std::stoi(text.substr(slash + 1));
    } catch (const std::exception&) {
        length = -1;
    }
    if (out.first.size() != 16 || length < 0 || length > 128) {
        throw Invalid("not an IPv6 prefix: " + text);
    }
    out.last = out.first;
    for (std::size_t bit = static_cast<std::size_t>(length); bit < 128; ++bit) {
        const auto mask = static_cast<std::uint8_t>(0x80 >> (bit % 8));
        out.first[bit / 8] = static_cast<std::uint8_t>(out.first[bit / 8] & ~mask);
        out.last[bit / 8] = static_cast<std::uint8_t>(out.last[bit / 8] | mask);
    }
    return out;
}

Bytes checked_address(const std::string& text) {
    auto out = address_of(text);
    if (out.empty()) {
        throw Invalid("not an IP address: " + text);
    }
    return out;
}

Bytes checked_address(const sbi_gen::IpAddr& ip) {
    if (!ip.ipv4Addr.has_value() && !ip.ipv6Addr.has_value()) {
        throw Invalid("an address without ipv4Addr or ipv6Addr");
    }
    return checked_address(ip.ipv4Addr.has_value() ? *ip.ipv4Addr : *ip.ipv6Addr);
}

std::string lower(std::string text) {
    std::ranges::transform(text, text.begin(), [](char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
    });
    if (text.ends_with('.')) {
        text.pop_back();
    }
    return text;
}

// FqdnPatternMatchingRule of TS 29.571.
class NamePattern {
public:
    explicit NamePattern(const sbi_gen::FqdnPatternMatchingRule& rule) {
        if (rule.regex.has_value() == rule.stringMatchingRule.has_value()) {
            throw Invalid("a FQDN pattern has either regex or stringMatchingRule");
        }
        if (rule.regex.has_value()) {
            try {
                regex_.emplace(*rule.regex, std::regex::ECMAScript | std::regex::icase);
            } catch (const std::regex_error&) {
                throw Invalid("not a regular expression: " + *rule.regex);
            }
            return;
        }
        for (const auto& one : rule.stringMatchingRule->stringMatchingConditions) {
            using Op = sbi_gen::MatchingOperator;
            const auto& op = one.matchingOperator.value;
            static const std::set<std::string> known{Op::FULL_MATCH,
                                                     Op::MATCH_ALL,
                                                     Op::STARTS_WITH,
                                                     Op::NOT_START_WITH,
                                                     Op::ENDS_WITH,
                                                     Op::NOT_END_WITH,
                                                     Op::CONTAINS,
                                                     Op::NOT_CONTAIN};
            if (!known.contains(op) || (op != Op::MATCH_ALL && !one.matchingString.has_value())) {
                throw Invalid("a string matching condition that cannot be used: " + op);
            }
            conditions_.emplace_back(op, lower(one.matchingString.value_or("")));
        }
    }
    [[nodiscard]] bool matches(const std::string& name) const {
        if (regex_.has_value()) {
            return std::regex_match(name, *regex_);
        }
        return std::ranges::all_of(conditions_, [&](const auto& condition) {
            using Op = sbi_gen::MatchingOperator;
            const auto& [op, text] = condition;
            return op == Op::MATCH_ALL || (op == Op::FULL_MATCH && name == text) ||
                   (op == Op::STARTS_WITH && name.starts_with(text)) ||
                   (op == Op::NOT_START_WITH && !name.starts_with(text)) ||
                   (op == Op::ENDS_WITH && name.ends_with(text)) ||
                   (op == Op::NOT_END_WITH && !name.ends_with(text)) ||
                   (op == Op::CONTAINS && name.contains(text)) ||
                   (op == Op::NOT_CONTAIN && !name.contains(text));
        });
    }

private:
    std::optional<std::regex> regex_;
    std::vector<std::pair<std::string, std::string>> conditions_;
};

// A message detection template: what is given has to match.
struct Template {
    bool response = false;
    std::optional<Range> source; // of a query
    std::vector<NamePattern> names;
    std::vector<Range> addresses;
    std::vector<Bytes> servers;
};

struct Seen { // a DNS message
    const DnsMessage& message;
    Bytes from; // the phone, or the server of a response
};

bool matches(const Template& one, const Seen& seen) {
    const auto named = [&](const std::string& name) {
        return std::ranges::any_of(one.names, [&](const auto& p) { return p.matches(name); });
    };
    const auto& message = seen.message;
    // For a response TS 29.556 has the names of the answers in 5.2.3.3.3 and the one of the
    // question in 6.1.6.2.6: either counts.
    return one.response == message.response &&
           (!one.source.has_value() || one.source->has(seen.from)) &&
           (one.names.empty() || named(message.name) ||
            (message.response && std::ranges::any_of(message.answer_names, named))) &&
           (one.addresses.empty() ||
            std::ranges::any_of(message.addresses,
                                [&](const Bytes& address) {
                                    return std::ranges::any_of(one.addresses, [&](const Range& r) {
                                        return r.has(address);
                                    });
                                })) &&
           (one.servers.empty() || std::ranges::find(one.servers, seen.from) != one.servers.end());
}

std::optional<Range> source_of(const std::optional<std::string>& v4,
                               const std::optional<std::string>& prefix) {
    if (v4.has_value()) {
        const auto address = checked_address(*v4);
        return Range{.first = address, .last = address};
    }
    return prefix.has_value() ? std::optional(prefix_range(*prefix)) : std::nullopt;
}

template <typename Mdt> Template names_of(const Mdt& mdt) {
    Template out;
    if (mdt.fqdnPatternList.has_value()) {
        for (const auto& one : *mdt.fqdnPatternList) {
            out.names.emplace_back(one);
        }
    }
    return out;
}

Template compile(const sbi_gen::DnsQueryMdt& mdt) {
    auto out = names_of(mdt);
    out.source = source_of(mdt.sourceIpv4Addr, mdt.sourceIpv6Prefix);
    return out;
}

Template compile(const sbi_gen::DnsRspMdt& mdt) {
    auto out = names_of(mdt);
    out.response = true;
    if (mdt.easIpv4AddrRanges.has_value()) {
        for (const auto& one : *mdt.easIpv4AddrRanges) {
            out.addresses.push_back(
                {.first = checked_address(one.start), .last = checked_address(one.end)});
        }
    }
    if (mdt.easIpv6PrefixRanges.has_value()) {
        for (const auto& one : *mdt.easIpv6PrefixRanges) {
            out.addresses.push_back(
                {.first = prefix_range(one.start).first, .last = prefix_range(one.end).last});
        }
    }
    if (mdt.dnsServerSrcAddrList.has_value()) {
        for (const auto& one : *mdt.dnsServerSrcAddrList) {
            out.servers.push_back(checked_address(one));
        }
    }
    return out;
}

template <typename Mdt> void compile_all(const json& map, std::vector<Template>& out) {
    if (!map.is_object() || map.empty()) {
        throw Invalid("a list of message detection templates is a map with at least one");
    }
    for (const auto& [key, one] : map.items()) {
        out.push_back(compile(one.get<Mdt>()));
    }
}

ClientSubnet subnet_of(const sbi_gen::EcsOption& option) {
    ClientSubnet out;
    out.address = checked_address(option.ipAddr);
    out.family = out.address.size() == 4 ? 1 : 2;
    if (option.sourcePrefixLength < 0 ||
        option.sourcePrefixLength > static_cast<std::int64_t>(out.address.size() * 8)) {
        throw Invalid("sourcePrefixLength does not fit the address");
    }
    out.source_prefix = static_cast<std::uint8_t>(option.sourcePrefixLength);
    // RFC 7871 6: the scope is 0 in a query. The rest of the address is not for the server.
    for (std::size_t bit = out.source_prefix; bit < out.address.size() * 8; ++bit) {
        out.address[bit / 8] =
            static_cast<std::uint8_t>(out.address[bit / 8] & ~(0x80 >> (bit % 8)));
    }
    return out;
}

// The key of a baseline DNS pattern in its URI, absolute or not.
std::string pattern_key(const std::string& uri) {
    const auto at = uri.find("/base-dns-patterns/");
    return at == std::string::npos ? uri : uri.substr(at);
}

struct Reference { // to a template of a baseline DNS pattern
    std::string pattern;
    std::string id;
};

struct Forwarding {
    std::vector<Bytes> servers;
    std::optional<Reference> servers_at;
    std::optional<ClientSubnet> subnet;
    std::optional<Reference> subnet_at;
};

struct Actions {
    bool buffer = false;
    bool report = false;
    bool once = false;
    bool reset_once = false;
    bool discard = false;
    bool respond = false;
    bool another = false;
    Forwarding forwarding;
    std::vector<Bytes> answers;
};

Actions compile_actions(const json& list) {
    if (!list.is_object() || list.empty()) {
        throw Invalid("actionList is a map with at least one action");
    }
    Actions out;
    for (const auto& [key, value] : list.items()) {
        const auto one = value.get<sbi_gen::Action_Neasdf_DNSContext>();
        using Apply = sbi_gen::ApplyAction;
        const auto& what = one.applyAction.value;
        out.buffer |= what == Apply::BUFFER;
        out.report |= what == Apply::REPORT;
        out.discard |= what == Apply::DISCARD;
        out.respond |= what == Apply::RESPOND;
        out.another |= what == Apply::SEND_ANOTHER_DNS_QUERY;
        if (what != Apply::BUFFER && what != Apply::REPORT && what != Apply::DISCARD &&
            what != Apply::RESPOND && what != Apply::SEND_ANOTHER_DNS_QUERY &&
            what != Apply::FORWARD) {
            throw Invalid("an action that is not known: " + what);
        }
        if (what == Apply::REPORT) {
            out.once = one.reportingOnceInd.value_or(false);
            out.reset_once = one.resetReportingOnceInd.value_or(false);
        }
        if (one.respParas.has_value()) {
            for (const auto* texts :
                 {&one.respParas->easIpv4Addresses, &one.respParas->easIpv6Addresses}) {
                for (const auto& text : texts->value_or(std::vector<std::string>{})) {
                    out.answers.push_back(checked_address(text));
                }
            }
        }
        if (what == Apply::RESPOND && out.answers.empty()) {
            throw Invalid("RESPOND needs the addresses of the answer");
        }
        if (!one.fwdParas.has_value()) {
            continue;
        }
        if (const auto& ecs = one.fwdParas->ecsOptionInfo; ecs.has_value()) {
            if (ecs->ecsOption.has_value() == ecs->baseDnsAitId.has_value()) {
                throw Invalid("ecsOptionInfo has either ecsOption or baseDnsAitId");
            }
            if (ecs->ecsOption.has_value()) {
                out.forwarding.subnet = subnet_of(*ecs->ecsOption);
            } else {
                out.forwarding.subnet_at =
                    Reference{.pattern = pattern_key(ecs->baseDnsAitId->baseDnsPatternUri),
                              .id = ecs->baseDnsAitId->aitId};
            }
        }
        if (const auto& to = one.fwdParas->dnsServerAddressInfo; to.has_value()) {
            if (to->dnsServerAddressList.has_value() == to->baseDnsAitId.has_value()) {
                throw Invalid("dnsServerAddressInfo has either dnsServerAddressList or "
                              "baseDnsAitId");
            }
            if (to->dnsServerAddressList.has_value()) {
                for (const auto& server : *to->dnsServerAddressList) {
                    out.forwarding.servers.push_back(checked_address(server));
                }
            } else {
                out.forwarding.servers_at =
                    Reference{.pattern = pattern_key(to->baseDnsAitId->baseDnsPatternUri),
                              .id = to->baseDnsAitId->aitId};
            }
        }
    }
    return out;
}

struct Rule {
    std::string key; // in the map of the context
    std::string id;
    std::int64_t precedence = 0;
    std::vector<Template> templates;
    struct Baseline {
        Reference at;
        bool response = false;
        std::optional<Range> source;
    };
    std::vector<Baseline> baseline;
    std::string message; // a One-Time DNS rule for this one
    Actions actions;
};

Rule compile_rule(const std::string& key, const json& value) {
    const auto rule = value.get<sbi_gen::DnsRule>();
    Rule out;
    out.key = key;
    out.id = rule.dnsRuleId.value_or("");
    out.actions = compile_actions(rule.actionList);
    const bool of_queries =
        rule.dnsQueryMdtList.has_value() || rule.baseDnsQueryMdtList.has_value();
    const bool of_responses = rule.dnsRspMdtList.has_value() || rule.baseDnsRspMdtList.has_value();
    if (rule.dnsMsgId.has_value()) { // 5.2.3.2.4
        if (rule.dnsRuleId.has_value() || rule.precedence.has_value() || of_queries ||
            of_responses) {
            throw Invalid("a One-Time DNS rule has only dnsMsgId and actionList");
        }
        out.message = *rule.dnsMsgId;
        return out;
    }
    if (!rule.dnsRuleId.has_value() || !rule.precedence.has_value() || of_queries == of_responses) {
        throw Invalid("a DNS rule has dnsRuleId, precedence and templates for either queries or "
                      "responses");
    }
    if ((of_queries && out.actions.another) || (of_responses && out.actions.respond)) {
        throw Invalid("RESPOND is for queries, SEND_ANOTHER_DNS_QUERY for responses");
    }
    out.precedence = *rule.precedence;
    if (rule.dnsQueryMdtList.has_value()) {
        compile_all<sbi_gen::DnsQueryMdt>(*rule.dnsQueryMdtList, out.templates);
    }
    if (rule.dnsRspMdtList.has_value()) {
        compile_all<sbi_gen::DnsRspMdt>(*rule.dnsRspMdtList, out.templates);
    }
    if (rule.baseDnsQueryMdtList.has_value()) {
        for (const auto& info : *rule.baseDnsQueryMdtList) {
            const auto source = source_of(info.sourceIpv4Addr, info.sourceIpv6Prefix);
            for (const auto& at : info.baseDnsMdtList) {
                out.baseline.push_back(
                    {.at = {.pattern = pattern_key(at.baseDnsPatternUri), .id = at.mdtId},
                     .response = false,
                     .source = source});
            }
        }
    }
    if (rule.baseDnsRspMdtList.has_value()) {
        for (const auto& info : *rule.baseDnsRspMdtList) {
            for (const auto& at : info.baseDnsMdtList) {
                out.baseline.push_back(
                    {.at = {.pattern = pattern_key(at.baseDnsPatternUri), .id = at.mdtId},
                     .response = true,
                     .source = std::nullopt});
            }
        }
    }
    return out;
}

struct Pattern {
    json data;
    std::map<std::string, std::vector<Template>> mdts;
    struct Information {
        std::optional<ClientSubnet> subnet;
        std::vector<Bytes> servers;
    };
    std::map<std::string, Information> aits;
};

// A question of a phone on its way.
struct Pending {
    std::string context; // empty: none
    Bytes from;
    Bytes query; // as it came
    DnsMessage asked;
    Resolver::Reply reply;
    Bytes response; // as it came, empty: none yet
    std::optional<DnsMessage> answered;
    Bytes server;
    int again = 0; // other queries for it, so that rules cannot make a circle
};
using PendingPtr = std::shared_ptr<Pending>;

struct Buffered {
    PendingPtr message;
    Clock::time_point until;
};

struct Context {
    json data;
    std::optional<Range> ue; // nullopt: not known yet, matches nothing
    std::string place;       // UE address, slice, DNN and home network
    std::string notify_uri;
    std::vector<Rule> rules;        // in their order
    std::set<std::string> reported; // rules that have reported, by key
    std::map<std::string, Buffered> buffered;
    std::uint64_t next_message = 1;
};

std::string now_text() {
    return std::format(
        "{:%FT%TZ}",
        std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()));
}

sbi_gen::DnsContextEventReport report_of(const Pending& message, const Rule& rule) {
    sbi_gen::DnsContextEventReport out{};
    out.timestamp = now_text();
    // A string in DnsRule and a number here (TS 29.556): only one that is a number can be told.
    if (!rule.id.empty() && rule.id.size() < 10 &&
        rule.id.find_first_not_of("0123456789") == std::string::npos) {
        out.dnsRuleId = std::stol(rule.id);
    }
    if (!message.answered.has_value()) {
        out.dnsQueryReport = sbi_gen::DnsQueryReport{.fqdn = message.asked.name};
        return out;
    }
    sbi_gen::DnsRspReport report{};
    report.fqdn = message.asked.name;
    std::vector<std::string> v4, v6;
    for (const auto& address : message.answered->addresses) {
        (address.size() == 4 ? v4 : v6).push_back(text_of(address));
    }
    if (!v4.empty()) {
        report.easIpv4Addresses = std::move(v4);
    }
    if (!v6.empty()) {
        report.easIpv6Addresses = std::move(v6);
    }
    if (const auto& subnet = message.answered->subnet; subnet.has_value()) {
        sbi_gen::EcsOption option{};
        option.sourcePrefixLength = subnet->source_prefix;
        option.scopePrefixLength = subnet->scope_prefix;
        (subnet->family == 1 ? option.ipAddr.ipv4Addr : option.ipAddr.ipv6Addr) =
            text_of(subnet->address);
        report.ecsOption = option;
    }
    out.dnsRspReport = std::move(report);
    return out;
}

} // namespace

struct Resolver::State : std::enable_shared_from_this<Resolver::State> {
    // Called without the lock, as they may call back.
    using Work = std::vector<std::function<void()>>;

    State(Outside to, const Limits& most) : outside(std::move(to)), limits(most) {}

    const Pattern* find_pattern(const std::string& key) const {
        const auto found = patterns.find(key);
        return found == patterns.end() ? nullptr : &found->second;
    }

    void check_references(const Rule& rule) const {
        for (const auto& one : rule.baseline) {
            const auto* pattern = find_pattern(one.at.pattern);
            if (pattern == nullptr) {
                throw Invalid("no " + one.at.pattern, "BASELINE_DNS_PATTERN_UNKNOWN");
            }
            if (!pattern->mdts.contains(one.at.id)) {
                throw Invalid("no template " + one.at.id, "BASELINE_DNS_MDT_UNKNOWN");
            }
        }
        for (const auto* one :
             {&rule.actions.forwarding.subnet_at, &rule.actions.forwarding.servers_at}) {
            if (!one->has_value()) {
                continue;
            }
            const auto* pattern = find_pattern((*one)->pattern);
            if (pattern == nullptr) {
                throw Invalid("no " + (*one)->pattern, "BASELINE_DNS_PATTERN_UNKNOWN");
            }
            if (!pattern->aits.contains((*one)->id)) {
                throw Invalid("no template " + (*one)->id, "BASELINE_DNS_AIT_UNKNOWN");
            }
        }
    }

    // The context and its One-Time rules, which are not kept.
    std::pair<Context, std::vector<Rule>> compile(const json& input) const {
        const auto data = input.get<sbi_gen::DnsContextCreateData>();
        Context out;
        out.data = input;
        if (!data.ueIpv4Addr.has_value() && !data.ueIpv6Prefix.has_value()) {
            throw Invalid("neither ueIpv4Addr nor ueIpv6Prefix", "MANDATORY_IE_MISSING");
        }
        out.ue = source_of(data.ueIpv4Addr, data.ueIpv6Prefix);
        if (std::ranges::all_of(out.ue->first, [](std::uint8_t octet) { return octet == 0; })) {
            out.ue.reset(); // 5.2.2.2.1: 0.0.0.0 or ::/128
        } else {
            out.place = json{data.ueIpv4Addr.value_or(""),
                             data.ueIpv6Prefix.value_or(""),
                             data.dnn,
                             json(data.sNssai),
                             data.hplmnId.has_value() ? json(*data.hplmnId) : json()}
                            .dump();
        }
        out.notify_uri = data.notifyUri.value_or("");
        if (!data.dnsRules.is_object() || data.dnsRules.empty()) {
            throw Invalid("dnsRules is a map with at least one rule");
        }
        std::vector<Rule> once;
        for (const auto& [key, value] : data.dnsRules.items()) {
            auto rule = compile_rule(key, value);
            check_references(rule);
            if (rule.actions.report && out.notify_uri.empty()) {
                throw Invalid("REPORT needs notifyUri");
            }
            if (rule.message.empty()) {
                out.rules.push_back(std::move(rule));
            } else {
                once.push_back(std::move(rule));
                out.data["dnsRules"].erase(key);
            }
        }
        std::ranges::stable_sort(out.rules, {}, &Rule::precedence);
        return {std::move(out), std::move(once)};
    }

    const Rule* rule_for(const Context& context, const Seen& seen) const {
        for (const auto& rule : context.rules) {
            if (std::ranges::any_of(rule.templates,
                                    [&](const Template& one) { return matches(one, seen); })) {
                return &rule;
            }
            for (const auto& one : rule.baseline) {
                const auto* pattern = find_pattern(one.at.pattern);
                if (pattern == nullptr || one.response != seen.message.response ||
                    (one.source.has_value() && !one.source->has(seen.from))) {
                    continue;
                }
                const auto found = pattern->mdts.find(one.at.id);
                if (found != pattern->mdts.end() &&
                    std::ranges::any_of(found->second,
                                        [&](const Template& mdt) { return matches(mdt, seen); })) {
                    return &rule;
                }
            }
        }
        return nullptr;
    }
    static Seen seen(const Pending& message) {
        return message.answered.has_value() ? Seen{*message.answered, message.server}
                                            : Seen{message.asked, message.from};
    }

    void ask(const PendingPtr& message, const Forwarding& how, Work& work) {
        auto servers = how.servers;
        auto subnet = how.subnet;
        const auto look_up = [&](const std::optional<Reference>& at) {
            const auto* pattern = at.has_value() ? find_pattern(at->pattern) : nullptr;
            const auto found =
                pattern == nullptr ? decltype(pattern->aits.end()){} : pattern->aits.find(at->id);
            return pattern == nullptr || found == pattern->aits.end() ? Pattern::Information{}
                                                                      : found->second;
        };
        if (how.servers_at.has_value()) {
            servers = look_up(how.servers_at).servers;
        }
        if (how.subnet_at.has_value()) {
            subnet = look_up(how.subnet_at).subnet;
        }
        message->response.clear();
        message->answered.reset();
        // 5.2.3.4.1: without an option of the SMF that of the phone goes, too.
        work.push_back([self = shared_from_this(),
                        message,
                        servers = std::move(servers),
                        packet = with_subnet(message->query, subnet)] {
            self->outside.ask(
                servers, packet, [self, message](const auto& response, const Bytes& server) {
                    self->answered(message, response, server);
                });
        });
    }

    static void answer_phone(const PendingPtr& message, Work& work) {
        // 5.2.3.4.1: the phone gets its own option back, or none.
        work.push_back(
            [message,
             packet = message->asked.edns
                          ? with_subnet(message->response, message->asked.subnet)
                          : without_edns(message->response)] { message->reply(packet); });
    }

    void go_on(const PendingPtr& message, const Forwarding& how, Work& work) {
        if (message->answered.has_value()) {
            answer_phone(message, work);
        } else {
            ask(message, how, work);
        }
    }

    // `again`: a message that was buffered; it is not reported twice.
    void apply(const std::string& id,
               Context& context,
               const PendingPtr& message,
               const Rule& rule,
               bool again,
               Clock::time_point now,
               Work& work) {
        const auto& actions = rule.actions;
        std::string message_id;
        if (actions.buffer && !again && context.buffered.size() < limits.buffered) {
            message_id = std::to_string(context.next_message++);
            context.buffered[message_id] = {.message = message, .until = now + limits.buffer_time};
        }
        if (actions.report && !again &&
            (!actions.once || context.reported.insert(rule.key).second)) {
            auto report = report_of(*message, rule);
            if (!message_id.empty()) {
                report.dnsMsgId = message_id;
            }
            sbi_gen::DnsContextNotification notification{};
            notification.eventreportList = std::vector{std::move(report)};
            work.push_back([self = shared_from_this(),
                            id,
                            uri = context.notify_uri,
                            notification = std::move(notification)] {
                self->outside.report(id, uri, notification);
            });
        }
        if (!message_id.empty() || actions.discard) {
            return;
        }
        if (actions.respond && !message->answered.has_value()) {
            work.push_back(
                [message, packet = answer(message->query, actions.answers, limits.answer_ttl)] {
                    message->reply(packet);
                });
        } else if (actions.another && message->answered.has_value() &&
                   message->again < kMostQueries) {
            ++message->again;
            ask(message, actions.forwarding, work);
        } else {
            go_on(message, actions.forwarding, work);
        }
    }

    void decide(const PendingPtr& message, Work& work) {
        const auto found = contexts.find(message->context);
        const auto* rule =
            found == contexts.end() ? nullptr : rule_for(found->second, seen(*message));
        if (rule == nullptr) {
            go_on(message, {}, work);
        } else {
            apply(found->first, found->second, message, *rule, false, Clock::now(), work);
        }
    }

    void
    answered(const PendingPtr& message, const std::optional<Bytes>& response, const Bytes& server) {
        Work work;
        auto got = response.has_value() ? parse(*response) : std::nullopt;
        if (!got.has_value() || !got->response || got->name != message->asked.name ||
            got->type != message->asked.type) {
            message->reply(failure(message->query, kServFail));
            return;
        }
        {
            const std::lock_guard lock(mutex);
            message->response = *response;
            message->answered = std::move(got);
            message->server = server;
            decide(message, work);
        }
        run(work);
    }

    static void run(const Work& work) {
        for (const auto& one : work) {
            one();
        }
    }

    // 5.2.3.4.1: what was buffered goes by the new rules.
    void look_again(const std::string& id, Context& context, Work& work) {
        for (auto it = context.buffered.begin(); it != context.buffered.end();) {
            const auto message = it->second.message;
            const auto* rule = rule_for(context, seen(*message));
            if (rule != nullptr && rule->actions.buffer) {
                ++it;
                continue;
            }
            it = context.buffered.erase(it);
            if (rule == nullptr) {
                go_on(message, {}, work);
            } else {
                apply(id, context, message, *rule, true, Clock::now(), work);
            }
        }
    }

    void index(const std::string& id, const Context& context) {
        if (context.ue.has_value()) {
            by_ue[context.ue->first] = id;
        }
    }
    void forget(const std::string& id) {
        const auto found = contexts.find(id);
        if (found == contexts.end()) {
            return;
        }
        if (const auto& ue = found->second.ue; ue.has_value()) {
            if (const auto at = by_ue.find(ue->first); at != by_ue.end() && at->second == id) {
                by_ue.erase(at);
            }
        }
        contexts.erase(found);
    }
    std::string context_of(const Bytes& from) const {
        // The contexts are of single addresses and of prefixes that do not overlap.
        auto at = by_ue.upper_bound(from);
        while (at != by_ue.begin()) {
            --at;
            if (at->first.size() != from.size()) {
                continue;
            }
            const auto& context = contexts.at(at->second);
            return context.ue->has(from) ? at->second : std::string();
        }
        return {};
    }

    const Outside outside;
    const Limits limits;
    mutable std::mutex mutex;
    std::map<std::string, Context> contexts;
    std::map<Bytes, std::string> by_ue; // by the first address
    std::map<std::string, Pattern> patterns;
};

Resolver::Resolver(Outside outside, Limits limits)
    : state_(std::make_shared<State>(std::move(outside), limits)) {}

Resolver::~Resolver() = default;

namespace {

Problem problem_of(const std::exception& e) {
    const auto* invalid = dynamic_cast<const Invalid*>(&e);
    return {.status = 400,
            .detail = e.what(),
            .cause = invalid != nullptr ? invalid->cause : std::string(kIncorrect)};
}

} // namespace

tl::expected<std::string, Problem> Resolver::create(const json& data) {
    const std::lock_guard lock(state_->mutex);
    try {
        auto [context, once] = state_->compile(data);
        if (!once.empty()) {
            throw Invalid("a new DNS context has no buffered message for a One-Time DNS rule");
        }
        // 5.2.3.2.1: an earlier one of the same session goes.
        if (!context.place.empty()) {
            if (const auto old = state_->by_ue.find(context.ue->first);
                old != state_->by_ue.end() &&
                state_->contexts.at(old->second).place == context.place) {
                state_->forget(std::string(old->second));
            }
        }
        if (state_->contexts.size() >= state_->limits.contexts) {
            return tl::make_unexpected(Problem{.status = 503,
                                               .detail = "too many DNS contexts",
                                               .cause = "INSUFFICIENT_RESOURCES"});
        }
        const auto id = sbi_core::generate_uuid_v4();
        state_->index(id, context);
        state_->contexts.emplace(id, std::move(context));
        return id;
    } catch (const std::exception& e) {
        return tl::make_unexpected(problem_of(e));
    }
}

std::optional<json> Resolver::get(const std::string& id) const {
    const std::lock_guard lock(state_->mutex);
    const auto found = state_->contexts.find(id);
    return found == state_->contexts.end() ? std::nullopt
                                           : std::make_optional<json>(found->second.data);
}

std::optional<Problem> Resolver::replace(const std::string& id, const json& data) {
    State::Work work;
    {
        const std::lock_guard lock(state_->mutex);
        const auto found = state_->contexts.find(id);
        if (found == state_->contexts.end()) {
            return Problem{
                .status = 404, .detail = "no DNS context " + id, .cause = "DNS_CONTEXT_NOT_FOUND"};
        }
        try {
            auto [context, once] = state_->compile(data);
            auto& old = found->second;
            for (const auto& rule : once) {
                if (!old.buffered.contains(rule.message)) { // 5.2.3.2.4
                    throw Invalid("no buffered DNS message " + rule.message);
                }
            }
            context.reported = std::move(old.reported);
            context.buffered = std::move(old.buffered);
            context.next_message = old.next_message;
            for (const auto& rule : context.rules) {
                if (rule.actions.reset_once) {
                    context.reported.erase(rule.key);
                }
            }
            for (auto& rule : context.data["dnsRules"]) { // it counts once
                for (auto& action : rule["actionList"]) {
                    action.erase("resetReportingOnceInd");
                }
            }
            state_->forget(id);
            state_->index(id, context);
            auto& now = state_->contexts.emplace(id, std::move(context)).first->second;
            for (const auto& rule : once) {
                const auto message = now.buffered.at(rule.message).message;
                now.buffered.erase(rule.message);
                state_->apply(id, now, message, rule, true, Clock::now(), work);
            }
            state_->look_again(id, now, work);
        } catch (const std::exception& e) {
            return problem_of(e);
        }
    }
    State::run(work);
    return std::nullopt;
}

bool Resolver::remove(const std::string& id) {
    State::Work work;
    {
        const std::lock_guard lock(state_->mutex);
        const auto found = state_->contexts.find(id);
        if (found == state_->contexts.end()) {
            return false;
        }
        for (const auto& [key, one] : found->second.buffered) {
            state_->go_on(one.message, {}, work);
        }
        state_->forget(id);
    }
    State::run(work);
    return true;
}

std::size_t Resolver::contexts() const {
    const std::lock_guard lock(state_->mutex);
    return state_->contexts.size();
}

tl::expected<bool, Problem> Resolver::put_pattern(const std::string& path, const json& data) {
    try {
        const auto input = data.get<sbi_gen::BaseDnsPatternCreateData>();
        Pattern out{.data = data, .mdts = {}, .aits = {}};
        for (const auto& [key, value] : input.baseDnsMdtList.value_or(json::object()).items()) {
            const auto mdt = value.get<sbi_gen::BaselineDnsMdt>();
            if (mdt.dnsQueryMdtList.has_value() == mdt.dnsRspMdtList.has_value()) {
                throw Invalid("a baseline template is for either queries or responses");
            }
            auto& to = out.mdts[mdt.mdtId];
            if (mdt.dnsQueryMdtList.has_value()) {
                compile_all<sbi_gen::DnsQueryMdt>(*mdt.dnsQueryMdtList, to);
            } else {
                compile_all<sbi_gen::DnsRspMdt>(*mdt.dnsRspMdtList, to);
            }
        }
        for (const auto& [key, value] : input.baseDnsAitList.value_or(json::object()).items()) {
            const auto ait = value.get<sbi_gen::BaselineDnsAit>();
            auto& to = out.aits[ait.aitId];
            if (ait.ecsOption.has_value()) {
                to.subnet = subnet_of(*ait.ecsOption);
            }
            for (const auto& server :
                 ait.dnsServerAddressList.value_or(std::vector<sbi_gen::IpAddr>{})) {
                to.servers.push_back(checked_address(server));
            }
        }
        const std::lock_guard lock(state_->mutex);
        return state_->patterns.insert_or_assign(path, std::move(out)).second;
    } catch (const std::exception& e) {
        return tl::make_unexpected(problem_of(e));
    }
}

std::optional<json> Resolver::pattern(const std::string& path) const {
    const std::lock_guard lock(state_->mutex);
    const auto* found = state_->find_pattern(path);
    return found == nullptr ? std::nullopt : std::make_optional<json>(found->data);
}

bool Resolver::remove_pattern(const std::string& path) {
    const std::lock_guard lock(state_->mutex);
    return state_->patterns.erase(path) != 0;
}

void Resolver::query(const Bytes& from, const Bytes& packet, Reply reply) {
    auto asked = parse(packet);
    if (!asked.has_value() || asked->response) {
        return; // nothing to answer with
    }
    auto message = std::make_shared<Pending>();
    message->from = from;
    message->query = packet;
    message->asked = std::move(*asked);
    message->reply = std::move(reply);
    State::Work work;
    {
        const std::lock_guard lock(state_->mutex);
        message->context = state_->context_of(from);
        state_->decide(message, work);
    }
    State::run(work);
}

void Resolver::tick(Clock::time_point now) {
    State::Work work;
    {
        const std::lock_guard lock(state_->mutex);
        for (auto& [id, context] : state_->contexts) {
            for (auto it = context.buffered.begin(); it != context.buffered.end();) {
                if (it->second.until > now) {
                    ++it;
                    continue;
                }
                spdlog::warn("easdf: the SMF did not decide on a DNS message of context {}", id);
                state_->go_on(it->second.message, {}, work);
                it = context.buffered.erase(it);
            }
        }
    }
    State::run(work);
}

} // namespace easdf
