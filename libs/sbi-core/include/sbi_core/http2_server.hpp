#pragma once

#include "sbi_core/tls_config.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Minimal HTTP/2 server built directly on nghttp2's C session API, driven by Boost.Asio for the
// socket I/O loop. This exists because vcpkg does not package upstream nghttp2's own asio_http2
// ("nghttp2-asio") convenience library -- see docs/DECISIONS.md ADR-0004.
//
// TLS 1.3 + mTLS only (see ADR-0011): every connection is wrapped in boost::asio::ssl::stream, the
// server requires and verifies a client certificate against the configured CA, and ALPN must
// negotiate "h2" or the handshake is rejected outright -- there is no cleartext/h2c fallback and no
// TLS version below 1.3. TlsConfig is a required constructor argument specifically so a caller
// cannot accidentally stand up an unauthenticated or unencrypted server by omission.
//
// Routing is a simple exact-segment matcher supporting "{param}" path segments (e.g.
// "/nnrf-nfm/v1/nf-instances/{nfInstanceId}"), which is what Nnrf_NFManagement needs; it is not a
// general-purpose router and isn't meant to become one -- Phase 1's generated server stubs may
// replace this matcher entirely once real per-NF path sets exist.

namespace sbi_core {
struct ToldProtocol;
class ToldParameters;
} // namespace sbi_core

namespace sbi_core::http2 {

// TlsConfig (cert_path/key_path/ca_path) is defined in tls_config.hpp, shared with
// http2_client.hpp. Server's constructor throws std::runtime_error if any path is
// missing/unreadable or the certificate/key can't be loaded -- fails loudly rather than silently
// falling back to an unauthenticated/unencrypted listener.

struct Request {
    std::string method;
    std::string path;
    // The :authority pseudo-header as received ("host[:port]"), e.g. a telescopic FQDN a SEPP
    // must route on (TS 29.500 6.1.4.3.2, ADR-0492). Empty if the client sent none.
    std::string authority;
    std::multimap<std::string, std::string> headers;
    std::map<std::string, std::string> path_params;
    // Real query-string parsing (added for bss/balance-management's AccumulatedBalance filter,
    // TMF654) -- percent-decoded per RFC 3986; a repeated key (?a=1&a=2) keeps every value, since
    // this is a multimap, matching headers' own convention above.
    std::multimap<std::string, std::string> query_params;
    std::string body;
    // Identity of the mTLS peer, read from the client certificate the handshake already verified
    // against the CA (ADR-0011). Every NF cert chains to the same lab CA, so "verified" alone only
    // proves "some NF of this deployment"; a route that must admit exactly one client (the UDR's
    // project-owned OAM provisioning API, ADR-0382) checks these against its configured allow-list.
    // Empty when the certificate carries no CN / no dNSName SAN.
    std::string peer_cert_cn;
    std::vector<std::string> peer_cert_dns_names;
    // The CN of the authority that signed it (ADR-0994): an API invoker's comes from the CAPIF core
    // function, an NF's from the operator's own.
    std::string peer_cert_issuer_cn;
    // The TCP peer's IP address (ADR-0423: the operator GUI's audit trail records "from where").
    // Empty if the socket could not report it.
    std::string peer_address;
    // TLS keying material exported from this connection's session (RFC 8446 7.5 / RFC 5705), one
    // entry per label registered with Server::set_tls_exporters; empty otherwise. ADR-0493: the
    // SEPP's N32-f master key ("EXPORTER_3GPP_N32_MASTER", TS 33.501 13.2.4.4.1).
    std::map<std::string, std::vector<std::uint8_t>> tls_exports;
    // The connection's TLS cipher suite, its IANA code (RFC 8446 B.4). ADR-0906: AKMA binds an
    // application key to it (TS 33.220 H.3).
    std::uint16_t tls_cipher_suite = 0;
    // The verified access token's `sub` (AccessTokenClaims.sub: the consumer's NfInstanceId), set
    // once the Authorizer accepts the request; empty on a route it does not guard or for a request
    // it accepted without a token. ADR-0535: per-consumer store quotas (REVIEW-5ae0ef1 SUS-02).
    std::string token_sub;
    // The resource owner (a GPSI) that a CAPIF access token is about (RNAA, TS 33.122 6.5.3).
    std::string token_owner;
};

// A TLS exporter to run on every accepted connection: label, empty context, `length` octets.
struct TlsExport {
    std::string label;
    std::size_t length = 0;
};

struct Response {
    int status = 200;
    std::multimap<std::string, std::string> headers;
    std::string body;

