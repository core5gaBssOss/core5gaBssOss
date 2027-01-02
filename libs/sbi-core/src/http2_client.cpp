#include "sbi_core/http2_client.hpp"

#include "sbi_core/alternatives.hpp"
#include "sbi_core/indirect.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <curl/curl.h>
#include <openssl/ssl.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <strings.h>

#include "no_destroy.hpp"

namespace sbi_core::http2 {

namespace {

// ADR-0529: OpenSSL verify callback that defers to TlsConfig::verify, found through the SSL_CTX's
// app data (OpenSSL's callback carries no user pointer of its own).
int extra_verify_callback(int preverified, X509_STORE_CTX* store) {
    const auto* ssl =
        static_cast<SSL*>(X509_STORE_CTX_get_ex_data(store, SSL_get_ex_data_X509_STORE_CTX_idx()));
    const auto* fn = ssl != nullptr
                         ? static_cast<const std::function<bool(bool, X509_STORE_CTX*)>*>(
                               SSL_CTX_get_app_data(SSL_get_SSL_CTX(ssl)))
                         : nullptr;
    if (fn == nullptr || !*fn) {
        return preverified;
    }
    return (*fn)(preverified != 0, store) ? 1 : 0;
}

CURLcode install_extra_verify(CURL*, void* ssl_ctx, void* data) {
    auto* ctx = static_cast<SSL_CTX*>(ssl_ctx);
    SSL_CTX_set_app_data(ctx, data);
    SSL_CTX_set_verify(ctx, SSL_CTX_get_verify_mode(ctx), &extra_verify_callback);
    return CURLE_OK;
}

} // namespace

namespace {

// Upper bound on IDLE handles retained between calls. Concurrency above this still works (checkout
// creates on demand); it just stops the pool retaining more than this many afterwards, so a single
// burst can't leave hundreds of connections parked open for the process's lifetime.
constexpr std::size_t kMaxIdleHandles = 64;

void ensure_curl_global_init() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

std::size_t write_body_callback(char* ptr, std::size_t size, std::size_t nmemb, void* userdata) {
    auto* body = static_cast<std::string*>(userdata);
    body->append(ptr, size * nmemb);
    return size * nmemb;
}

std::size_t write_header_callback(char* ptr, std::size_t size, std::size_t nmemb, void* userdata) {
    auto* headers = static_cast<std::multimap<std::string, std::string>*>(userdata);
    const std::string line(ptr, size * nmemb);
    const auto colon = line.find(':');
    if (colon != std::string::npos) {
        std::string name = line.substr(0, colon);
        std::string value = line.substr(colon + 1);
        const auto trim = [](std::string& s) {
            while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) {
                s.pop_back();
            }
            std::size_t start = s.find_first_not_of(' ');
            s = (start == std::string::npos) ? "" : s.substr(start);
        };
        trim(value);
        headers->emplace(std::move(name), std::move(value));
    }
    return size * nmemb;
}

struct ExportJob {
    CURL* curl;
    const std::vector<std::pair<std::string, std::size_t>>* wanted;
    std::map<std::string, std::vector<std::uint8_t>>* out;
};

int prereq_export_callback(void* clientp,
                           char* /*conn_primary_ip*/,
                           char* /*conn_local_ip*/,
                           int /*primary*/,
                           int /*local*/) {
    auto* job = static_cast<ExportJob*>(clientp);
    curl_tlssessioninfo* info = nullptr;
    if (curl_easy_getinfo(job->curl, CURLINFO_TLS_SSL_PTR, &info) != CURLE_OK || info == nullptr ||
        info->backend != CURLSSLBACKEND_OPENSSL || info->internals == nullptr) {
        return CURL_PREREQFUNC_OK; // no export: the caller sees an empty tls_exports
    }
    auto* ssl = static_cast<SSL*>(info->internals);
    for (const auto& [label, length] : *job->wanted) {
        std::vector<std::uint8_t> bytes(length);
        if (SSL_export_keying_material(
                ssl, bytes.data(), bytes.size(), label.data(), label.size(), nullptr, 0, 1) == 1) {
            (*job->out)[label] = std::move(bytes);
        }
    }
    return CURL_PREREQFUNC_OK;
}

} // namespace

