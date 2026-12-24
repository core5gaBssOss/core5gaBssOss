#include "relay.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <tuple>
#include <utility>

namespace scp {

using nlohmann::json;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::ClientResponse;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

// The keys come from requests, so the number of answers kept is bounded.
constexpr std::size_t kMaxFound = 1024;
constexpr const char* kDiscoveryPrefix = "3gpp-sbi-discovery-";
constexpr const char* kTarget = "3gpp-sbi-target-apiroot";
constexpr const char* kScope = "3gpp-sbi-access-scope";
constexpr const char* kProducer = "3gpp-sbi-producer-id";

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

// Headers of one connection, not of the message (RFC 9113 8.2.2), and pseudo-headers.
bool hop_by_hop(const std::string& name) {
    return name.empty() || name.front() == ':' || name == "host" || name == "content-length" ||
           name == "connection" || name == "keep-alive" || name == "te" ||
           name == "transfer-encoding" || name == "upgrade" || name == "proxy-connection";
}

// `path` without the ck query parameter, which is between the sender and the SCP (6.10.2.6).
std::string without_cache_key(const std::string& path) {
    const auto mark = path.find('?');
    if (mark == std::string::npos) {
        return path;
    }
    std::string out = path.substr(0, mark);
    char separator = '?';
    std::size_t from = mark + 1;
    while (from <= path.size()) {
        const auto to = std::min(path.find('&', from), path.size());
        const auto part = path.substr(from, to - from);
        if (!part.empty() && !part.starts_with("ck=")) {
            out += separator + part;
            separator = '&';
        }
        from = to + 1;
    }
    return out;
}

// "https://host:port" of an apiRoot, without its prefix.
std::string authority_of(const std::string& api_root) {
    return api_root.substr(0, api_root.find('/', api_root.find("://") + 3));
}

std::int64_t number(const json& object, const char* key, std::int64_t otherwise) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number_integer() ? it->get<std::int64_t>() : otherwise;
}

std::string text(const json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

} // namespace

std::pair<std::string, std::string> service_and_version(const std::string& path) {
    const auto end = std::min(path.find('?'), path.size());
    const auto first = path.find('/', 1);
    if (path.empty() || first == std::string::npos || first >= end) {
        return {};
    }
    const auto second = std::min(path.find('/', first + 1), end);
    return {path.substr(1, first - 1), path.substr(first + 1, second - first - 1)};
}

std::vector<Candidate> candidates_from(const json& search_result,
                                       const std::string& service,
                                       const std::string& api_version,
                                       bool& other_version) {
    std::vector<Candidate> all;
    other_version = false;
    const auto instances = search_result.find("nfInstances");
    if (instances == search_result.end() || !instances->is_array()) {
        return {};
    }
    for (const auto& profile : *instances) {
        if (!profile.is_object() || text(profile, "nfStatus") != "REGISTERED") {
            continue;
        }
        for (const char* key : {"nfServiceList", "nfServices"}) {
            const auto services = profile.find(key);
            if (services == profile.end() || !services->is_structured()) {
                continue;
            }
            for (const auto& s : *services) {
                if (!s.is_object() || text(s, "serviceName") != service ||
                    text(s, "nfServiceStatus") != "REGISTERED") {
                    continue;
                }
                const auto versions = s.find("versions");
                if (versions == s.end() || !versions->is_array() ||
                    std::none_of(versions->begin(), versions->end(), [&](const json& v) {
                        return v.is_object() && text(v, "apiVersionInUri") == api_version;
                    })) {
                    other_version = true;
                    continue;
                }
                auto root = sbi_core::nrf::service_api_root(profile, s);
                if (!root) {
                    continue;
                }
                std::string group;
                for (const char* info : {"udmInfo", "udrInfo", "ausfInfo", "pcfInfo", "chfInfo"}) {
                    if (const auto i = profile.find(info); i != profile.end() && i->is_object()) {
                        group = text(*i, "groupId");
                    }
                }
                all.push_back(
                    {.api_root = std::move(*root),
                     .nf_instance_id = text(profile, "nfInstanceId"),
                     .service_instance_id = text(s, "serviceInstanceId"),
                     .nf_group_id = std::move(group),
                     .priority = number(s, "priority", number(profile, "priority", 65535)),
                     .load = number(s, "load", number(profile, "load", 0))});
            }
        }
    }
    std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) {
        return std::tie(a.priority, a.load) < std::tie(b.priority, b.load);
    });
    std::vector<Candidate> out;
    for (auto& candidate : all) {
        if (std::none_of(out.begin(), out.end(), [&candidate](const Candidate& other) {
                return other.api_root == candidate.api_root;
            })) { // the same service in both lists of a profile
            out.push_back(std::move(candidate));
        }
    }
    return out;
}

Relay::Relay(Settings settings, Send to_target, Send to_nrf)
    : settings_(std::move(settings)), to_target_(std::move(to_target)), to_nrf_(std::move(to_nrf)) {
}