    static Response json(int status, std::string body_json);
};

// Splits a single already-decoded query_params value on OpenAPI's `style: form, explode: false`
// array convention (comma-separated, e.g. `?dataset-names=AMF_3GPP,SDM_SUBSCRIPTIONS`) into its
// real component values. Real, disclosed limitation: `Request::query_params` values are already
// fully percent-decoded by the time a handler sees them, so a literal comma escaped as `%2C` by a
// spec-compliant client is indistinguishable from a delimiter comma after decoding -- this
// function cannot tell them apart and will over-split such a value. Every real 5G identifier this
// project has needed to split so far (enum values, external group IDs, PLMN/SNSSAI component
// strings) is comma-free by construction, so this is a real but narrow, disclosed simplification,
// not swept under the rug (see docs/DECISIONS.md ADR-0161). Returns an empty vector for an empty
// input string (matching "the query param was present but had no value", not "one empty-string
// element").
std::vector<std::string> split_form_array(const std::string& value);

// The fields of an application/x-www-form-urlencoded body, decoded (a token request, RFC 6749).
std::multimap<std::string, std::string> parse_form(const std::string& body);

using Handler = std::function<Response(const Request&)>;

// Runs in place of the handler of each authorized request and calls it, or answers itself. `route`
// is the path pattern given to Server::add_route.
using Interceptor =
    std::function<Response(const Request&, const std::string& route, const Handler& handler)>;

class Authorizer; // authorizer.hpp

// Whether a route's requests go through the Server's Authorizer (ADR-0499). OAuth2 is the
// default so a new route cannot be left unprotected by omission; None is for the operations
// OAuth2 does not apply to: notifications/callbacks (TS 33.501 13.4.1.0, TS 29.500 6.7.3), the
// NRF's own token endpoint, and an API whose YAML declares no security requirement.
enum class RouteAuth : std::uint8_t { OAuth2, None };

class Server {
public:
    Server(boost::asio::io_context& ioc, std::string address, unsigned short port, TlsConfig tls);
    ~Server();

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // path_pattern segments wrapped in {} are captured into Request::path_params. A final "**"
    // segment matches any remaining path (any depth) and method "*" matches any method -- for a
    // relay (the SEPP, ADR-0491); routes are tried in registration order, so specific ones first.
    void add_route(std::string method,
                   std::string path_pattern,
                   Handler handler,
                   RouteAuth auth = RouteAuth::OAuth2);

    // ADR-0499: every OAuth2 route's request is checked by `authorizer` before its handler runs;
    // a rejection is answered without calling the handler. Not called (null): no check, today's
    // behaviour, until each NF is switched on (ADR-0499 phase 4). Call before start().
    void set_authorizer(std::shared_ptr<const Authorizer> authorizer);

    // The method and the path pattern of each route added so far.
    std::vector<std::pair<std::string, std::string>> route_patterns() const;

    // ADR-0897: the NEF charges API calls here. Call after the routes are added, before start().
    void set_interceptor(const Interceptor& interceptor);

    // P15 / P4.12 (ADR-0280): a TPS ceiling for this server. Beyond it, requests are shed with a
    // real 503 + ProblemDetails (the status TS29571_CommonData.yaml defines for Service
    // Unavailable) and a `Retry-After`, BEFORE the handler runs -- shedding is only protective if
    // it is cheaper than serving.
    //
    // Not called, or called with sustained_tps <= 0, means no ceiling: every NF that has not
    // opted in behaves exactly as it did before. At any time.
    void set_tps_limit(double sustained_tps, double burst_capacity);

    // REVIEW-5ae0ef1 SEC-09: the largest request body this server takes; a larger one is answered
    // 413 (TS 29.500 5.2.7.2) and its data is discarded as it arrives, so memory stays bounded.
    // Default 16 MiB, or SBI_MAX_BODY_BYTES. Set before start().
    void set_max_body_bytes(std::size_t max_bytes);

    // Keying material to export from every connection's TLS session once its handshake completes,
    // handed to handlers as Request::tls_exports (ADR-0493). Call before start().
    void set_tls_exporters(std::vector<TlsExport> exporters);

    // Who this server is at the NRF, for one that has no Authorizer to say so. Before start().
    void set_nf_instance_id(std::string id);
    // ADR-1044: tells the CHF the parameters that `setting` (`told_parameters`) names. Throws
    // std::runtime_error, and then has changed nothing, for one that cannot work or names an
    // operation that this server does not have. At any time after the routes are added. start()
    // takes the setting that nf_config::load read, and there logs what cannot work.
    void set_told_parameters(const nlohmann::json& setting, const std::string& nrf_base);

    // ADR-1046: rules may also name messages of `protocol`, which the function gives to
    // told_parameters()->tell_message(). Before set_told_parameters() and start().
    void add_told_protocol(ToldProtocol protocol);
    // Null: nothing is to be told now. From any thread.
    std::shared_ptr<const ToldParameters> told_parameters() const;

    // Requests shed by the limit above. 0 when no limit is set.
    std::uint64_t shed_count() const;

    // Begins accepting connections. Returns immediately; actual I/O happens on the io_context
    // passed to the constructor (caller owns the event loop, e.g. via ioc.run()).
    void start();

    unsigned short local_port() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sbi_core::http2
