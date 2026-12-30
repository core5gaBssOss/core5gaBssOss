#include "capif_aef/exposer.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <utility>

namespace capif {

namespace {

namespace http2 = sbi_core::http2;
using nlohmann::json;
using sbi_core::http2::problem_response;

constexpr const char* kSecurity = "/aef-security/v1";
// How long what the CAPIF core function said of an API invoker holds. A revocation comes at once
// (AEF_Security_API); this is for one that did not arrive.
constexpr std::chrono::seconds kKnownFor{60};
constexpr std::size_t kMaxKnown = 100000;
constexpr std::size_t kLogsPerRequest = 200;

struct Free {
    void operator()(BIO* p) const { BIO_free(p); }
    void operator()(X509* p) const { X509_free(p); }
};

// The common names of the certificates in the file.
std::set<std::string> common_names_of(const std::string& cert_file) {
    std::ifstream in(cert_file);
    const std::string pem{std::istreambuf_iterator<char>(in), {}};
    const std::unique_ptr<BIO, Free> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    std::set<std::string> out;
    while (true) {
        const std::unique_ptr<X509, Free> cert(
            PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr));
        if (!cert) {
            return out;
        }
        std::array<char, 256> cn{};
        const int n = X509_NAME_get_text_by_NID(X509_get_subject_name(cert.get()),
                                                NID_commonName,
                                                cn.data(),
                                                static_cast<int>(cn.size()));
        if (n > 0) {
            out.emplace(cn.data(), static_cast<std::size_t>(n));
        }
    }
}

std::string sha256(const std::string& text) {
    std::array<unsigned char, 32> hash{};
    unsigned int n = 0;
    if (EVP_Digest(text.data(), text.size(), hash.data(), &n, EVP_sha256(), nullptr) != 1) {
        throw std::runtime_error("capif: SHA-256 failed");
    }
    static constexpr const char* kHex = "0123456789abcdef";
    std::string out;
    for (const auto b : hash) {
        out += kHex[b >> 4U];
        out += kHex[b & 0xFU];
    }
    return out;
}

std::int64_t now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string random_name() {
    std::array<unsigned char, 16> raw{};
    if (RAND_bytes(raw.data(), static_cast<int>(raw.size())) != 1) {
        throw std::runtime_error("capif: no random numbers");
    }
    static constexpr const char* kHex = "0123456789abcdef";
    std::string out;
    for (const auto b : raw) {
        out += kHex[b >> 4U];
        out += kHex[b & 0xFU];
    }
    return out;
}

// "/3gpp-nidd/v1/{scsAsId}/x" -> "3gpp-nidd", "v1", "/{scsAsId}/x"
struct Parts {
    std::string api;
    std::string version;
    std::string rest;
};
Parts parts_of(const std::string& path) {
    const auto p = path.substr(0, path.find('?'));
    Parts out;
    const auto a = p.find('/', 1);
    if (p.empty() || p.front() != '/' || a == std::string::npos) {
        out.api = p.empty() ? p : p.substr(1);
        return out;
    }
    out.api = p.substr(1, a - 1);
    const auto b = p.find('/', a + 1);
    out.version = p.substr(a + 1, b == std::string::npos ? b : b - a - 1);
    out.rest = b == std::string::npos ? "" : p.substr(b);
    return out;
}

// Operation of TS 29.222 table 8.2.4.3.7-1.
bool is_operation(const std::string& method) {
    static const std::set<std::string> kAll{"GET", "POST", "PUT", "PATCH", "DELETE"};
    return kAll.contains(method);
}

// "https://host:port/prefix" -> host, port
std::pair<std::string, std::uint16_t> address_of(const std::string& url) {
    auto rest = url.substr(url.find("://") == std::string::npos ? 0 : url.find("://") + 3);
    rest = rest.substr(0, rest.find('/'));
    const auto colon = rest.rfind(':');
    const auto bracket = rest.rfind(']');
    if (colon == std::string::npos || (bracket != std::string::npos && colon < bracket)) {
        return {rest, 443};
    }
    return {rest.substr(0, colon), static_cast<std::uint16_t>(std::stoul(rest.substr(colon + 1)))};
}

// The identifiers of phones in a request body: TS 29.122 "msisdn", "externalId" and TS 29.571
// "gpsi", at any depth, as a GPSI.
void phones_in(const json& value, std::set<std::string>& out, int depth = 0) {
    if (depth > 8 || !value.is_structured()) {
        return;
    }
    for (const auto& item : value.items()) {
        const auto& v = item.value();
        if (v.is_string() && value.is_object()) {
            const auto text = v.get<std::string>();
            if (item.key() == "msisdn") {
                out.insert("msisdn-" + text);
            } else if (item.key() == "externalId") {
                out.insert("extid-" + text);
            } else if (item.key() == "gpsi") {
                out.insert(text);
            }
        } else {
            phones_in(v, out, depth + 1);
        }
    }
}

} // namespace