Response Relay::problem(int status,
                        const std::string& title,
                        const std::string& detail,
                        const std::string& cause) const {
    auto r = sbi_core::http2::problem_response(status, title, detail, cause);
    // 6.10.8.2: who made this error
    r.headers.emplace("server", "SCP-" + settings_.fqdn);
    return r;
}

Response Relay::handle(const Request& request) {
    // A relayed request keeps a thread until it is answered, and the target may need this SCP for
    // that answer: some threads stay free to refuse, or everybody would wait for everybody.
    struct Count {
        std::atomic<std::size_t>& n;
        std::size_t now;
        explicit Count(std::atomic<std::size_t>& counter) : n(counter), now(++counter) {}
        ~Count() { --n; }
        Count(const Count&) = delete;
        Count& operator=(const Count&) = delete;
    } const count(in_flight_);
    if (count.now > settings_.max_in_flight) {
        auto busy = problem(503,
                            "Service Unavailable",
                            "too many requests are under way in this SCP",
                            "NF_CONGESTION");
        busy.headers.emplace("retry-after", "1");
        return busy;
    }
    return forward(request);
}

tl::expected<std::vector<Candidate>, Response>
Relay::discover(const std::map<std::string, std::string>& factors,
                const std::string& path,
                bool from_cache,
                std::string& key) {
    std::string query;
    std::string service;
    for (const auto& [name, value] : factors) {
        // Limits for the one who reads the NRF's answer, which is this SCP (6.10.3.2 NOTE 4).
        if (name == "limit" || name == "max-payload-size" || name == "max-payload-size-ext" ||
            name == "requester-features") {
            continue;
        }
        query +=
            (query.empty() ? "?" : "&") + name + "=" + sbi_core::uri::encode_query_value(value);
        if (name == "service-names") {
            service = value.substr(0, value.find(',')); // the first is the request's (6.10.3.2)
        }
    }
    const auto [path_service, version] = service_and_version(path);
    if (service.empty()) {
        service = path_service;
    }
    key = version + query;
    const auto now = std::chrono::steady_clock::now();
    if (from_cache) {
        const std::lock_guard lock(mutex_);
        if (const auto it = found_.find(key); it != found_.end() && it->second.until > now) {
            return it->second.candidates;
        }
    }
    ClientRequest ask;
    ask.method = "GET";
    ask.url = settings_.nrf_base + "/nnrf-disc/v1/nf-instances" + query;
    const auto said = to_nrf_(ask);
    if (!said.has_value()) {
        return tl::unexpected(problem(504,
                                      "Gateway Timeout",
                                      "no answer from the NRF: " + said.error(),
                                      "NRF_NOT_REACHABLE"));
    }
    const auto body = json::parse(said->body, nullptr, false);
    if (said->status >= 400 && said->status < 500 && said->status != 429) {
        const auto cause = body.is_object() ? text(body, "cause") : std::string{};
        return tl::unexpected(
            problem(static_cast<int>(said->status),
                    "NF discovery refused",
                    "the NRF: " + (body.is_object() ? text(body, "detail") : std::string{}),
                    cause.empty() ? "UNSPECIFIED_MSG_FAILURE" : cause));
    }
    if (said->status != 200 || !body.is_object()) {
        return tl::unexpected(problem(502,
                                      "Bad Gateway",
                                      "the NRF answered " + std::to_string(said->status),
                                      "NF_DISCOVERY_ERROR"));
    }
    bool other_version = false;
    auto candidates = candidates_from(body, service, version, other_version);
    if (candidates.empty()) {
        return tl::unexpected(
            other_version ? problem(400,
                                    "Bad Request",
                                    "nobody has " + service + " in version " + version,
                                    "INVALID_API")
                          : problem(400,
                                    "Bad Request",
                                    "nobody has " + service + " for these discovery factors",
                                    "NF_DISCOVERY_FAILURE"));
    }
    const auto valid = std::max<std::int64_t>(number(body, "validityPeriod", 0), 0);
    const std::lock_guard lock(mutex_);
    if (found_.size() >= kMaxFound) {
        found_.clear();
    }
    found_[key] = {candidates, now + std::chrono::seconds(valid)};
    return candidates;
}

