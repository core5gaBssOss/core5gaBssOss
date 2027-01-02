#pragma once

#include "sbi_core/tls_config.hpp"
#include "sbi_core/tls_material.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

// HTTP/2 client built on libcurl (which already has mature native HTTP/2 support), used for all
// outbound SBI calls (NF -> NRF, NF -> NF). Synchronous/blocking per call -- see docs/DECISIONS.md
// ADR-0006 for why that's an acceptable Phase 0 simplification and what integrating it with the
// Boost.Asio event loop (curl_multi + asio) would take later.
//
// TLS 1.3 + mTLS only (see ADR-0011): every request presents the client's own certificate and
// verifies the server's against the configured CA. There is no cleartext fallback -- pass a `url`
// with anything other than an https:// scheme and the request fails.
//
// Thread-safety: `send()` is safe to call concurrently from any number of threads. libcurl's own
// contract is explicit that one easy handle must never be driven by two threads at once, so each
// concurrent call gets its OWN easy handle, checked out of an internal pool.
//
// Why this exists at all (ADR-0050 Stage 5): every NF's convention had been "one Client instance
// per thread", so the single-handle design was never exercised concurrently until that stage's
// detached per-report thread design gave `nfs/smf`'s `chf_report_client` a second, genuinely
// concurrent caller -- caught via a real, live, malformed-response failure (`curl_easy_perform`
// returning `CURLE_FAILED_INIT`/empty responses under real concurrent access), not by inspection.
// The original fix serialized every caller on one mutex held across `curl_easy_perform`, which was
// correct but made every outbound SBI call queue behind every other one on the same Client.
//
// ADR-0241 replaced that with the handle pool: the mutex is now held only for the pool
// checkout/checkin (microseconds), never across the blocking network round-trip. Handle REUSE is
// preserved deliberately -- a checked-in handle keeps its live connection, TLS session cache and
// DNS cache, which is what makes HTTP/2 connection keepalive real, so the pool hands back the same
// handles rather than creating fresh ones per call.
//
// Lifetime contract (pre-existing, stated here rather than newly introduced): a Client must
// outlive every in-flight `send()` call on it. Destroying one while another thread is inside
// `send()` was already undefined with the single-handle design (the destructor never took the
// mutex either); every NF holds its Clients for process lifetime, which is why this has never
// bitten. See ADR-0241 for full disclosure.

namespace sbi_core::http2 {

struct ClientRequest {
    std::string method;
    std::string url;
    std::multimap<std::string, std::string> headers;
    std::string body;
    // Optional "host:port:address" entries (curl's CURLOPT_RESOLVE): connect to `address` for
    // `host:port` while TLS still verifies `host`. Stands in for DNS of 3gppnetwork.org FQDNs the
    // lab does not run (e.g. a telescopic FQDN served by the SEPP, ADR-0492). Empty = normal DNS.
    std::vector<std::string> resolve;
    // TLS exporters (label, octets; empty context) to run on the connection this request used,
    // results in ClientResponse::tls_exports (ADR-0493, the SEPP's N32-f master key).
    std::vector<std::pair<std::string, std::size_t>> tls_exports;
    // Shorter than the Client's own limit for the whole request (ADR-0888). Unset: that one.
    std::optional<std::chrono::milliseconds> timeout;
    // A longer answer is a failed request (ADR-1098). Unset: no limit.
    std::optional<std::size_t> most_octets;
};

struct ClientResponse {
    long status = 0;
    std::multimap<std::string, std::string> headers;
    std::string body;
    std::map<std::string, std::vector<std::uint8_t>> tls_exports;
};

class Client {
public:
    explicit Client(TlsConfig tls);
    ~Client();

    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    tl::expected<ClientResponse, std::string> send(const ClientRequest& request);

    // ADR-0499 phase 3: called with the URL of every request sent without an Authorization
    // header; a token it returns is sent as "Bearer <token>". Set once, before the first send()
    // (not synchronised against concurrent sends). See sbi_core::attach_tokens.
    using TokenSourceFn = std::function<std::optional<std::string>(const std::string& url)>;
    void set_token_source(TokenSourceFn source);
    // The process-wide fallback for every Client with no source of its own (safe to call while
    // other threads send; empty clears it). See sbi_core::install_default_token_source.
    static void set_default_token_source(TokenSourceFn source);

    // REVIEW-5ae0ef1 SEC-08: a peer that accepts the connection and never answers must not hold
    // the calling thread forever. Defaults: connect 5 s, whole request 30 s; overridable per
    // process with SBI_CLIENT_CONNECT_TIMEOUT_MS / SBI_CLIENT_TIMEOUT_MS, or per client here. A
    // timeout is an error from send() (curl's "Timeout was reached"); the caller maps it (504 when
    // it was relaying, TS 29.500 table 5.2.7.1-1).
    void set_timeouts(std::chrono::milliseconds connect, std::chrono::milliseconds total);

    // ADR-0948: this process stops. After `limit` every request of every Client, one under way
    // too, is an error of send(): a peer that stops at the same time takes the connection and never
    // answers. The first call counts. Thread-safe.
    static void stop_soon(std::chrono::milliseconds limit);

    // ADR-0883: does `error` of send() say that the peer never got the request (no address, no
    // connection)? Then it may be sent to another one.
    static bool never_sent(const std::string& error);

    // Does `error` of send() say that there was no answer in time?
    static bool timed_out(const std::string& error);

    [[nodiscard]] const TlsConfig& tls() const { return tls_; }

private:
    // RAII lease: guarantees a checked-out handle returns to the pool on every exit path from
    // send(), including the early returns on a libcurl error.
    class HandleLease {
    public:
        HandleLease(Client& owner, std::uint64_t generation)
            : owner_(owner), generation_(generation), handle_(owner.checkout(generation)) {}
        ~HandleLease();
        HandleLease(const HandleLease&) = delete;
        HandleLease& operator=(const HandleLease&) = delete;
        void* get() const { return handle_; }

    private:
        Client& owner_;
        std::uint64_t generation_;
        void* handle_;
    };

    // Pops a pooled handle, or creates one; nullptr if curl_easy_init fails. The handles, with
    // their connections, belong to one generation of the TLS files (ADR-0875).
    void* checkout(std::uint64_t generation);
    // Returns a handle to the pool, or destroys it: the pool is full, or the files have changed.
    void checkin(void* handle, std::uint64_t generation);
    tl::expected<ClientResponse, std::string> transfer(const ClientRequest& request,
                                                       const std::optional<std::string>& bearer);
    tl::expected<ClientResponse, std::string> route(const ClientRequest& request,
                                                    const std::optional<std::string>& bearer);
    tl::expected<ClientResponse, std::string>
    transfer_direct(const ClientRequest& request, const std::optional<std::string>& bearer);

    TlsConfig tls_;
    TlsFiles files_;
    TokenSourceFn token_source_;
    std::uint64_t idle_generation_ = 0; // of idle_, guarded by mutex_
    long connect_timeout_ms_ = 5000;
    long total_timeout_ms_ = 30000;
    std::mutex mutex_;        // guards idle_ only -- never held across curl_easy_perform
    std::vector<void*> idle_; // CURL*, opaque here to avoid leaking <curl/curl.h> into includers
};

} // namespace sbi_core::http2