tl::expected<ExposerSettings, std::string> parse_exposer(const json& setting,
                                                         const std::string& certs_dir) {
    ExposerSettings out;
    if (setting.is_null()) {
        return out;
    }
    static const std::set<std::string> kKnownKeys{"enabled",
                                                  "ccf_base_url",
                                                  "credential_file",
                                                  "state_dir",
                                                  "ccf_ca_cert_file",
                                                  "trust_bundle",
                                                  "token_public_key",
                                                  "callback_base_url",
                                                  "api_host",
                                                  "api_port",
                                                  "apis",
                                                  "resource_owner_apis",
                                                  "categories",
                                                  "shareable",
                                                  "share_with",
                                                  "refresh_seconds",
                                                  "log_interval_ms",
                                                  "max_logs"};
    if (!setting.is_object()) {
        return tl::unexpected(std::string("must be an object"));
    }
    for (const auto& [key, value] : setting.items()) {
        if (!kKnownKeys.contains(key)) {
            return tl::unexpected("unknown setting " + key);
        }
    }
    const auto in_certs = [&certs_dir](const std::string& p) {
        return p.empty() || p.front() == '/' ? p : certs_dir + "/" + p;
    };
    try {
        out.enabled = setting.value("enabled", false);
        out.ccf_base_url = setting.value("ccf_base_url", "");
        out.credential_file = in_certs(setting.value("credential_file", ""));
        out.state_dir = in_certs(setting.value("state_dir", ""));
        out.trust_bundle = in_certs(setting.value("trust_bundle", ""));
        out.ccf_ca_cert_file = in_certs(setting.value("ccf_ca_cert_file", ""));
        out.token_public_key = in_certs(setting.value("token_public_key", ""));
        out.callback_base_url = setting.value("callback_base_url", "");
        out.api_host = setting.value("api_host", "");
        out.api_port = setting.value("api_port", std::uint16_t{0});
        out.apis = setting.value("apis", std::set<std::string>{});
        out.resource_owner_apis = setting.value("resource_owner_apis", std::set<std::string>{});
        out.categories = setting.value("categories", std::map<std::string, std::string>{});
        out.shareable = setting.value("shareable", false);
        out.share_with = setting.value("share_with", std::vector<std::string>{});
        out.refresh = std::chrono::seconds(setting.value("refresh_seconds", 60));
        out.log_interval = std::chrono::milliseconds(setting.value("log_interval_ms", 5000));
        out.max_logs = setting.value("max_logs", std::size_t{100000});
    } catch (const json::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    if (!out.enabled) {
        return out;
    }
    for (const auto& [name, text] : {std::pair{"ccf_base_url", &out.ccf_base_url},
                                     std::pair{"credential_file", &out.credential_file},
                                     std::pair{"state_dir", &out.state_dir},
                                     std::pair{"ccf_ca_cert_file", &out.ccf_ca_cert_file},
                                     std::pair{"trust_bundle", &out.trust_bundle},
                                     std::pair{"token_public_key", &out.token_public_key},
                                     std::pair{"callback_base_url", &out.callback_base_url}}) {
        if (text->empty()) {
            return tl::unexpected(std::string(name) + " is needed");
        }
    }
    for (const auto* url : {&out.ccf_base_url, &out.callback_base_url}) {
        if (!url->starts_with("https://") || url->ends_with('/')) {
            return tl::unexpected(*url + " is not an https URL without a slash at its end");
        }
    }
    if (out.refresh.count() < 1 || out.log_interval.count() < 100 || out.max_logs < 1) {
        return tl::unexpected(std::string("refresh_seconds, log_interval_ms (at least 100) and "
                                          "max_logs shall be more than zero"));
    }
    return out;
}

Exposer::Exposer(ExposerSettings settings,
                 std::string nf_name,
                 std::vector<std::string> prefixes,
                 const http2::TlsConfig& nf_tls)
    : settings_(std::move(settings)), nf_name_(std::move(nf_name)), prefixes_(std::move(prefixes)),
      ccf_ca_names_(common_names_of(settings_.ccf_ca_cert_file)),
      // Not to be guessed: a notification carries no token (TS 29.222 table 7.6-1).
      callback_path_("/capif-callback/" + random_name()),
      domain_(
          settings_.ccf_base_url, settings_.credential_file, settings_.state_dir, nf_name_, nf_tls),
      tokens_(settings_.token_public_key, sbi_core::jwt::Verifier::kAnyIssuer) {
    if (ccf_ca_names_.empty()) {
        throw std::runtime_error("capif: no certificate with a common name in " +
                                 settings_.ccf_ca_cert_file);
    }
    std::ifstream in(domain_.state_dir() / "invocations.json");
    const auto totals = json::parse(in, nullptr, false);
    if (totals.is_array()) {
        gate_.restore(totals);
    }
    std::ifstream revoked(domain_.state_dir() / "revoked-tokens.json");
    const auto tokens = json::parse(revoked, nullptr, false);
    if (tokens.is_object()) {
        revoked_tokens_ = tokens.get<std::map<std::string, std::int64_t>>();
    }
}

Exposer::~Exposer() {
    stop();
}

void Exposer::stop() {
    thread_.request_stop();
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool Exposer::is_api_invoker(const http2::Request& req) const {
    return ccf_ca_names_.contains(req.peer_cert_issuer_cn);
}

// ---- Authentication and authorization ----------------------------------------------------------

std::optional<Exposer::Known> Exposer::known(const std::string& invoker_id) {
    const auto now = std::chrono::steady_clock::now();
    std::optional<Known> old;
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = known_.find(invoker_id); it != known_.end()) {
            if (now < it->second.until) {
                return it->second;
            }
            old = it->second;
        }
    }
    // Obtain_API_Invoker_Info (TS 29.222 5.6.2.4)
    const auto answer = domain_.send(Role::Exposing,
                                     "GET",
                                     "/capif-security/v1/trustedInvokers/" + invoker_id +
                                         "?authorizationInfo=true");
    Known fresh;
    fresh.until = now + kKnownFor;
    if (answer && answer->status == 200) {
        const auto body = json::parse(answer->body, nullptr, false);
        const auto aef = domain_.id(Role::Exposing);
        for (const auto& info : body.value("securityInfo", json::array())) {
            const auto scope = parse_scope(info.value("authorizationInfo", ""));
            const auto mine = scope ? scope->find(aef) : Scope::const_iterator{};
            if (scope && mine != scope->end()) {
                fresh.apis.insert(mine->second.begin(), mine->second.end());
                if (info.value("selSecurityMethod", "") == "PKI") {
                    for (const auto& [name, levels] : mine->second) {
                        fresh.by_certificate.insert(name);
                    }
                }
            }
        }
        fresh.good = true;
    } else if (!answer || answer->status != 404) {
        spdlog::warn("capif: the CAPIF core function did not tell about {}: {}",
                     invoker_id,
                     answer ? "status " + std::to_string(answer->status) : answer.error());
        return old; // what it said before, while it does not answer
    }
    const std::lock_guard lock(mutex_);
    if (known_.size() >= kMaxKnown) {
        std::erase_if(known_, [now](const auto& k) { return k.second.until <= now; });
    }
    if (known_.size() < kMaxKnown) {
        known_[invoker_id] = fresh;
    }
    return fresh;
}