Response Relay::answer(ClientResponse from_target,
                       const std::string& api_root,
                       const Candidate* selected) const {
    Response out;
    out.status = static_cast<int>(from_target.status);
    out.body = std::move(from_target.body);
    std::string via;
    bool has_location = false;
    bool has_producer = false;
    for (auto& [name, value] : from_target.headers) {
        const auto n = lower(name);
        if (hop_by_hop(n)) {
            continue;
        }
        if (n == "via") {
            via += value + ", ";
            continue;
        }
        if (n == "location") {
            has_location = true;
            if (value.starts_with('/')) { // 6.10.4: relative to the URI that the target got
                value = authority_of(api_root) + value;
            }
        }
        has_producer = has_producer || n == kProducer;
        out.headers.emplace(n, std::move(value));
    }
    out.headers.emplace("via", via + "2.0 SCP-" + settings_.fqdn);
    if (out.status / 100 == 2) {
        if (!has_location && !out.headers.contains(kTarget)) {
            out.headers.emplace(kTarget, api_root); // 6.10.4
        }
        if (selected != nullptr && !has_producer) { // 6.10.3.4
            out.headers.emplace(kProducer,
                                "nfinst=" + selected->nf_instance_id +
                                    (selected->service_instance_id.empty()
                                         ? ""
                                         : "; nfservinst=" + selected->service_instance_id));
            if (!selected->nf_group_id.empty()) {
                out.headers.emplace("3gpp-sbi-target-nf-group-id", selected->nf_group_id);
            }
        }
    }
    return out;
}

Response Relay::forward(const Request& request) {
    ClientRequest out;
    out.method = request.method;
    out.body = request.body;
    std::map<std::string, std::string> factors;
    std::string via;
    std::string target;
    for (const auto& [name, value] : request.headers) {
        const auto n = lower(name);
        if (hop_by_hop(n) || n == kScope) {
            continue;
        }
        if (n.starts_with(kDiscoveryPrefix)) {
            factors.emplace(n.substr(std::string(kDiscoveryPrefix).size()), value);
        } else if (n == kTarget) {
            target = value;
        } else if (n == "via") {
            via += value + ", ";
        } else {
            out.headers.emplace(n, value);
        }
    }
    const auto me = "SCP-" + settings_.fqdn;
    // 6.10.10.3. With the separator after it: "SCP-a.example" is not "SCP-a.example.org".
    if ((lower(via)).find(" " + lower(me) + ",") != std::string::npos) {
        return problem(
            400, "Bad Request", "this SCP has forwarded this request already", "MSG_LOOP_DETECTED");
    }
    out.headers.emplace("via", via + "2.0 " + me);
    while (target.ends_with('/')) {
        target.pop_back();
    }
    if (target.empty() && factors.empty()) {
        return problem(400,
                       "Bad Request",
                       "neither 3gpp-Sbi-Target-apiRoot nor 3gpp-Sbi-Discovery-* headers",
                       "MANDATORY_IE_MISSING");
    }
    if (!target.empty() && !target.starts_with("https://")) {
        return problem(400,
                       "Bad Request",
                       "3gpp-Sbi-Target-apiRoot is no https apiRoot",
                       "MANDATORY_IE_INCORRECT");
    }
    const auto path = without_cache_key(request.path);

    std::string last_error;
    if (!target.empty()) {
        out.url = target + path;
        auto said = to_target_(out);
        if (said.has_value()) {
            return answer(std::move(*said), target, nullptr);
        }
        last_error = said.error();
        spdlog::warn("scp: {} {} not delivered: {}", out.method, out.url, last_error);
        // Only what the target cannot have got goes to another one.
        if (factors.empty() || !sbi_core::http2::Client::never_sent(last_error)) {
            return problem(
                504, "Gateway Timeout", target + ": " + last_error, "TARGET_NF_NOT_REACHABLE");
        }
    }
    // What was found earlier first; if nobody of them is there any more, once more from the NRF.
    std::string key;
    for (const bool from_cache : {true, false}) {
        auto found = discover(factors, path, from_cache, key);
        if (!found) {
            return std::move(found.error());
        }
        // The best ones take turns; the others are for when none of them is reachable.
        const auto best = std::find_if(found->begin(), found->end(), [&](const Candidate& c) {
            return c.priority != found->front().priority || c.load != found->front().load;
        });
        std::rotate(found->begin(),
                    found->begin() + static_cast<std::ptrdiff_t>(
                                         turn_++ % static_cast<std::size_t>(best - found->begin())),
                    best);
        for (const auto& candidate : *found) {
            if (candidate.api_root == target) {
                continue;
            }
            out.url = candidate.api_root + path;
            auto said = to_target_(out);
            if (said.has_value()) {
                spdlog::debug("scp: {} {} selected", out.method, out.url);
                return answer(std::move(*said), candidate.api_root, &candidate);
            }
            last_error = said.error();
            spdlog::warn("scp: {} {} not delivered: {}", out.method, out.url, last_error);
            if (!sbi_core::http2::Client::never_sent(last_error)) {
                return problem(504,
                               "Gateway Timeout",
                               candidate.api_root + ": " + last_error,
                               "TARGET_NF_NOT_REACHABLE");
            }
        }
        const std::lock_guard lock(mutex_);
        found_.erase(key);
    }
    return problem(
        504, "Gateway Timeout", "nobody was reachable: " + last_error, "TARGET_NF_NOT_REACHABLE");
}

} // namespace scp