namespace {

long env_ms(const char* name, long fallback) {
    const char* v = std::getenv(name);
    if (v == nullptr || *v == '\0') {
        return fallback;
    }
    char* end = nullptr;
    const long parsed = std::strtol(v, &end, 10);
    return (end != nullptr && *end == '\0' && parsed > 0) ? parsed : fallback;
}

} // namespace

namespace {

// ADR-0948: until when a process that stops waits for its requests, in milliseconds of the steady
// clock. 0: it does not stop.
std::atomic<std::int64_t> requests_end_ms{0};

std::int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// libcurl calls it at least about once a second while a request waits. Not 0: give it up.
int stopping_callback(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto end = requests_end_ms.load();
    return end != 0 && steady_ms() >= end ? 1 : 0;
}

} // namespace

void Client::stop_soon(std::chrono::milliseconds limit) {
    std::int64_t running = 0;
    requests_end_ms.compare_exchange_strong(running, steady_ms() + limit.count());
}

Client::Client(TlsConfig tls)
    : tls_(std::move(tls)), files_(tls_),
      connect_timeout_ms_(env_ms("SBI_CLIENT_CONNECT_TIMEOUT_MS", 5000)),
      total_timeout_ms_(env_ms("SBI_CLIENT_TIMEOUT_MS", 30000)) {
    ensure_curl_global_init();
}

void Client::set_timeouts(std::chrono::milliseconds connect, std::chrono::milliseconds total) {
    connect_timeout_ms_ = static_cast<long>(connect.count());
    total_timeout_ms_ = static_cast<long>(total.count());
}

Client::~Client() {
    // No lock: per the lifetime contract in the header, a Client must outlive every in-flight
    // send() on it, so by here no other thread can be touching idle_.
    for (void* handle : idle_) {
        curl_easy_cleanup(static_cast<CURL*>(handle));
    }
}

Client::HandleLease::~HandleLease() {
    if (handle_ != nullptr) {
        owner_.checkin(handle_, generation_);
    }
}

void* Client::checkout(std::uint64_t generation) {
    std::vector<void*> outdated; // closed after the lock is gone
    const auto close_outdated = [&outdated] {
        for (void* handle : outdated) {
            curl_easy_cleanup(static_cast<CURL*>(handle));
        }
    };
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation > idle_generation_) {
            idle_generation_ = generation;
            outdated.swap(idle_);
        }
        if (!idle_.empty()) {
            void* handle = idle_.back();
            idle_.pop_back();
            return handle;
        }
    }
    close_outdated();
    // Pool empty -- create outside the lock; curl_easy_init can fail (allocation), so the caller
    // still has to handle nullptr rather than assume a handle exists.
    return curl_easy_init();
}

void Client::checkin(void* handle, std::uint64_t generation) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation == idle_generation_ && idle_.size() < kMaxIdleHandles) {
            idle_.push_back(handle);
            return;
        }
    }
    // The TLS files changed meanwhile, or pool at capacity: destroy rather than grow without bound.
    // Only reachable if concurrency genuinely exceeded kMaxIdleHandles, in which case losing this
    // handle's keepalive state is the cheaper outcome.
    curl_easy_cleanup(static_cast<CURL*>(handle));
}

namespace {

// Never destroyed (no_destroy.hpp): a detached NF thread may still send() while the process exits.
std::mutex& default_source_mutex() {
    static detail::NoDestroy<std::mutex> m;
    return m.get();
}

std::shared_ptr<const Client::TokenSourceFn>& default_source_slot() {
    static detail::NoDestroy<std::shared_ptr<const Client::TokenSourceFn>> slot;
    return slot.get();
}

std::shared_ptr<const Client::TokenSourceFn> default_token_source() {
    const std::lock_guard lock(default_source_mutex());
    return default_source_slot();
}

} // namespace