std::optional<http2::Authorization> Exposer::authorize(const http2::Request& req) {
    if (!is_api_invoker(req)) {
        return std::nullopt; // an NF or an AF with a token of the NRF
    }
    const auto& caller = req.peer_cert_cn;
    const auto reject = [&req](int status, std::string_view error, std::string detail) {
        return http2::Authorization(
            http2::challenge_response(status, req, error, std::move(detail)));
    };
    const auto api = parts_of(req.path).api;
    const auto aef = domain_.id(Role::Exposing);
    {
        const std::lock_guard lock(mutex_);
        if (!apis_.contains(api)) {
            return reject(403, "insufficient_scope", "not a service API of CAPIF");
        }
    }
    std::string owner;
    std::optional<Levels> levels;
    if (req.headers.contains("authorization")) {
        // TLS with OAuth token, TS 33.122 6.5.2.3 step 7.
        const auto token = http2::bearer_token(req);
        const auto t = token ? tokens_.verify(*token) : sbi_core::jwt::VerifyResult{};
        if (!t.valid || !t.claims.contains("exp")) {
            return reject(401, "invalid_token", "the access token failed verification");
        }
        {
            const std::lock_guard lock(mutex_);
            if (!revoked_tokens_.empty() && revoked_tokens_.contains(sha256(*token))) {
                return reject(401, "invalid_token", "the access token is revoked");
            }
        }
        if (t.claims.value("client_id", "") != caller || t.claims.value("iss", "") != caller) {
            return reject(401, "invalid_token", "the access token is another API invoker's");
        }
        const auto scope = parse_scope(t.scope);
        const auto here = scope ? scope->find(aef) : Scope::const_iterator{};
        if (!scope || here == scope->end() || !here->second.contains(api)) {
            return reject(403, "insufficient_scope", "the access token does not cover this API");
        }
        levels = here->second.at(api);
        if (t.claims.contains("resOwnerId")) {
            owner = t.claims.at("resOwnerId").value("gpsi", "");
            if (owner.empty()) {
                return reject(401, "invalid_token", "a resource owner without an identifier");
            }
        }
    }
    // Without a token: by the certificate alone, "Using PKI" (6.5.2.2). Either way, what the CAPIF
    // core function allows now counts: a revoked token is not good until it ends.
    const auto who = known(caller);
    if (!who) {
        auto r = problem_response(503,
                                  "Service Unavailable",
                                  "the CAPIF core function cannot be asked about the API invoker",
                                  "NF_CONGESTION");
        r.headers.emplace("retry-after", "5");
        return http2::Authorization(std::move(r));
    }
    const auto now = who->apis.find(api);
    if (!who->good || now == who->apis.end()) {
        return reject(levels ? 401 : 403,
                      levels ? "invalid_token" : "insufficient_scope",
                      "the API invoker is not authorized for this service API, or not any more");
    }
    // The method selected in the negotiation is the one to use (TS 33.122 6.5.2.1).
    if (!levels && !who->by_certificate.contains(api)) {
        return reject(401, "invalid_token", "an access token of the CAPIF core function is needed");
    }
    if (!level_allows(levels.value_or(Levels{}), req.method, req.path) ||
        !level_allows(now->second, req.method, req.path)) {
        return reject(403, "insufficient_scope", "not this resource or this operation");
    }
    http2::Authorization out(std::nullopt, caller);
    out.owner = std::move(owner);
    return out;
}

