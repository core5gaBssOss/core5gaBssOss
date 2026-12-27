#include "filter_criteria.hpp"

#include <algorithm>
#include <regex>
#include <resip/stack/Contents.hxx>
#include <resip/stack/SipMessage.hxx>
#include <sstream>

namespace scscf {
namespace {

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

bool search(const std::string& pattern, const std::string& value) {
    try {
        return std::regex_search(value, std::regex(pattern, std::regex::extended));
    } catch (const std::regex_error&) {
        return false; // a pattern that does not compile matches nothing
    }
}

// Table F.1: the hostport of a SIP URI, the telephone-subscriber of a tel URI.
std::string uri_part(const resip::Uri& uri) {
    if (uri.scheme() == "tel") {
        return text(uri.user());
    }
    auto out = text(uri.host());
    if (uri.port() != 0) {
        out += ":" + std::to_string(uri.port());
    }
    return out;
}

std::vector<std::string> split_values(const std::string& value) {
    std::vector<std::string> out;
    std::string item;
    bool quoted = false;
    int angle = 0;
    for (const char c : value) {
        if (c == '"') {
            quoted = !quoted;
        } else if (!quoted && c == '<') {
            ++angle;
        } else if (!quoted && c == '>') {
            --angle;
        }
        if (c == ',' && !quoted && angle == 0) {
            out.push_back(item);
            item.clear();
            continue;
        }
        item += c;
    }
    out.push_back(item);
    for (auto& v : out) {
        const auto first = v.find_first_not_of(" \t");
        const auto last = v.find_last_not_of(" \t");
        v = first == std::string::npos ? "" : v.substr(first, last - first + 1);
    }
    return out;
}

// Each header instance, its name and value as they go on the wire.
std::vector<std::pair<std::string, std::string>> headers_of(const resip::SipMessage& m) {
    std::vector<std::pair<std::string, std::string>> out;
    std::istringstream lines(text(resip::Data::from(m)));
    std::string line;
    std::getline(lines, line); // the request line
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            break; // the body follows
        }
        const auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        auto name = line.substr(0, colon);
        name.erase(name.find_last_not_of(" \t") + 1);
        out.emplace_back(name, line.substr(colon + 1));
    }
    return out;
}

bool header_matches(const sbi_gen::HeaderSipRequest& spt, const resip::SipMessage& m) {
    for (const auto& [name, value] : headers_of(m)) {
        if (!search(spt.header, name)) {
            continue;
        }
        if (!spt.content) {
            return true;
        }
        for (const auto& item : split_values(value)) {
            if (search(*spt.content, item)) {
                return true;
            }
        }
    }
    return false;
}

bool sdp_matches(const sbi_gen::SdpDescription& spt, const resip::SipMessage& m) {
    const auto* body = m.getContents();
    if (body == nullptr || !isEqualNoCase(body->getType().subType(), "sdp")) {
        return false;
    }
    std::istringstream lines(text(body->getBodyData()));
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        if (search(spt.line, line.substr(0, eq)) &&
            (!spt.content || search(*spt.content, line.substr(eq + 1)))) {
            return true;
        }
    }
    return false;
}

bool spt_holds(const sbi_gen::Spt& spt,
               const resip::SipMessage& m,
               const std::string& session_case,
               const std::string& registration_type) {
    bool any = false;
    bool holds = true;
    if (spt.regType) {
        any = true;
        holds = !registration_type.empty() &&
                std::ranges::any_of(*spt.regType,
                                    [&](const auto& type) { return type == registration_type; });
    }
    if (spt.requestUri) {
        any = true;
        holds = holds && search(*spt.requestUri, uri_part(m.header(resip::h_RequestLine).uri()));
    }
    if (spt.sipMethod) {
        any = true;
        holds = holds && *spt.sipMethod == text(m.methodStr());
    }
    if (spt.sipHeader) {
        any = true;
        holds = holds && header_matches(*spt.sipHeader, m);
    }
    if (spt.sessionCase) {
        any = true;
        holds = holds && spt.sessionCase->value == session_case;
    }
    if (spt.sessionDescription) {
        any = true;
        holds = holds && sdp_matches(*spt.sessionDescription, m);
    }
    if (!any) {
        holds = false; // nothing to compare
    }
    return spt.conditionNegated ? !holds : holds;
}

} // namespace

std::vector<sbi_gen::Ifc> ordered_ifcs(const std::vector<sbi_gen::Ifc>& own,
                                       const std::vector<std::int64_t>& shared_sets,
                                       const SharedIfcSets& configured) {
    auto out = own;
    for (const auto id : shared_sets) {
        if (const auto it = configured.find(id); it != configured.end()) {
            out.insert(out.end(), it->second.begin(), it->second.end());
        }
    }
    std::ranges::stable_sort(out, {}, &sbi_gen::Ifc::priority);
    return out;
}

bool matches(const std::optional<sbi_gen::TriggerPoint>& trigger,
             const resip::SipMessage& request,
             const std::string& session_case,
             const std::string& registration_type) {
    if (!trigger) {
        return true; // B.2.2: no trigger point, unconditional
    }
    std::map<std::int64_t, std::vector<bool>> groups;
    for (const auto& spt : trigger->sptList) {
        const bool holds = spt_holds(spt, request, session_case, registration_type);
        for (const auto group : spt.sptGroup) {
            groups[group].push_back(holds);
        }
    }
    if (groups.empty()) {
        return false;
    }
    const bool cnf = trigger->conditionType.value == sbi_gen::TypeOfCondition::CNF;
    const auto group_holds = [cnf](const std::vector<bool>& sets) {
        return cnf ? std::ranges::any_of(sets, std::identity{})
                   : std::ranges::all_of(sets, std::identity{});
    };
    return cnf ? std::ranges::all_of(groups, [&](const auto& g) { return group_holds(g.second); })
               : std::ranges::any_of(groups, [&](const auto& g) { return group_holds(g.second); });
}

} // namespace scscf