tl::expected<ClientResponse, std::string> Client::send(const ClientRequest& request) {
    // ADR-0499 phase 3: before a handle is checked out -- fetching the token may itself send()
    // (the NRF's token endpoint, which the source never asks a token for).
    std::optional<std::string> bearer;
    std::shared_ptr<const TokenSourceFn> fallback;
    const TokenSourceFn* source = &token_source_;
    if (!token_source_) {
        fallback = default_token_source();
        source = fallback.get();
    }
    if (source != nullptr && *source && std::ranges::none_of(request.headers, [](const auto& h) {
            return strcasecmp(h.first.c_str(), "authorization") == 0;
        })) {
        bearer = (*source)(request.url);
    }
    auto response = transfer(request, bearer);
    // ADR-0875: a 401 for a token that this process has in a cache, its own request header or not:
    // the NRF's key may have been withdrawn before the token's end. A 401 is given before the
    // request is carried out, so it can be sent again. A relayed token of somebody else is in no
    // cache.
    if (response.has_value() && response->status == 401) {
        auto again = request;
        const auto own = std::ranges::find_if(again.headers, [](const auto& h) {
            return strcasecmp(h.first.c_str(), "authorization") == 0;
        });
        const std::string scheme = "Bearer ";
        std::string refused = bearer.value_or("");
        if (own != again.headers.end() && own->second.starts_with(scheme)) {
            refused = own->second.substr(scheme.size());
        }
        if (const auto fresh = refused.empty() ? std::nullopt : replace_refused_token(refused)) {
            if (own != again.headers.end()) {
                own->second = scheme + *fresh;
                return transfer(again, std::nullopt);
            }
            return transfer(request, fresh);
        }
    }
    return response;
}

tl::expected<ClientResponse, std::string>
Client::transfer(const ClientRequest& request, const std::optional<std::string>& bearer) {
    // ADR-0888: another instance when the one that is asked does not answer.
    const auto table = alternatives::table(); // as long as its groups are used
    const auto match = table->find(request.url);
    if (!match || !request.resolve.empty() || !request.tls_exports.empty()) {
        return route(request, bearer);
    }
    auto& group = *match->group;
    const auto count = group.api_roots.size();
    const auto first = group.current.load();
    const bool repeatable = alternatives::can_be_repeated(request);
    auto to = request;
    tl::expected<ClientResponse, std::string> response;
    std::optional<std::size_t> slow; // took the connection, did not answer in time
    for (std::size_t i = 0; i < count; ++i) {
        const auto index = (first + i) % count;
        const auto& root = group.api_roots[index];
        to.url = root + match->rest;
        if (repeatable && i + 1 < count && !request.timeout) {
            to.timeout =
                std::min(group.answer_timeout, std::chrono::milliseconds(total_timeout_ms_));
        } else {
            to.timeout = request.timeout;
        }
        response = route(to, bearer);
        // 503: not carried out (RFC 9110 15.6.4). With Retry-After the same one wants to be asked
        // again.
        const bool unavailable = response && response->status == 503 &&
                                 std::ranges::none_of(response->headers, [](const auto& h) {
                                     return strcasecmp(h.first.c_str(), "retry-after") == 0;
                                 });
        if (response && !unavailable) {
            if (i > 0) {
                auto expected = first;
                if (group.current.compare_exchange_strong(expected, index)) {
                    spdlog::warn(
                        "sbi: {} does not answer, requests go to {}", group.api_roots[first], root);
                }
            }
            return response;
        }
        if (!response && !repeatable && !never_sent(response.error())) {
            return response; // it may have been carried out
        }
        if (!response && !slow && !never_sent(response.error())) {
            slow = index;
        }
    }
    // No other one is there: the slow one is alive, and perhaps busy with this very request.
    if (!response && slow && never_sent(response.error())) {
        to.url = group.api_roots[*slow] + match->rest;
        to.timeout = request.timeout;
        response = route(to, bearer);
        if (!response && never_sent(response.error())) {
            // It is gone now, but it had the request before (ADR-0889).
            return tl::unexpected(std::string(curl_easy_strerror(CURLE_OPERATION_TIMEDOUT)));
        }
    }
    return response;
}