// ---- Invocations -------------------------------------------------------------------------------

std::optional<http2::Response> Exposer::refused_by_policy(const http2::Request& req,
                                                          const std::string& api_name) {
    const auto& invoker = req.peer_cert_cn;
    const auto policy = [&]() -> tl::expected<std::optional<sbi_gen::ApiInvokerPolicy>, bool> {
        const std::lock_guard lock(mutex_);
        const auto& policies = apis_.at(api_name).policies;
        if (!policies) {
            return tl::unexpected(false);
        }
        const auto p = std::ranges::find_if(
            *policies, [&invoker](const auto& one) { return one.apiInvokerId == invoker; });
        return p == policies->end() ? std::nullopt : std::optional(*p);
    };
    auto mine = policy();
    if (!mine || !*mine) {
        // The API invoker may be newer than the list.
        if (const auto done = refresh_policies(); !done) {
            spdlog::warn("capif: {}", done.error());
        }
        mine = policy();
    }
    if (!mine) {
        auto r = problem_response(
            503, "Service Unavailable", "the access control policy is not known", "NF_CONGESTION");
        r.headers.emplace("retry-after", "5");
        return r;
    }
    if (!*mine) {
        return std::nullopt;
    }
    const auto why = gate_.admit(**mine, invoker, api_name, Clock::now());
    if (!why) {
        return std::nullopt;
    }
    // TS 29.222 gives no cause for these; the statuses are of TS 29.122 table 5.2.6-1.
    switch (*why) {
        case Refusal::TooFast: {
            auto r = problem_response(
                429, "Too Many Requests", "more calls a second than are allowed", std::nullopt);
            r.headers.emplace("retry-after", "1");
            return r;
        }
        case Refusal::TooMany: {
            const std::lock_guard lock(mutex_);
            overused_.emplace(invoker, api_name);
            more_.notify_all();
            return problem_response(
                403, "Forbidden", "all calls that were allowed are made", std::nullopt);
        }
        case Refusal::NotNow:
            break;
    }
    return problem_response(403, "Forbidden", "not at this time", std::nullopt);
}

// TS 33.122 6.5.3.1: "AEF shall do the authorization check of the API invocation request for
// accessing the resources of the resource owner".
std::optional<http2::Response> Exposer::refused_by_owner(const http2::Request& req,
                                                         const std::string& api_name) const {
    if (req.token_owner.empty()) {
        if (!settings_.resource_owner_apis.contains(api_name)) {
            return std::nullopt;
        }
        // TS 23.222 table 8.16.2.2-1
        return http2::challenge_response(
            403,
            req,
            "insufficient_scope",
            "authorization information with resource owner is required");
    }
    std::set<std::string> phones;
    if (!req.body.empty()) {
        phones_in(json::parse(req.body, nullptr, false), phones);
    }
    const auto [from, to] = req.query_params.equal_range("gpsi");
    for (auto it = from; it != to; ++it) {
        phones.insert(it->second);
    }
    if (std::ranges::all_of(phones, [&req](const auto& p) { return p == req.token_owner; })) {
        return std::nullopt;
    }
    return http2::challenge_response(
        403, req, "insufficient_scope", "the request is about another than the resource owner");
}

http2::Response Exposer::on_request(const http2::Request& req,
                                    const std::string& route,
                                    const http2::Handler& handler) {
    if (!is_api_invoker(req) || route.starts_with(kSecurity)) {
        return handler(req);
    }
    const auto api = parts_of(route).api;
    {
        // Its certificate opens the connection, which other routes than the service APIs share:
        // some of those take a call without a token (notifications).
        const std::lock_guard lock(mutex_);
        if (!apis_.contains(api)) {
            return problem_response(403, "Forbidden", "not a service API of CAPIF", std::nullopt);
        }
    }
    const auto at = Clock::now();
    auto refused = refused_by_owner(req, api);
    if (!refused) {
        refused = refused_by_policy(req, api);
    }
    auto answer = refused ? std::move(*refused) : handler(req);
    log(req,
        route,
        answer.status,
        at,
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - at));
    return answer;
}

void Exposer::log(const http2::Request& req,
                  const std::string& route,
                  int status,
                  Clock::time_point at,
                  std::chrono::milliseconds took) {
    const auto p = parts_of(route);
    const std::lock_guard lock(mutex_);
    const auto& api = apis_.at(p.api);
    // Log of TS 29.222 table 8.7.4.2.3-1. Not the parameters: they name people.
    json entry{{"apiId", api.id},
               {"apiName", api.name},
               {"apiVersion", api.version},
               {"resourceName", p.rest.empty() ? "/" : p.rest},
               {"uri", req.path.substr(0, req.path.find('?'))},
               {"protocol", "HTTP_2"},
               {"operation", req.method},
               {"result", std::to_string(status)},
               {"invocationTime", sbi_core::format_rfc3339(at)},
               {"invocationLatency", std::max<std::int64_t>(took.count(), 0)}};
    if (logs_.size() >= settings_.max_logs) {
        logs_.pop_front();
        if (!log_dropped_) {
            log_dropped_ = true;
            spdlog::error("capif: {} calls are not logged at the CAPIF core function yet: the "
                          "oldest are lost",
                          settings_.max_logs);
        }
    }
    logs_.emplace_back(req.peer_cert_cn, std::move(entry));
}

// ---- What the CAPIF core function and API invokers call ----------------------------------------