tl::expected<ClientResponse, std::string> Client::route(const ClientRequest& request,
                                                        const std::optional<std::string>& bearer) {
    // ADR-0883: indirect communication over the SCP, if this NF is set to it.
    if (const auto routed = indirect::through_scp(request, *indirect::settings())) {
        return transfer_direct(*routed, bearer);
    }
    return transfer_direct(request, bearer);
}

bool Client::never_sent(const std::string& error) {
    return std::ranges::any_of(
        std::array{CURLE_COULDNT_RESOLVE_HOST,
                   CURLE_COULDNT_CONNECT,
                   CURLE_SSL_CONNECT_ERROR,
                   CURLE_PEER_FAILED_VERIFICATION},
        [&error](CURLcode code) { return error == curl_easy_strerror(code); });
}

bool Client::timed_out(const std::string& error) {
    return error == curl_easy_strerror(CURLE_OPERATION_TIMEDOUT);
}

namespace {

bool connection_ended(CURLcode code) {
    return code == CURLE_SEND_ERROR || code == CURLE_RECV_ERROR || code == CURLE_GOT_NOTHING ||
           code == CURLE_HTTP2 || code == CURLE_HTTP2_STREAM || code == CURLE_PARTIAL_FILE;
}

} // namespace

tl::expected<ClientResponse, std::string>
Client::transfer_direct(const ClientRequest& request, const std::optional<std::string>& bearer) {
    long timeout_ms =
        request.timeout ? static_cast<long>(request.timeout->count()) : total_timeout_ms_;
    if (const auto end = requests_end_ms.load(); end != 0) { // ADR-0948
        const auto left = end - steady_ms();
        if (left <= 0) {
            return tl::unexpected("not sent: this process stops");
        }
        timeout_ms = std::min(timeout_ms, static_cast<long>(left));
    }
    const auto files = files_.current();
    if (!files) {
        return tl::unexpected("TLS files not usable: " + files_.error());
    }
    HandleLease lease(*this, files->generation);
    if (lease.get() == nullptr) {
        return tl::unexpected("curl handle not initialized");
    }
    auto* curl = static_cast<CURL*>(lease.get());
    // Deliberate: curl_easy_reset clears the per-request options but PRESERVES this handle's live
    // connection, TLS session cache and DNS cache -- that preservation is what makes pooled reuse
    // real HTTP/2 keepalive rather than a fresh connection per call.
    curl_easy_reset(curl);

    curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, connect_timeout_ms_);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms);
    // CURL_HTTP_VERSION_2TLS: negotiate HTTP/2 via ALPN over TLS, as opposed to
    // CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE (cleartext h2c, no longer used -- see ADR-0011).
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());

    // TLS 1.3 + mTLS, non-negotiable (CLAUDE.md). No option here disables verification -- if the
    // cert/key/CA paths are wrong this fails closed (curl_easy_perform returns an error), not open.
    if (min_tls_version() == MinTlsVersion::v1_2) {
        // ADR-0478 opt-in: floor 1.2 (curl treats this as "1.2 or newer"), AEAD-ECDHE suites only.
        curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
        curl_easy_setopt(curl, CURLOPT_SSL_CIPHER_LIST, kTls12CipherList);
    } else {
        curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_3);
    }
    // From memory, not by path: curl reads the files one by one for each connection, and in the
    // middle of a change they do not belong together (ADR-0875).
    const auto blob = [curl](CURLoption option, const std::string& pem) {
        curl_blob b{
            .data = const_cast<char*>(pem.data()), .len = pem.size(), .flags = CURL_BLOB_COPY};
        curl_easy_setopt(curl, option, &b);
    };
    blob(CURLOPT_SSLCERT_BLOB, files->cert);
    blob(CURLOPT_SSLKEY_BLOB, files->key);
    blob(CURLOPT_CAINFO_BLOB, files->ca);
    if (!files->crl_path.empty()) {
        curl_easy_setopt(curl, CURLOPT_CRLFILE, files->crl_path.c_str());
    }
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    if (tls_.verify) {
        // ADR-0529: run TlsConfig::verify from OpenSSL's verify callback. curl hands over the
        // SSL_CTX before the handshake; the std::function travels as the context's app data.
        curl_easy_setopt(curl, CURLOPT_SSL_CTX_FUNCTION, &install_extra_verify);
        curl_easy_setopt(curl, CURLOPT_SSL_CTX_DATA, &tls_.verify);
    }

    if (!request.body.empty() || request.method == "PUT" || request.method == "POST" ||
        request.method == "PATCH") {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.body.size()));
    }

    curl_slist* header_list = nullptr;
    bool has_user_agent = false;
    for (const auto& [name, value] : request.headers) {
        const std::string line = name + ": " + value;
        header_list = curl_slist_append(header_list, line.c_str());
        has_user_agent = has_user_agent || strcasecmp(name.c_str(), "user-agent") == 0;
    }
    // ADR-0490 / TS 29.500 5.2.2.2: the requester's NF type (set by nf_config::load), unless the
    // caller already put a User-Agent on this request.
    if (const char* ua = std::getenv("SBI_USER_AGENT"); !has_user_agent && ua != nullptr && *ua) {
        header_list = curl_slist_append(header_list, (std::string("user-agent: ") + ua).c_str());
    }
    if (bearer) {
        header_list = curl_slist_append(header_list, ("authorization: Bearer " + *bearer).c_str());
    }
    if (header_list != nullptr) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
    }

    curl_slist* resolve_list = nullptr;
    for (const auto& entry : request.resolve) {
        resolve_list = curl_slist_append(resolve_list, entry.c_str());
    }
    if (resolve_list != nullptr) {
        curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve_list);
    }

    ClientResponse response;
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_body_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);
    // Since libcurl 8.4 also while it comes, when its length was not told. 0: no limit.
    curl_easy_setopt(
        curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(request.most_octets.value_or(0)));
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, write_header_callback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response.headers);

    // ADR-0493: keying material from the TLS session this request actually travels on. Taken in
    // the pre-request callback -- the connection is up and its TLS session live -- because after
    // the transfer curl no longer reliably exposes the session of a cached HTTP/2 connection.
    ExportJob export_job{curl, &request.tls_exports, &response.tls_exports};
    if (!request.tls_exports.empty()) {
        curl_easy_setopt(curl, CURLOPT_PREREQFUNCTION, &prereq_export_callback);
        curl_easy_setopt(curl, CURLOPT_PREREQDATA, &export_job);
    }

    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &stopping_callback);

    CURLcode res = curl_easy_perform(curl);
    // ADR-1039: the peer ended the connection that this handle kept, for example by a restart, and
    // the request met its end. Only what changes nothing at the peer is asked again, once.
    long new_connections = 1;
    curl_easy_getinfo(curl, CURLINFO_NUM_CONNECTS, &new_connections);
    if (connection_ended(res) && new_connections == 0 &&
        (request.method == "GET" || request.method == "HEAD")) {
        curl_off_t used_us = 0;
        curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME_T, &used_us);
        const long left_ms = timeout_ms - static_cast<long>(used_us / 1000);
        if (left_ms > 0) {
            response = {};
            curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, left_ms);
            res = curl_easy_perform(curl);
        }
    }

    if (header_list != nullptr) {
        curl_slist_free_all(header_list);
    }
    if (resolve_list != nullptr) {
        curl_slist_free_all(resolve_list);
    }

    if (res != CURLE_OK) {
        std::string error = curl_easy_strerror(res);
        if (res == CURLE_OUT_OF_MEMORY) {
            error += " or open files"; // libcurl says the same for both (ADR-1060)
        }
        return tl::unexpected(std::move(error));
    }

    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    response.status = status;

    return response;
}

void Client::set_token_source(TokenSourceFn source) {
    token_source_ = std::move(source);
}

void Client::set_default_token_source(TokenSourceFn source) {
    auto next = source ? std::make_shared<const TokenSourceFn>(std::move(source)) : nullptr;
    const std::lock_guard lock(default_source_mutex());
    default_source_slot() = std::move(next);
}

} // namespace sbi_core::http2