void Exposer::start(http2::Server& server) {
    for (const auto& [method, pattern] : server.route_patterns()) {
        const auto p = parts_of(pattern);
        if (std::ranges::none_of(prefixes_,
                                 [&pattern](const auto& f) { return pattern.starts_with(f); }) ||
            p.version.empty() || !is_operation(method) ||
            p.api.ends_with("-callback") || // where other NFs send this one's notifications
            (!settings_.apis.empty() && !settings_.apis.contains(p.api))) {
            continue;
        }
        auto& api = apis_[p.api];
        api.name = p.api;
        api.version = p.version;
        api.resources[p.rest.empty() ? "/" : p.rest].insert(method);
    }
    for (const auto& name : settings_.apis) {
        if (!apis_.contains(name)) {
            throw std::runtime_error("capif: apis: " + name + " is not an API of this NF");
        }
    }

    // Initiate_Authentication (TS 29.222 5.7A.2.2): the API invoker is about to call.
    server.add_route(
        "POST",
        std::string(kSecurity) + "/check-authentication",
        [this](const http2::Request& req) {
            const auto body = json::parse(req.body, nullptr, false);
            if (!body.is_object() || !body.contains("apiInvokerId") ||
                !body.at("apiInvokerId").is_string() || !body.contains("supportedFeatures")) {
                return problem_response(400,
                                        "Bad Request",
                                        "apiInvokerId and supportedFeatures are needed",
                                        "MANDATORY_IE_MISSING");
            }
            const auto id = body.at("apiInvokerId").get<std::string>();
            if (!is_api_invoker(req) || req.peer_cert_cn != id) {
                return problem_response(
                    403, "Forbidden", "not the API invoker of the certificate", std::nullopt);
            }
            {
                const std::lock_guard lock(mutex_);
                known_.erase(id);
            }
            const auto who = known(id);
            if (!who) {
                return problem_response(503,
                                        "Service Unavailable",
                                        "the CAPIF core function cannot be asked",
                                        "NF_CONGESTION");
            }
            if (!who->good) {
                return problem_response(404,
                                        "Not Found",
                                        "no security context of the API invoker at this AEF",
                                        std::nullopt);
            }
            return http2::Response::json(200, json{{"supportedFeatures", "0"}}.dump());
        },
        http2::RouteAuth::None);

    // Revoke_Authorization (5.7A.2.3), by the CAPIF core function: its certificate is an NF's.
    server.add_route(
        "POST",
        std::string(kSecurity) + "/revoke-authorization",
        [this](const http2::Request& req) {
            const auto body = json::parse(req.body, nullptr, false);
            if (is_api_invoker(req)) {
                return problem_response(403, "Forbidden", "not an API invoker's", std::nullopt);
            }
            const auto info = body.is_object() ? body.value("revokeInfo", json()) : json();
            if (!info.is_object() || !info.contains("apiInvokerId") ||
                !info.at("apiInvokerId").is_string() || !body.contains("supportedFeatures")) {
                return problem_response(400,
                                        "Bad Request",
                                        "revokeInfo and supportedFeatures are needed",
                                        "MANDATORY_IE_MISSING");
            }
            const auto id = info.at("apiInvokerId").get<std::string>();
            {
                // Asked anew at its next call: the CAPIF core function decides, not this message.
                const std::lock_guard lock(mutex_);
                known_.erase(id);
            }
            if (const auto token = info.value("accessToken", ""); !token.empty()) {
                const auto t = tokens_.verify(token);
                if (t.valid && t.claims.contains("exp")) {
                    const std::lock_guard lock(mutex_);
                    std::erase_if(revoked_tokens_, [now = now_seconds()](const auto& one) {
                        return one.second <= now;
                    });
                    revoked_tokens_[sha256(token)] = t.claims.at("exp").get<std::int64_t>();
                    if (const auto done = write_private(domain_.state_dir() / "revoked-tokens.json",
                                                        json(revoked_tokens_).dump());
                        !done) {
                        spdlog::error("capif: {}", done.error());
                    }
                }
            }
            spdlog::info("capif: the authorization of {} is revoked", id);
            return http2::Response::json(200, json{{"supportedFeatures", "0"}}.dump());
        },
        http2::RouteAuth::None);

    server.add_route(
        "POST",
        callback_path_,
        [this](const http2::Request& req) {
            on_event(json::parse(req.body, nullptr, false));
            http2::Response r;
            r.status = 204;
            return r;
        },
        http2::RouteAuth::None);

    server.set_interceptor(
        [this](const http2::Request& req, const std::string& route, const http2::Handler& handler) {
            return on_request(req, route, handler);
        });
    thread_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

void Exposer::on_event(const json& notification) {
    const auto event = notification.is_object() ? notification.value("events", "") : "";
    const std::lock_guard lock(mutex_);
    if (event == "ACCESS_CONTROL_POLICY_UPDATE") {
        policies_changed_ = true;
        more_.notify_all();
    } else if (event == "API_INVOKER_OFFBOARDED" || event == "API_INVOKER_AUTHORIZATION_REVOKED") {
        const auto detail = notification.value("eventDetail", json::object());
        for (const auto& id : detail.value("apiInvokerIds", std::vector<std::string>{})) {
            known_.erase(id);
            if (event == "API_INVOKER_OFFBOARDED") {
                gate_.forget(id);
            }
        }
    }
}

// ---- The API provider domain at the CAPIF core function ----------------------------------------

json Exposer::description(const Api& api) const {
    auto [host, port] = address_of(settings_.callback_base_url);
    host = settings_.api_host.empty() ? host : settings_.api_host;
    port = settings_.api_port == 0 ? port : settings_.api_port;
    json at{{"port", port}, {"securityMethods", {"OAUTH", "PKI"}}};
    if (host.starts_with('[')) {
        at["ipv6Addr"] = host.substr(1, host.size() - 2);
    } else if (host.find_first_not_of("0123456789.") == std::string::npos) {
        at["ipv4Addr"] = host;
    } else {
        at["fqdn"] = host;
    }
    auto resources = json::array();
    for (const auto& [uri, methods] : api.resources) {
        resources.push_back({{"resourceName", uri},
                             {"commType", "REQUEST_RESPONSE"},
                             {"uri", uri},
                             {"operations", methods}});
    }
    json profile{
        {"aefId", domain_.id(Role::Exposing)},
        {"versions", json::array({{{"apiVersion", api.version}, {"resources", resources}}})},
        {"protocol", "HTTP_2"},
        {"dataFormat", "JSON"},
        {"securityMethods", {"OAUTH", "PKI"}},
        {"interfaceDescriptions", json::array({at})}};
    if (settings_.resource_owner_apis.contains(api.name)) {
        profile["grantTypes"] = {
            "CLIENT_CREDENTIALS", "AUTHORIZATION_CODE", "AUTHORIZATION_CODE_WITH_PKCE"};
    }
    json out{{"apiName", api.name},
             {"aefProfiles", json::array({profile})},
             {"description", nf_name_},
             {"supportedFeatures", "80"}, // RNAA: "grantTypes"
             {"shareableInfo", {{"isShareable", settings_.shareable}}}};
    if (!settings_.share_with.empty()) {
        out["shareableInfo"]["capifProvDoms"] = settings_.share_with;
    }
    if (const auto c = settings_.categories.find(api.name); c != settings_.categories.end()) {
        out["serviceAPICategory"] = c->second;
    }
    return out;
}

tl::expected<void, std::string> Exposer::publish() {
    const auto path = "/published-apis/v1/" + domain_.id(Role::Publishing) + "/service-apis";
    const auto there = domain_.send(Role::Publishing, "GET", path);
    if (!there) {
        return tl::unexpected("the published APIs: " + there.error());
    }
    if (there->status == 403 || there->status == 404) {
        domain_.forget();
        return tl::unexpected(std::string("the CAPIF core function does not know this API "
                                          "provider domain any more: it registers anew"));
    }
    if (there->status != 200) {
        return tl::unexpected("the published APIs: status " + std::to_string(there->status));
    }
    const auto published = json::parse(there->body, nullptr, false);
    std::map<std::string, Api> wanted;
    {
        const std::lock_guard lock(mutex_);
        wanted = apis_;
    }
    std::set<std::string> done;
    for (const auto& one : published) {
        const auto name = one.value("apiName", "");
        const auto id = one.value("apiId", "");
        const auto api = wanted.find(name);
        if (api == wanted.end() || done.contains(name)) {
            if (const auto r = domain_.send(Role::Publishing, "DELETE", path + "/" + id);
                !r || r->status != 204) {
                return tl::unexpected("the API " + name + " cannot be unpublished");
            }
            continue;
        }
        auto now = description(api->second);
        now["apiId"] = id;
        // What it has beside is the CAPIF core function's own.
        const bool same = std::ranges::all_of(now.items(), [&one](const auto& m) {
            return m.key() == "supportedFeatures" || one.value(m.key(), json()) == m.value();
        });
        if (!same) {
            const auto r = domain_.send(Role::Publishing, "PUT", path + "/" + id, now);
            if (!r || r->status != 200) {
                return tl::unexpected("the API " + name + " cannot be updated: " +
                                      (r ? std::to_string(r->status) + " " + r->body : r.error()));
            }
        }
        api->second.id = id;
        done.insert(name);
    }
    for (auto& [name, api] : wanted) {
        if (done.contains(name)) {
            continue;
        }
        const auto r = domain_.send(Role::Publishing, "POST", path, description(api));
        if (!r || r->status != 201) {
            return tl::unexpected("the API " + name + " cannot be published: " +
                                  (r ? std::to_string(r->status) + " " + r->body : r.error()));
        }
        api.id = json::parse(r->body).at("apiId").get<std::string>();
    }
    const std::lock_guard lock(mutex_);
    for (auto& [name, api] : apis_) {
        api.id = wanted.at(name).id;
    }
    return {};
}

tl::expected<void, std::string> Exposer::subscribe() {
    const auto path = "/capif-events/v1/" + domain_.id(Role::Exposing) + "/subscriptions";
    // The one of the last run points at a path that is gone.
    std::ifstream in(domain_.state_dir() / "subscription");
    std::string last;
    std::getline(in, last);
    if (last.starts_with(path + "/")) {
        static_cast<void>(domain_.send(Role::Exposing, "DELETE", last));
    }
    const auto r =
        domain_.send(Role::Exposing,
                     "POST",
                     path,
                     json{{"events",
                           {"ACCESS_CONTROL_POLICY_UPDATE",
                            "API_INVOKER_OFFBOARDED",
                            "API_INVOKER_AUTHORIZATION_REVOKED"}},
                          {"notificationDestination", settings_.callback_base_url + callback_path_},
                          {"supportedFeatures", "4"}}); // Enhanced_event_report
    if (!r || r->status != 201) {
        return tl::unexpected("the subscription to events failed: " +
                              (r ? std::to_string(r->status) + " " + r->body : r.error()));
    }
    if (const auto at = r->headers.find("location"); at != r->headers.end()) {
        const auto from = at->second.find("/capif-events/");
        subscription_ = from == std::string::npos ? "" : at->second.substr(from);
    }
    return write_private(domain_.state_dir() / "subscription", subscription_);
}

tl::expected<void, std::string> Exposer::refresh_policies() {
    std::map<std::string, std::string> ids;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& [name, api] : apis_) {
            ids[name] = api.id;
        }
    }
    const auto aef = domain_.id(Role::Exposing);
    for (const auto& [name, id] : ids) {
        const auto r = domain_.send(Role::Exposing,
                                    "GET",
                                    "/access-control-policy/v1/accessControlPolicyList/" + id +
                                        "?aef-id=" + aef);
        if (!r || r->status != 200) {
            return tl::unexpected("the access control policy of " + name + ": " +
                                  (r ? "status " + std::to_string(r->status) : r.error()));
        }
        const auto list = json::parse(r->body, nullptr, false);
        std::vector<sbi_gen::ApiInvokerPolicy> policies;
        try {
            if (list.contains("apiInvokerPolicies")) {
                list.at("apiInvokerPolicies").get_to(policies);
            }
        } catch (const json::exception& e) {
            return tl::unexpected("the access control policy of " + name + ": " + e.what());
        }
        const std::lock_guard lock(mutex_);
        apis_.at(name).policies = std::move(policies);
    }
    return {};
}

void Exposer::send_logs() {
    while (true) {
        std::map<std::string, json> by_invoker;
        std::size_t taken = 0;
        {
            const std::lock_guard lock(mutex_);
            taken = std::min(logs_.size(), kLogsPerRequest);
            for (std::size_t i = 0; i < taken; ++i) {
                auto& [invoker, entry] = logs_[i];
                auto& list = by_invoker[invoker];
                entry["apiId"] = apis_.at(entry.at("apiName").get<std::string>()).id;
                list.push_back(entry);
            }
            logs_.erase(logs_.begin(), logs_.begin() + static_cast<std::ptrdiff_t>(taken));
        }
        if (taken == 0) {
            break;
        }
        const auto aef = domain_.id(Role::Exposing);
        bool kept = false;
        for (const auto& [invoker, entries] : by_invoker) {
            const auto r =
                domain_.send(Role::Exposing,
                             "POST",
                             "/api-invocation-logs/v1/" + aef + "/logs",
                             json{{"aefId", aef}, {"apiInvokerId", invoker}, {"logs", entries}});
            if (r && r->status == 201) {
                continue;
            }
            spdlog::warn("capif: {} log entries of {} were not taken: {}",
                         entries.size(),
                         invoker,
                         r ? "status " + std::to_string(r->status) + " " + r->body : r.error());
            if (r && r->status >= 400 && r->status < 500) {
                continue; // nor will they be the next time
            }
            const std::lock_guard lock(mutex_);
            for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
                logs_.emplace_front(invoker, *it);
            }
            kept = true;
        }
        if (kept) {
            break;
        }
    }
    const std::lock_guard lock(mutex_);
    log_dropped_ = log_dropped_ && !logs_.empty();
}

// The calls that "allowedTotalInvocations" gave are used up: Cause OVERLIMIT_USAGE (TS 29.222
// table 8.5.4.3.3-1).
void Exposer::revoke_overused() {
    std::set<std::pair<std::string, std::string>> now;
    std::map<std::string, std::string> ids;
    {
        const std::lock_guard lock(mutex_);
        now.swap(overused_);
        for (const auto& [name, api] : apis_) {
            ids[name] = api.id;
        }
    }
    for (const auto& [invoker, name] : now) {
        const auto r = domain_.send(Role::Exposing,
                                    "POST",
                                    "/capif-security/v1/trustedInvokers/" + invoker + "/delete",
                                    json{{"apiInvokerId", invoker},
                                         {"aefId", domain_.id(Role::Exposing)},
                                         {"apiIds", json::array({ids.at(name)})},
                                         {"cause", "OVERLIMIT_USAGE"}});
        if (!r || r->status != 204) {
            spdlog::warn("capif: the authorization of {} for {} was not revoked: {}",
                         invoker,
                         name,
                         r ? "status " + std::to_string(r->status) : r.error());
        }
        const std::lock_guard lock(mutex_);
        known_.erase(invoker);
    }
}

tl::expected<void, std::string> Exposer::set_up() {
    if (auto done = domain_.ensure(); !done) {
        return done;
    }
    if (auto done = publish(); !done) {
        return done;
    }
    if (auto done = subscribe(); !done) {
        return done;
    }
    if (auto done = refresh_policies(); !done) {
        return done;
    }
    const std::lock_guard lock(mutex_);
    spdlog::info("capif: {} service APIs of {} are published as {}",
                 apis_.size(),
                 nf_name_,
                 domain_.id(Role::Exposing));
    return {};
}

void Exposer::run(const std::stop_token& stop) {
    bool ready = false;
    auto wait = std::chrono::milliseconds(500);
    auto refresh_at = std::chrono::steady_clock::now();
    json saved = gate_.totals();
    while (!stop.stop_requested()) {
        try {
            if (!ready) {
                if (const auto done = set_up(); done) {
                    ready = true;
                    refresh_at = std::chrono::steady_clock::now() + settings_.refresh;
                } else {
                    spdlog::warn("capif: {}; tried again in {} ms", done.error(), wait.count());
                    std::unique_lock lock(mutex_);
                    more_.wait_for(lock, stop, wait, [] { return false; });
                    wait = std::min(wait * 2, std::chrono::milliseconds(30000));
                    continue;
                }
            }
            wait = std::chrono::milliseconds(500);
            send_logs();
            revoke_overused();
            if (auto totals = gate_.totals(); totals != saved) {
                if (write_private(domain_.state_dir() / "invocations.json", totals.dump())) {
                    saved = std::move(totals);
                }
            }
            bool changed = false;
            {
                const std::lock_guard lock(mutex_);
                changed = std::exchange(policies_changed_, false);
            }
            const auto now = std::chrono::steady_clock::now();
            if (changed || now >= refresh_at) {
                auto done =
                    now >= refresh_at ? domain_.ensure() : tl::expected<void, std::string>{};
                if (done && now >= refresh_at) {
                    done = publish();
                    ready = done.has_value();
                }
                if (done) {
                    done = refresh_policies();
                }
                if (!done) {
                    spdlog::warn("capif: {}", done.error());
                }
                if (now >= refresh_at) {
                    refresh_at = now + settings_.refresh;
                }
            }
        } catch (const std::exception& e) {
            spdlog::error("capif: {}", e.what());
        }
        std::unique_lock lock(mutex_);
        more_.wait_for(lock, stop, settings_.log_interval, [this] {
            return policies_changed_ || !overused_.empty();
        });
    }
    send_logs();
    static_cast<void>(
        write_private(domain_.state_dir() / "invocations.json", gate_.totals().dump()));
}

std::unique_ptr<Exposer> make_exposer(const json& config,
                                      const std::string& certs_dir,
                                      const std::string& nf_name,
                                      std::vector<std::string> prefixes,
                                      http2::TlsConfig& tls) {
    auto setting = config.value("capif", json());
    if (const char* url = std::getenv("CAPIF_CCF_BASE_URL");
        url != nullptr && setting.is_object()) {
        setting["ccf_base_url"] = url;
    }
    if (const char* on = std::getenv("CAPIF_ENABLED"); on != nullptr && setting.is_object()) {
        setting["enabled"] = std::string_view(on) == "true";
    }
    if (const char* dir = std::getenv("CAPIF_STATE_DIR"); dir != nullptr && setting.is_object()) {
        setting["state_dir"] = dir;
    }
    auto settings = parse_exposer(setting, certs_dir);
    if (!settings) {
        throw std::runtime_error(nf_name + ": capif: " + settings.error());
    }
    if (!settings->enabled) {
        return nullptr;
    }
    const auto bundle = settings->trust_bundle;
    auto out = std::make_unique<Exposer>(std::move(*settings), nf_name, std::move(prefixes), tls);
    tls.ca_path = bundle;
    return out;
}

} // namespace capif
