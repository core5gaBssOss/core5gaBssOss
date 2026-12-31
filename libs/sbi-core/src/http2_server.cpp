#include "sbi_core/http2_server.hpp"

#include "sbi_core/authorizer.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/tls_material.hpp"
#include "sbi_core/told_parameters.hpp"

// ADR-0449: PgPool::acquire() now throws nf_config::PoolExhaustedError (a real, recoverable
// overload condition) instead of blocking forever. sbi-core already depends on nothing from
// nf-config; nf-config is lower-level (no sbi_core dependency, acyclic) and header-only, so this
// adds one new, one-directional include, not a cycle.
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/write.hpp>
#include <nghttp2/nghttp2.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

#include "nf_config/node_agent.hpp"
#include "nf_config/pg_pool.hpp"

namespace {

// The only protocol this server will ever negotiate -- see TlsConfig's doc comment: no h2c
// fallback, no HTTP/1.1. Wire format for SSL_select_next_proto: 1-byte length prefix + bytes.
constexpr unsigned char kAlpnH2Wire[] = {2, 'h', '2'};

int alpn_select_callback(SSL* /*ssl*/,
                         const unsigned char** out,
                         unsigned char* outlen,
                         const unsigned char* in,
                         unsigned int inlen,
                         void* /*arg*/) {
    if (SSL_select_next_proto(const_cast<unsigned char**>(out),
                              outlen,
                              kAlpnH2Wire,
                              sizeof(kAlpnH2Wire),
                              in,
                              inlen) != OPENSSL_NPN_NEGOTIATED) {
        // Client didn't offer "h2" -- reject the handshake rather than fall back to HTTP/1.1 or
        // proceed with no negotiated protocol. See TlsConfig's doc comment: h2 is not optional.
        return SSL_TLSEXT_ERR_ALERT_FATAL;
    }
    return SSL_TLSEXT_ERR_OK;
}

} // namespace

namespace sbi_core::http2 {

namespace {

std::vector<std::string> split_path(const std::string& path) {
    std::vector<std::string> segments;
    std::stringstream ss(path);
    std::string segment;
    while (std::getline(ss, segment, '/')) {
        if (!segment.empty()) {
            segments.push_back(segment);
        }
    }
    return segments;
}

// RFC 3986 percent-decoding, plus the query-string convention of '+' meaning a literal space
// (RFC 1866/application/x-www-form-urlencoded, universally followed by real HTTP clients for
// query strings even though RFC 3986 itself doesn't require it). A malformed "%" escape (not
// followed by two real hex digits) is passed through literally rather than throwing -- a
// malformed query string should degrade to an unmatched/odd value, not crash request parsing.
// plus_is_space=false is the path-segment form: RFC 3986 gives '+' no special meaning there.
std::string percent_decode(const std::string& value, bool plus_is_space = true) {
    std::string out;
    out.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size() &&
            std::isxdigit(static_cast<unsigned char>(value[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(value[i + 2]))) {
            const std::string hex = value.substr(i + 1, 2);
            out += static_cast<char>(std::stoi(hex, nullptr, 16));
            i += 2;
        } else if (plus_is_space && value[i] == '+') {
            out += ' ';
        } else {
            out += value[i];
        }
    }
    return out;
}

std::multimap<std::string, std::string> parse_query_string(const std::string& full_path) {
    std::multimap<std::string, std::string> out;
    const auto qpos = full_path.find('?');
    if (qpos == std::string::npos) {
        return out;
    }
    std::stringstream ss(full_path.substr(qpos + 1));
    std::string pair;
    while (std::getline(ss, pair, '&')) {
        if (pair.empty()) {
            continue;
        }
        const auto eq = pair.find('=');
        if (eq == std::string::npos) {
            out.emplace(percent_decode(pair), std::string{});
        } else {
            out.emplace(percent_decode(pair.substr(0, eq)), percent_decode(pair.substr(eq + 1)));
        }
    }
    return out;
}

struct Route {
    std::string method;
    std::vector<std::string> pattern_segments;
    Handler handler;
    RouteAuth auth = RouteAuth::OAuth2;
    std::string path_pattern;
};

// ADR-1044: what is told to the CHF now; connections stay when an operator changes it.
class Told {
public:
    std::shared_ptr<const ToldParameters> get() const {
        const std::lock_guard lock(mutex_);
        return now_;
    }
    void set(std::shared_ptr<const ToldParameters> next) {
        {
            const std::lock_guard lock(mutex_);
            now_.swap(next);
        }
        // `next`, the one before, ends here: it may still send what waits.
    }

private:
    mutable std::mutex mutex_;
    std::shared_ptr<const ToldParameters> now_;
};

std::size_t default_max_body_bytes() {
    constexpr std::size_t kDefault = 16U * 1024U * 1024U;
    const char* v = std::getenv("SBI_MAX_BODY_BYTES");
    if (v == nullptr || *v == '\0') {
        return kDefault;
    }
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(v, &end, 10);
    return (end != nullptr && *end == '\0' && parsed > 0) ? static_cast<std::size_t>(parsed)
                                                          : kDefault;
}

bool try_match(const Route& route,
               const std::string& method,
               const std::vector<std::string>& path_segments,
               std::map<std::string, std::string>& params_out) {
    if (route.method != "*" && route.method != method) {
        return false;
    }
    // A final "**" segment matches the rest of the path, any depth (ADR-0491: a relay such as the
    // SEPP serves every API path); everything before it must still match.
    const bool tail = !route.pattern_segments.empty() && route.pattern_segments.back() == "**";
    const std::size_t fixed = route.pattern_segments.size() - (tail ? 1 : 0);
    if (tail ? path_segments.size() < fixed
             : route.pattern_segments.size() != path_segments.size()) {
        return false;
    }
    std::map<std::string, std::string> params;
    for (std::size_t i = 0; i < fixed; ++i) {
        const auto& pat = route.pattern_segments[i];
        if (pat.size() >= 2 && pat.front() == '{' && pat.back() == '}') {
            // Decoded only after the split on '/' (RFC 3986 3.3), so an encoded "%2F" inside a
            // value (a SUPI, TS 29.571 allows any characters) stays inside its one segment.
            params.emplace(pat.substr(1, pat.size() - 2), percent_decode(path_segments[i], false));
        } else if (pat != path_segments[i]) {
            return false;
        }
    }
    params_out = std::move(params);
    return true;
}

} // namespace

Response Response::json(int status, std::string body_json) {
    Response r;
    r.status = status;
    r.headers.emplace("content-type", "application/json");
    r.body = std::move(body_json);
    return r;
}

std::multimap<std::string, std::string> parse_form(const std::string& body) {
    return parse_query_string("?" + body);
}

std::vector<std::string> split_form_array(const std::string& value) {
    std::vector<std::string> out;
    if (value.empty()) {
        return out;
    }
    std::stringstream ss(value);
    std::string item;
    while (std::getline(ss, item, ',')) {
        out.push_back(item);
    }
    return out;
}

namespace {

struct StreamContext {
    std::string method;
    std::string path;
    std::string authority;
    std::multimap<std::string, std::string> headers;
    std::string body;
    bool body_too_large = false; // SEC-09: data beyond the limit was discarded; answer 413
    std::string response_body;
    std::size_t response_offset = 0;
};

using SslStream = boost::asio::ssl::stream<boost::asio::ip::tcp::socket>;

// One generation of the server's TLS files (ADR-0875). A connection keeps the one it began with.
struct ServerTls {
    boost::asio::ssl::context context;
    std::uint64_t generation;
    std::function<bool(bool, X509_STORE_CTX*)> verify; // TlsConfig::verify
};

// The verify function while verify_peer() runs: X509_STORE_CTX_set_verify_cb takes no argument.
thread_local const std::function<bool(bool, X509_STORE_CTX*)>* t_verify = nullptr;

// Would this peer, with a connection from an earlier generation, still be let in?
bool peer_is_still_trusted(SSL* ssl, const ServerTls& now) {
    X509* cert = SSL_get1_peer_certificate(ssl);
    if (cert == nullptr) {
        return true; // a listener that asks for no certificate (ADR-0794)
    }
    X509_STORE_CTX* ctx = X509_STORE_CTX_new();
    auto* native = const_cast<boost::asio::ssl::context&>(now.context).native_handle();
    bool trusted = ctx != nullptr && X509_STORE_CTX_init(ctx,
                                                         SSL_CTX_get_cert_store(native),
                                                         cert,
                                                         SSL_get_peer_cert_chain(ssl)) == 1;
    if (trusted) {
        X509_STORE_CTX_set_default(ctx, "ssl_client");
        if (now.verify) {
            t_verify = &now.verify;
            X509_STORE_CTX_set_verify_cb(
                ctx, [](int ok, X509_STORE_CTX* c) { return (*t_verify)(ok == 1, c) ? 1 : 0; });
        }
        trusted = X509_verify_cert(ctx) == 1;
        t_verify = nullptr;
    }
    X509_STORE_CTX_free(ctx);
    X509_free(cert);
    ERR_clear_error();
    return trusted;
}

class Connection : public std::enable_shared_from_this<Connection> {
public:
    using CurrentTls = std::function<std::shared_ptr<ServerTls>()>;

    Connection(boost::asio::io_context& ioc,
               boost::asio::ip::tcp::socket socket,
               std::shared_ptr<ServerTls> tls,
               const CurrentTls& current_tls,
               const std::vector<Route>& routes,
               TokenBucket* rate_limit,
               const std::vector<TlsExport>& exporters,
               std::shared_ptr<const Authorizer> authorizer,
               const Told* told,
               std::size_t max_body_bytes)
        : ioc_(ioc), tls_(std::move(tls)), current_tls_(current_tls),
          socket_(std::move(socket), tls_->context), strand_(ioc.get_executor()), routes_(routes),
          rate_limit_(rate_limit), exporters_(exporters), authorizer_(std::move(authorizer)),
          told_(told), max_body_bytes_(max_body_bytes) {}

    ~Connection() {
        if (session_ != nullptr) {
            nghttp2_session_del(session_);
        }
    }

    void start() {
        auto self = shared_from_this();
        socket_.async_handshake(
            boost::asio::ssl::stream_base::server,
            boost::asio::bind_executor(strand_, [self](boost::system::error_code ec) {
                if (ec) {
                    // Without one octet it was no attempt: a probe that looks whether the port is
                    // open (ADR-1030).
                    if (BIO_number_read(SSL_get_rbio(self->socket_.native_handle())) != 0) {
                        spdlog::warn("sbi-core: TLS handshake failed: {}", ec.message());
                    }
                    self->close();
                    return;
                }
                self->on_handshake_complete();
            }));
    }

private:
    // Reads the verified peer certificate once per connection (every stream on it shares the same
    // TLS identity). verify_fail_if_no_peer_cert means a completed handshake always has one, except
    // on a listener with TlsConfig::require_client_cert == false (ADR-0794), which has none.
    void capture_peer_identity() {
        // ADR-0493: exported keying material (empty context: use_context=1 with a zero-length
        // context, the RFC 8446 7.5 / RFC 5705 meaning of "the empty string").
        for (const auto& e : exporters_) {
            std::vector<std::uint8_t> out(e.length);
            if (SSL_export_keying_material(socket_.native_handle(),
                                           out.data(),
                                           out.size(),
                                           e.label.data(),
                                           e.label.size(),
                                           nullptr,
                                           0,
                                           1) == 1) {
                tls_exports_.emplace(e.label, std::move(out));
            } else {
                spdlog::warn("sbi-core: TLS exporter '{}' failed", e.label);
            }
        }
        if (const auto* cipher = SSL_get_current_cipher(socket_.native_handle())) {
            tls_cipher_suite_ = SSL_CIPHER_get_protocol_id(cipher);
        }
        boost::system::error_code ep_ec;
        const auto ep = socket_.lowest_layer().remote_endpoint(ep_ec);
        if (!ep_ec) {
            peer_address_ = ep.address().to_string();
        }
        X509* cert = SSL_get1_peer_certificate(socket_.native_handle());
        if (cert == nullptr) {
            return;
        }
        std::array<char, 256> cn{};
        const int cn_len = X509_NAME_get_text_by_NID(
            X509_get_subject_name(cert), NID_commonName, cn.data(), static_cast<int>(cn.size()));
        if (cn_len > 0) {
            peer_cert_cn_.assign(cn.data(), static_cast<std::size_t>(cn_len));
        }
        const int issuer_len = X509_NAME_get_text_by_NID(
            X509_get_issuer_name(cert), NID_commonName, cn.data(), static_cast<int>(cn.size()));
        if (issuer_len > 0) {
            peer_cert_issuer_cn_.assign(cn.data(), static_cast<std::size_t>(issuer_len));
        }
        auto* sans = static_cast<GENERAL_NAMES*>(
            X509_get_ext_d2i(cert, NID_subject_alt_name, nullptr, nullptr));
        if (sans != nullptr) {
            for (int i = 0; i < sk_GENERAL_NAME_num(sans); ++i) {
                const GENERAL_NAME* name = sk_GENERAL_NAME_value(sans, i);
                if (name->type == GEN_DNS) {
                    const ASN1_IA5STRING* dns = name->d.dNSName;
                    peer_cert_dns_names_.emplace_back(
                        reinterpret_cast<const char*>(ASN1_STRING_get0_data(dns)),
                        static_cast<std::size_t>(ASN1_STRING_length(dns)));
                }
            }
            GENERAL_NAMES_free(sans);
        }
        X509_free(cert);
    }

    void on_handshake_complete() {
        capture_peer_identity();
        nghttp2_session_callbacks* callbacks = nullptr;
        nghttp2_session_callbacks_new(&callbacks);
        nghttp2_session_callbacks_set_on_begin_headers_callback(callbacks,
                                                                &Connection::on_begin_headers);
        nghttp2_session_callbacks_set_on_header_callback(callbacks, &Connection::on_header);
        nghttp2_session_callbacks_set_on_frame_recv_callback(callbacks, &Connection::on_frame_recv);
        nghttp2_session_callbacks_set_on_data_chunk_recv_callback(callbacks,
                                                                  &Connection::on_data_chunk_recv);
        nghttp2_session_callbacks_set_on_stream_close_callback(callbacks,
                                                               &Connection::on_stream_close);

        nghttp2_session_server_new(&session_, callbacks, this);
        nghttp2_session_callbacks_del(callbacks);

        std::array<nghttp2_settings_entry, 1> iv{{{NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS, 128}}};
        nghttp2_submit_settings(session_, NGHTTP2_FLAG_NONE, iv.data(), iv.size());

        do_write();
    }

    // No TLS close_notify is sent -- just an abrupt close of the underlying TCP socket. A fully
    // correct async_shutdown (sending close_notify and waiting for the peer's, without blocking
    // the io_context thread) would need its own timeout handling to avoid an unresponsive peer
    // leaking the Connection indefinitely; skipped here as a disclosed simplification (see
    // docs/DECISIONS.md ADR-0011) rather than half-implemented. Every close() call site here is
    // already a teardown/error path, not graceful application-level connection reuse handoff.
    void close() {
        boost::system::error_code ec;
        socket_.lowest_layer().shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
        socket_.lowest_layer().close(ec);
    }

    // ADR-0667: at most one read outstanding. do_write() ends in do_read() whenever the session
    // still wants to read, and do_write() also runs when a worker-pool handler submits a response
    // (ADR-0239), while the read loop's own read is still pending. A second concurrent
    // async_read_some on the same SSL stream corrupts its state: the client saw SSL_ERROR_SYSCALL /
    // ZERO_RETURN and the connection dropped with every in-flight stream, about every hundred
    // requests at 8 concurrent streams.
    void do_read() {
        if (read_in_flight_) {
            return;
        }
        read_in_flight_ = true;
        auto self = shared_from_this();
        socket_.async_read_some(
            boost::asio::buffer(read_buf_),
            boost::asio::bind_executor(
                strand_, [self](boost::system::error_code ec, std::size_t n) {
                    self->read_in_flight_ = false;
                    if (ec) {
                        self->close();
                        return;
                    }
                    auto rv = nghttp2_session_mem_recv(self->session_, self->read_buf_.data(), n);
                    if (rv < 0) {
                        spdlog::warn("sbi-core: nghttp2_session_mem_recv failed: {}",
                                     nghttp2_strerror(static_cast<int>(rv)));
                        self->close();
                        return;
                    }
                    self->do_write();
                }));
    }

    // Real correctness requirement introduced by handle_request_complete's off-strand handler
    // dispatch (ADR-0239): do_write() can now be invoked "out of band" (from submit_response,
    // once a handler running on the worker pool finishes) while a PREVIOUS async_write for this
    // same connection's write_buf_ is still in flight. Without this guard, a second do_write()
    // would clear()/refill write_buf_ while the kernel is still reading its old contents out
    // from under the in-flight write -- a real buffer-corruption race, not a theoretical one.
    // socket_op_in_flight_/write_pending_ serialize MULTIPLE WRITES against each other only: a
    // do_write() call that arrives mid-write just marks write_pending_ and returns; the in-flight
    // write's own completion handler re-invokes do_write() once it's done.
    //
    // Real, disclosed decision this ADR arrived at only after live testing, not up front: an
    // earlier version of this guard also serialized do_write() against a concurrently-outstanding
    // do_read() (reasoning: boost::asio::ssl::stream has a real, documented history of internal
    // races between overlapping read+write engine operations even under one strand -- see
    // chriskohlhoff/asio#791). That stronger guard was reverted after live testing surfaced a
    // real, 100%-reproducible DEADLOCK: a response queued behind an outstanding read that is
    // itself waiting for the client's next frame -- which, for this project's own synchronous,
    // one-request-at-a-time Client (every NF-to-NF caller in this codebase), never arrives until
    // the very response it's blocking is delivered. A confirmed hang is strictly worse than a
    // narrower, documented, disclosed data-race risk, so this project accepts genuine concurrent
    // read+write per connection (what boost::asio::ssl::stream is actually designed to support)
    // and instead suppresses the specific, narrowly-scoped, upstream-tracked OpenSSL/asio-engine
    // race class this can trigger under TSan (see .tsan-suppressions).
    void do_write() {
        if (socket_op_in_flight_) {
            write_pending_ = true;
            return;
        }

        write_buf_.clear();
        for (;;) {
            const std::uint8_t* data_ptr = nullptr;
            const auto len = nghttp2_session_mem_send(session_, &data_ptr);
            if (len <= 0) {
                break;
            }
            write_buf_.insert(write_buf_.end(), data_ptr, data_ptr + len);
        }

        if (write_buf_.empty()) {
            if (nghttp2_session_want_read(session_) != 0) {
                do_read();
            } else {
                close();
            }
            return;
        }

        socket_op_in_flight_ = true;
        auto self = shared_from_this();
        boost::asio::async_write(
            socket_,
            boost::asio::buffer(write_buf_),
            boost::asio::bind_executor(
                strand_, [self](boost::system::error_code ec, std::size_t /*n*/) {
                    self->socket_op_in_flight_ = false;
                    if (ec) {
                        self->close();
                        return;
                    }
                    if (self->write_pending_) {
                        self->write_pending_ = false;
                        self->do_write();
                        return;
                    }
                    if (nghttp2_session_want_read(self->session_) != 0) {
                        self->do_read();
                    } else if (nghttp2_session_want_write(self->session_) == 0) {
                        self->close();
                    }
                }));
    }

    // Real concurrency point (ADR-0239): route matching and request bookkeeping stay here, on the
    // connection's own strand (cheap, and routes_ is read-only after Server::start() so concurrent
    // reads from other connections' strands are already safe without this). The handler call
    // itself -- which may block on an outbound SBI call to another NF, or just do real work -- is
    // posted onto the shared io_context instead of being invoked inline, so a slow handler for one
    // stream never stalls this connection's own I/O processing (or, once the io_context is driven
    // by a worker-thread pool, any other connection's). Only the response-submission step that
    // follows touches nghttp2 session state again, so it's posted back onto strand_ via
    // submit_response.
    void handle_request_complete(std::int32_t stream_id) {
        auto it = streams_.find(stream_id);
        if (it == streams_.end()) {
            return;
        }
        StreamContext& ctx = it->second;

        if (!moving_on_) {
            if (const auto now = current_tls_(); now->generation != tls_->generation) {
                // ADR-0875: the NF's certificate, the CA or the revocation list changed. TS 33.310
                // 5.2.10: the connections of a peer that is no longer trusted are ended. Others
                // end after this answer (GOAWAY), and the peer connects again.
                if (!peer_is_still_trusted(socket_.native_handle(), *now)) {
                    spdlog::warn("sbi-core: {} ({}) is no longer trusted; its connection is closed",
                                 peer_cert_cn_,
                                 peer_address_);
                    close();
                    return;
                }
                moving_on_ = true;
            }
        }

        if (ctx.body_too_large) {
            Response resp;
            resp.status = 413;
            resp.headers.emplace("content-type", "application/problem+json");
            // TS 29.500 5.2.7.2 / table 5.2.7.2-1 (TS_29.500_j70.txt:2116).
            resp.body = R"({"status":413,"title":"Content Too Large",)"
                        R"("cause":"MAX_JSON_SIZE_EXCEEDED",)"
                        R"("detail":"The request body exceeds this NF's limit"})";
            auto self = shared_from_this();
            boost::asio::post(strand_, [self, stream_id, resp = std::move(resp)]() mutable {
                self->submit_response(stream_id, std::move(resp));
            });
            return;
        }

        auto req = std::make_shared<Request>();
        req->method = ctx.method;
        req->path = ctx.path;
        req->authority = ctx.authority;
        req->headers = ctx.headers;
        req->body = ctx.body;
        req->query_params = parse_query_string(ctx.path);
        req->peer_cert_cn = peer_cert_cn_;
        req->peer_cert_issuer_cn = peer_cert_issuer_cn_;
        req->peer_address = peer_address_;
        req->peer_cert_dns_names = peer_cert_dns_names_;
        req->tls_exports = tls_exports_;
        req->tls_cipher_suite = tls_cipher_suite_;

        const auto path_only = ctx.path.substr(0, ctx.path.find('?'));
        const auto segments = split_path(path_only);

        const Handler* matched_handler = nullptr;
        std::string matched_route;
        std::shared_ptr<const Authorizer> authorizer;
        for (const auto& route : routes_) {
            std::map<std::string, std::string> params;
            if (try_match(route, req->method, segments, params)) {
                req->path_params = std::move(params);
                matched_handler = &route.handler;
                matched_route = route.path_pattern;
                if (route.auth == RouteAuth::OAuth2) {
                    authorizer = authorizer_;
                }
                break;
            }
        }

        auto self = shared_from_this();

        // P15 (ADR-0280): shed BEFORE dispatching. Checked after routing so a 404 is still a 404
        // -- an unroutable request is a client error, not load worth protecting against -- but
        // before the handler is posted, because the whole point is to spend less on a shed request
        // than on a served one.
        if (rate_limit_ != nullptr && !rate_limit_->try_acquire()) {
            // P12 (ADR-0282): shedding is a business-visible condition, not just an internal
            // decision -- an NF at its ceiling is refusing real traffic, and an operator needs to
            // see it without reading logs. One counter per process, created on first shed.
            static auto shed_counter = sbi_core::get_meter("sbi_core")
                                           ->CreateUInt64Counter("sbi_requests_shed_total",
                                                                 "Requests shed by the configured "
                                                                 "TPS ceiling (P15)");
            shed_counter->Add(1);
            Response resp;
            resp.status = 503;
            resp.headers.emplace("content-type", "application/problem+json");
            // Retry-After is plain HTTP (RFC 9110 §10.2.3), not a 3GPP addition: TS 29.571 defines
            // the 503 + ProblemDetails shape but no retry hint, so this is standard HTTP
            // semantics layered on the spec's own status, and is called out as such.
            resp.headers.emplace("retry-after", "1");
            resp.body = R"({"status":503,"title":"Service Unavailable",)"
                        R"("detail":"This NF is shedding load above its configured TPS ceiling"})";
            boost::asio::post(strand_, [self, stream_id, resp = std::move(resp)]() mutable {
                self->submit_response(stream_id, std::move(resp));
            });
            return;
        }

        if (matched_handler == nullptr) {
            // REVIEW-5ae0ef1 SBI-04, TS 29.500 5.2.7.2: a method no resource of this NF supports
            // is 501; a resource that exists but not for this method is 405 with Allow; only an
            // unknown resource is 404.
            bool method_known = false;
            std::set<std::string> allowed;
            for (const auto& route : routes_) {
                method_known = method_known || route.method == "*" || route.method == req->method;
                std::map<std::string, std::string> ignored;
                if (try_match(route,
                              route.method == "*" ? req->method : route.method,
                              segments,
                              ignored)) {
                    allowed.insert(route.method == "*" ? req->method : route.method);
                }
            }
            Response resp;
            resp.headers.emplace("content-type", "application/problem+json");
            if (!method_known) {
                resp.status = 501;
                resp.body = R"({"status":501,"title":"Not Implemented",)"
                            R"("detail":"This NF supports this method on no resource"})";
            } else if (!allowed.empty()) {
                resp.status = 405;
                std::string allow;
                for (const auto& m : allowed) {
                    allow += (allow.empty() ? "" : ", ") + m;
                }
                resp.headers.emplace("allow", allow);
                resp.body = R"({"status":405,"title":"Method Not Allowed",)"
                            R"("detail":"This resource does not support this method"})";
            } else {
                resp.status = 404;
                resp.body = R"({"status":404,"title":"Not Found",)"
                            R"("detail":"No route matches this method/path"})";
            }
            boost::asio::post(strand_, [self, stream_id, resp = std::move(resp)]() mutable {
                self->submit_response(stream_id, std::move(resp));
            });
            return;
        }
        // Duplicate member names in a JSON body are rejected before any handler sees it (TS 33.117
        // as recorded in ADR-0354; ADR-0476): the handler's parser would silently keep the last
        // one.
        if (!req->body.empty()) {
            std::string content_type;
            if (const auto ct = req->headers.find("content-type"); ct != req->headers.end()) {
                content_type = ct->second;
            }
            const auto is_json = content_type.rfind("application/json", 0) == 0 ||
                                 content_type.find("+json") != std::string::npos;
            if (is_json && json_has_duplicate_keys(req->body)) {
                Response resp;
                resp.status = 400;
                resp.headers.emplace("content-type", "application/problem+json");
                resp.body = R"({"status":400,"title":"Bad Request",)"
                            R"("detail":"a JSON object in the request body repeats a member name",)"
                            R"("cause":"INVALID_MSG_FORMAT"})"; // TS 29.500 Table 5.2.7.2-1
                boost::asio::post(strand_, [self, stream_id, resp = std::move(resp)]() mutable {
                    self->submit_response(stream_id, std::move(resp));
                });
                return;
            }
        }
        boost::asio::post(
            ioc_,
            [self,
             stream_id,
             req,
             handler = *matched_handler,
             authorizer,
             told = told_->get(),
             route = std::move(matched_route)]() {
                // The API boundary (CLAUDE.md: exceptions only here). A handler that throws -- a
                // datastore client losing its connection mid-request is the realistic case,
                // ADR-0360
                // -- answers a TS 29.500 ProblemDetails 500 for that one request. Before this, the
                // exception escaped io_context::run() and took the whole NF down with it.
                //
                // ADR-0449: PoolExhaustedError is caught FIRST, ahead of the generic std::exception
                // catch below (it derives from std::runtime_error, so order matters), so that it is
                // logged as an exhausted pool rather than as a failed handler. It answers 500
                // SYSTEM_FAILURE: TS 29.500 table 5.2.7.2-1 gives that cause 500, and its 503
                // causes (NF_CONGESTION, NF_SERVICE_CONGESTION) are for overload control, which
                // this is not (ADR-0807 finding 2, user decision 2026-12-18; it answered 503
                // before).
                Response resp;
                try {
                    // ADR-0499: authorization runs here, on the worker pool, not on the
                    // connection's strand -- a signature check is the costliest step before the
                    // handler.
                    auto verdict = authorizer ? authorizer->authorize(*req) : Authorization{};
                    if (verdict.rejection) {
                        resp = std::move(*verdict.rejection);
                    } else {
                        req->token_sub = std::move(verdict.sub); // ADR-0535
                        req->token_owner = std::move(verdict.owner);
                        resp = told ? told->serve(*req, route, handler) : handler(*req);
                    }
                } catch (const nf_config::PoolExhaustedError& e) {
                    spdlog::warn("sbi-core: handler for {} {} hit an exhausted connection pool: {}",
                                 req->method,
                                 req->path,
                                 e.what());
                    resp.status = 500;
                    resp.headers.emplace("content-type", "application/problem+json");
                    resp.body =
                        R"({"status":500,"title":"Internal Server Error",)"
                        R"("detail":"connection pool temporarily exhausted, retry shortly",)"
                        R"("cause":"SYSTEM_FAILURE"})"; // TS 29.500 Table 5.2.7.2-1
                } catch (const std::exception& e) {
                    spdlog::error(
                        "sbi-core: handler for {} {} threw: {}", req->method, req->path, e.what());
                    resp.status = 500;
                    resp.headers.emplace("content-type", "application/problem+json");
                    resp.body =
                        R"({"status":500,"title":"Internal Server Error",)"
                        R"("detail":"request handler failed","cause":"SYSTEM_FAILURE"})"; // TS 29.500
                                                                                          // Table 5.2.7.2-1
                }
                boost::asio::post(self->strand_,
                                  [self, stream_id, resp = std::move(resp)]() mutable {
                                      self->submit_response(stream_id, std::move(resp));
                                  });
            });
    }

    // Runs on strand_ (posted from handle_request_complete above, possibly from a different
    // worker thread than the one that ran the handler) -- the only place besides do_read/do_write
    // that touches session_/streams_, so it must stay strand-serialized against those.
    void submit_response(std::int32_t stream_id, Response resp) {
        auto it = streams_.find(stream_id);
        if (it == streams_.end()) {
            // Stream already closed (e.g. client reset it) while the handler was running off
            // strand_ -- nothing to submit a response for.
            return;
        }
        StreamContext& ctx = it->second;
        nf_config::NodeFacts::instance().answered(resp.status); // ADR-1022

        // REVIEW-5ae0ef1 SBI-05: every YAML describes Location as "{apiRoot}/<path>" (e.g.
        // TS29503_Nudm_EE.yaml), an absolute URI. A handler's bare path is made absolute here,
        // once for all NFs: apiRoot = https://<the :authority this request reached the NF at>
        // (TS 29.501 4.4.1). A Location that is already absolute is left alone.
        for (auto& [name, value] : resp.headers) {
            if (name == "location" && value.starts_with('/') && !ctx.authority.empty()) {
                value = "https://" + ctx.authority + value;
            }
        }

        ctx.response_body = std::move(resp.body);
        ctx.response_offset = 0;

        std::vector<std::string> status_str_storage;
        status_str_storage.push_back(std::to_string(resp.status));

        std::vector<nghttp2_nv> nva;
        nva.push_back(make_nv(":status", status_str_storage.back()));
        for (const auto& [name, value] : resp.headers) {
            nva.push_back(make_nv(name, value));
        }

        nghttp2_data_provider data_prd{};
        data_prd.read_callback = &Connection::on_read_response_body;

        nghttp2_submit_response(session_,
                                stream_id,
                                nva.data(),
                                nva.size(),
                                ctx.response_body.empty() ? nullptr : &data_prd);
        if (moving_on_ && !goaway_sent_) {
            goaway_sent_ = true;
            nghttp2_submit_goaway(session_,
                                  NGHTTP2_FLAG_NONE,
                                  nghttp2_session_get_last_proc_stream_id(session_),
                                  NGHTTP2_NO_ERROR,
                                  nullptr,
                                  0);
        }
        do_write();
    }

    // string_view, not const std::string&: a const-ref parameter bound to a string literal (e.g.
    // make_nv(":status", ...)) would materialize a temporary std::string that's destroyed at the
    // end of the full expression, leaving the returned nghttp2_nv's pointer dangling into freed
    // stack memory by the time nghttp2_submit_response's caller actually reads it. ASan caught this
    // in CI (stack-use-after-scope, ":status" is 7 bytes -- matched the reported read size
    // exactly). string_view has no such trap: it just wraps whatever storage the caller already
    // owns (a literal's static storage, or resp.headers'/status_str_storage's buffers).
    static nghttp2_nv make_nv(std::string_view name, std::string_view value) {
        nghttp2_nv nv{};
        nv.name = reinterpret_cast<std::uint8_t*>(const_cast<char*>(name.data()));
        nv.value = reinterpret_cast<std::uint8_t*>(const_cast<char*>(value.data()));
        nv.namelen = name.size();
        nv.valuelen = value.size();
        nv.flags = NGHTTP2_NV_FLAG_NONE;
        return nv;
    }

    static ssize_t on_read_response_body(nghttp2_session* /*session*/,
                                         std::int32_t stream_id,
                                         std::uint8_t* buf,
                                         std::size_t length,
                                         std::uint32_t* data_flags,
                                         nghttp2_data_source* /*source*/,
                                         void* user_data) {
        auto* self = static_cast<Connection*>(user_data);
        auto it = self->streams_.find(stream_id);
        if (it == self->streams_.end()) {
            *data_flags |= NGHTTP2_DATA_FLAG_EOF;
            return 0;
        }
        StreamContext& ctx = it->second;
        const std::size_t remaining = ctx.response_body.size() - ctx.response_offset;
        const std::size_t n = std::min(remaining, length);
        std::memcpy(buf, ctx.response_body.data() + ctx.response_offset, n);
        ctx.response_offset += n;
        if (ctx.response_offset >= ctx.response_body.size()) {
            *data_flags |= NGHTTP2_DATA_FLAG_EOF;
        }
        return static_cast<ssize_t>(n);
    }

    static int
    on_begin_headers(nghttp2_session* /*session*/, const nghttp2_frame* frame, void* user_data) {
        if (frame->hd.type != NGHTTP2_HEADERS || frame->headers.cat != NGHTTP2_HCAT_REQUEST) {
            return 0;
        }
        auto* self = static_cast<Connection*>(user_data);
        self->streams_.emplace(frame->hd.stream_id, StreamContext{});
        return 0;
    }

    static int on_header(nghttp2_session* /*session*/,
                         const nghttp2_frame* frame,
                         const std::uint8_t* name,
                         std::size_t namelen,
                         const std::uint8_t* value,
                         std::size_t valuelen,
                         std::uint8_t /*flags*/,
                         void* user_data) {
        if (frame->hd.type != NGHTTP2_HEADERS || frame->headers.cat != NGHTTP2_HCAT_REQUEST) {
            return 0;
        }
        auto* self = static_cast<Connection*>(user_data);
        auto it = self->streams_.find(frame->hd.stream_id);
        if (it == self->streams_.end()) {
            return 0;
        }
        const std::string name_str(reinterpret_cast<const char*>(name), namelen);
        const std::string value_str(reinterpret_cast<const char*>(value), valuelen);
        if (name_str == ":method") {
            it->second.method = value_str;
        } else if (name_str == ":path") {
            it->second.path = value_str;
        } else if (name_str == ":authority") {
            it->second.authority = value_str;
        } else if (!name_str.empty() && name_str.front() != ':') {
            it->second.headers.emplace(name_str, value_str);
        }
        return 0;
    }

    static int on_data_chunk_recv(nghttp2_session* /*session*/,
                                  std::uint8_t /*flags*/,
                                  std::int32_t stream_id,
                                  const std::uint8_t* data,
                                  std::size_t len,
                                  void* user_data) {
        auto* self = static_cast<Connection*>(user_data);
        auto it = self->streams_.find(stream_id);
        if (it != self->streams_.end()) {
            StreamContext& ctx = it->second;
            if (ctx.body_too_large) {
                return 0;
            }
            if (ctx.body.size() + len > self->max_body_bytes_) {
                ctx.body_too_large = true;
                std::string().swap(ctx.body);
                return 0;
            }
            ctx.body.append(reinterpret_cast<const char*>(data), len);
        }
        return 0;
    }

    static int
    on_frame_recv(nghttp2_session* /*session*/, const nghttp2_frame* frame, void* user_data) {
        auto* self = static_cast<Connection*>(user_data);
        const bool end_stream = (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) != 0;
        if (frame->hd.type == NGHTTP2_HEADERS && frame->headers.cat == NGHTTP2_HCAT_REQUEST &&
            end_stream) {
            self->handle_request_complete(frame->hd.stream_id);
        } else if (frame->hd.type == NGHTTP2_DATA && end_stream) {
            self->handle_request_complete(frame->hd.stream_id);
        }
        return 0;
    }

    static int on_stream_close(nghttp2_session* /*session*/,
                               std::int32_t stream_id,
                               std::uint32_t /*error_code*/,
                               void* user_data) {
        auto* self = static_cast<Connection*>(user_data);
        self->streams_.erase(stream_id);
        return 0;
    }

    boost::asio::io_context& ioc_;
    std::shared_ptr<ServerTls> tls_; // before socket_, which uses its context
    const CurrentTls& current_tls_;  // the server's
    bool moving_on_ = false;         // the TLS files changed since the handshake
    bool goaway_sent_ = false;
    SslStream socket_;
    boost::asio::strand<boost::asio::io_context::executor_type> strand_;
    const std::vector<Route>& routes_;
    // P15 (ADR-0280): owned by Server::Impl and shared by every connection, so the ceiling is the
    // NF's, not one client's. Null when no limit is configured.
    TokenBucket* rate_limit_ = nullptr;
    nghttp2_session* session_ = nullptr;
    std::array<std::uint8_t, 65536> read_buf_{};
    std::vector<std::uint8_t> write_buf_;
    bool socket_op_in_flight_ = false;
    bool write_pending_ = false;
    bool read_in_flight_ = false; // ADR-0667, see do_read()
    // Set once in capture_peer_identity() on the strand before any stream exists; read-only after.
    std::string peer_cert_cn_;
    std::string peer_cert_issuer_cn_;
    std::string peer_address_;
    std::vector<std::string> peer_cert_dns_names_;
    const std::vector<TlsExport>& exporters_;
    std::shared_ptr<const Authorizer> authorizer_;
    const Told* told_;
    std::size_t max_body_bytes_;
    std::map<std::string, std::vector<std::uint8_t>> tls_exports_;
    std::uint16_t tls_cipher_suite_ = 0;
    std::unordered_map<std::int32_t, StreamContext> streams_;
};

} // namespace

namespace {

// Every certificate, and every revocation list, of the PEM text.
void trust(X509_STORE* store, const TlsMaterial& files) {
    const std::unique_ptr<BIO, decltype(&BIO_free)> ca(
        BIO_new_mem_buf(files.ca.data(), static_cast<int>(files.ca.size())), &BIO_free);
    while (X509* cert = PEM_read_bio_X509(ca.get(), nullptr, nullptr, nullptr)) {
        X509_STORE_add_cert(store, cert);
        X509_free(cert);
    }
    if (!files.crl.empty()) {
        const std::unique_ptr<BIO, decltype(&BIO_free)> list(
            BIO_new_mem_buf(files.crl.data(), static_cast<int>(files.crl.size())), &BIO_free);
        while (X509_CRL* crl = PEM_read_bio_X509_CRL(list.get(), nullptr, nullptr, nullptr)) {
            X509_STORE_add_crl(store, crl);
            X509_CRL_free(crl);
        }
        X509_STORE_set_flags(store, X509_V_FLAG_CRL_CHECK | X509_V_FLAG_CRL_CHECK_ALL);
    }
    ERR_clear_error(); // the loops end with "no more PEM"
}

boost::asio::ssl::context make_server_ssl_context(const TlsConfig& tls, const TlsMaterial& files) {
    // tlsv13_server, not the generic tlsv13: restricts the negotiable method set to TLS 1.3 server
    // mode specifically. Combined with no SSLv3/TLS1.0-1.2 context ever being constructed, there is
    // no downgrade path -- this is enforced by which OpenSSL method table gets selected, not just a
    // set_options() flag that could be forgotten.
    // ADR-0478: with the opt-in floor "1.2" a generic server context is used instead, with SSLv2/3
    // and TLS 1.0/1.1 disabled and the AEAD-ECDHE-only TLS 1.2 cipher list.
    const bool allow_tls12 = min_tls_version() == MinTlsVersion::v1_2;
    boost::asio::ssl::context ctx(allow_tls12 ? boost::asio::ssl::context::tls_server
                                              : boost::asio::ssl::context::tlsv13_server);
    if (allow_tls12) {
        ctx.set_options(boost::asio::ssl::context::default_workarounds |
                        boost::asio::ssl::context::no_sslv2 | boost::asio::ssl::context::no_sslv3 |
                        boost::asio::ssl::context::no_tlsv1 |
                        boost::asio::ssl::context::no_tlsv1_1);
        SSL_CTX_set_min_proto_version(ctx.native_handle(), TLS1_2_VERSION);
        SSL_CTX_set_cipher_list(ctx.native_handle(), kTls12CipherList);
    }

    try {
        ctx.use_certificate_chain(boost::asio::buffer(files.cert));
        ctx.use_private_key(boost::asio::buffer(files.key), boost::asio::ssl::context::pem);
        trust(SSL_CTX_get_cert_store(ctx.native_handle()), files);
    } catch (const boost::system::system_error& e) {
        throw std::runtime_error("sbi-core: failed to load TLS material (cert=" + tls.cert_path +
                                 ", key=" + tls.key_path + ", ca=" + tls.ca_path +
                                 "): " + e.what());
    }

    // mTLS: require a client certificate and verify it against the CA above. No anonymous/
    // unauthenticated clients accepted -- see docs/DECISIONS.md ADR-0011. The one exception is an
    // explicit opt-out for an API whose specification mandates server-only TLS (ADR-0794, the
    // CCF's onboarding listener): no certificate is requested, so none is verified or captured.
    if (tls.require_client_cert) {
        ctx.set_verify_mode(boost::asio::ssl::verify_peer |
                            boost::asio::ssl::verify_fail_if_no_peer_cert);
    } else {
        ctx.set_verify_mode(boost::asio::ssl::verify_none);
    }
    if (tls.verify) {
        ctx.set_verify_callback(
            [verify = tls.verify](bool preverified, boost::asio::ssl::verify_context& vc) {
                return verify(preverified, vc.native_handle());
            });
    }

    // Real, pre-existing OpenSSL requirement this project never hit until real server concurrency
    // (ADR-0239) made it possible for two connections' handshakes/session-cache writes to race:
    // OpenSSL refuses to cache/complete a session under peer-cert verification unless an
    // application-defined session id context is set (its own documented anti-cross-context-
    // session-reuse safeguard), failing the handshake outright with "session id context
    // uninitialized" otherwise. One SSL_CTX per NF process, so any fixed, non-empty byte string is
    // sufficient -- doesn't need to be unique across processes.
    constexpr unsigned char kSessionIdContext[] = "5gc-sbi-core";
    SSL_CTX_set_session_id_context(
        ctx.native_handle(), kSessionIdContext, sizeof(kSessionIdContext) - 1);

    SSL_CTX_set_alpn_select_cb(ctx.native_handle(), alpn_select_callback, nullptr);

    return ctx;
}

} // namespace

class Server::Impl {
public:
    Impl(boost::asio::io_context& ioc, std::string address, unsigned short port, TlsConfig tls)
        : ioc_(ioc),
          acceptor_(ioc,
                    boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address(address), port)),
          tls_config_(std::move(tls)), files_(tls_config_) {
        const auto files = files_.current();
        if (!files) {
            throw std::runtime_error("sbi-core: failed to load TLS material (cert=" +
                                     tls_config_.cert_path + ", key=" + tls_config_.key_path +
                                     ", ca=" + tls_config_.ca_path + "): " + files_.error());
        }
        tls_ = make_tls(*files);
    }

    // The TLS files as they are now (ADR-0875).
    std::shared_ptr<ServerTls> current_tls() {
        const auto files = files_.current();
        const std::lock_guard lock(tls_mutex_);
        if (files->generation > tls_->generation && files->generation != unusable_) {
            try {
                tls_ = make_tls(*files);
            } catch (const std::exception& e) {
                spdlog::error("sbi-core: the new TLS files are not usable: {}", e.what());
                unusable_ = files->generation; // not tried again
            }
        }
        return tls_;
    }

    void add_route(std::string method, std::string path_pattern, Handler handler, RouteAuth auth) {
        std::transform(method.begin(), method.end(), method.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        auto segments = split_path(path_pattern);
        routes_.push_back(Route{std::move(method),
                                std::move(segments),
                                std::move(handler),
                                auth,
                                std::move(path_pattern)});
    }

    std::vector<std::pair<std::string, std::string>> route_patterns() const {
        std::vector<std::pair<std::string, std::string>> out;
        for (const auto& route : routes_) {
            out.emplace_back(route.method, route.path_pattern);
        }
        return out;
    }

    void set_interceptor(const Interceptor& interceptor) {
        for (auto& route : routes_) {
            route.handler = [interceptor, pattern = route.path_pattern, handler = route.handler](
                                const Request& req) { return interceptor(req, pattern, handler); };
        }
    }

    void set_authorizer(std::shared_ptr<const Authorizer> authorizer) {
        authorizer_ = std::move(authorizer);
        if (authorizer_ != nullptr && !authorizer_->nf_instance_id().empty()) {
            nf_instance_id_ = authorizer_->nf_instance_id();
        }
    }
    void set_nf_instance_id(std::string id) { nf_instance_id_ = std::move(id); }

    void set_tls_exporters(std::vector<TlsExport> exporters) { exporters_ = std::move(exporters); }

    void start() {
        if (const char* setting = std::getenv("SBI_TOLD_PARAMETERS"); setting != nullptr) {
            const auto parsed = nlohmann::json::parse(setting, nullptr, false);
            try {
                set_told_parameters(
                    parsed.at("setting"), parsed.at("nrf_base_url").get<std::string>(), false);
            } catch (const std::exception& e) {
                spdlog::error("sbi-core: nothing is told to the CHF: {}", e.what());
            }
        }
        do_accept();
    }

    // `all`: each operation has to be one of this server; else those of another one are left out,
    // since a program can have several servers.
    void set_told_parameters(const nlohmann::json& setting, const std::string& nrf_base, bool all) {
        const std::lock_guard lock(told_mutex_);
        const auto text = setting.dump() + nrf_base;
        if (text == told_setting_) {
            return;
        }
        auto mine = setting;
        nlohmann::json rules = nlohmann::json::array();
        const auto parsed = parse_told_parameters(setting);
        for (std::size_t i = 0; i < parsed.size(); ++i) {
            const auto protocol =
                std::ranges::find(told_protocols_, parsed[i].method, &ToldProtocol::name);
            std::optional<std::string> unknown;
            for (const auto* source : {&parsed[i].parameter, &parsed[i].subject}) {
                constexpr std::string_view kMessage = "message:";
                if (protocol != told_protocols_.end() && !unknown.has_value() &&
                    source->starts_with(kMessage)) {
                    unknown = protocol->unknown(parsed[i].route, source->substr(kMessage.size()));
                }
            }
            if (unknown.has_value() && all) {
                throw std::runtime_error("told_parameters: " + *unknown);
            }
            const bool here =
                protocol != told_protocols_.end()
                    ? !unknown.has_value()
                    : std::ranges::any_of(routes_, [&](const Route& route) {
                          return route.path_pattern == parsed[i].route &&
                                 (route.method == parsed[i].method || route.method == "*");
                      });
            if (here) {
                rules.push_back(setting.at("rules")[i]);
            } else if (all) {
                throw std::runtime_error("told_parameters: there is no operation " +
                                         parsed[i].method + " " + parsed[i].route);
            } else {
                spdlog::warn("told_parameters: this server has no operation {} {}",
                             parsed[i].method,
                             parsed[i].route);
            }
        }
        mine["rules"] = std::move(rules);
        auto next = ToldParameters::make(mine, nrf_base, nf_instance_id_, tls_config_);
        if (next) {
            spdlog::info("told_parameters: {} parameters are told to the CHF",
                         next->rules().size());
        }
        told_.set(std::move(next));
        told_setting_ = text;
    }

    void add_told_protocol(ToldProtocol protocol) {
        told_protocols_.push_back(std::move(protocol));
    }
    std::shared_ptr<const ToldParameters> told_parameters() const { return told_.get(); }

    unsigned short local_port() const { return acceptor_.local_endpoint().port(); }

private:
    void do_accept() {
        acceptor_.async_accept(
            [this](boost::system::error_code ec, boost::asio::ip::tcp::socket socket) {
                if (!ec) {
                    // TCP_NODELAY (ADR-0244). Boost.Asio does NOT set this by default, so every
                    // accepted connection had Nagle's algorithm enabled: a small response whose
                    // final segment is under the MSS sits in the kernel waiting either for more
                    // data or for the peer's ACK, which the peer's own delayed-ACK timer holds
                    // back. Measured with tools/sbi-loadgen against a real nrf before this line
                    // existed: p99 ~50ms against a p50 of 0.3-0.7ms at low concurrency, with the
                    // stall vanishing at concurrency 32 (where there is always more data queued,
                    // so Nagle never waits) -- the classic signature, and confirmed by the
                    // before/after numbers in ADR-0244 rather than assumed from the shape.
                    // SBI responses are exactly the small-message pattern Nagle penalises, and
                    // every NF is both a server and a client of other NFs, so this compounds
                    // across a call chain.
                    boost::system::error_code nodelay_ec;
                    socket.set_option(boost::asio::ip::tcp::no_delay(true), nodelay_ec);
                    if (nodelay_ec) {
                        // Non-fatal: a connection with Nagle still on is slow, not broken.
                        spdlog::warn("sbi: could not set TCP_NODELAY: {}", nodelay_ec.message());
                    }
                    auto conn = std::make_shared<Connection>(ioc_,
                                                             std::move(socket),
                                                             current_tls(),
                                                             current_tls_,
                                                             routes_,
                                                             &rate_limit_,
                                                             exporters_,
                                                             authorizer_,
                                                             &told_,
                                                             max_body_bytes_);
                    conn->start();
                }
                do_accept();
            });
    }

    boost::asio::io_context& ioc_;
    boost::asio::ip::tcp::acceptor acceptor_;
    std::shared_ptr<ServerTls> make_tls(const TlsMaterial& files) const {
        return std::make_shared<ServerTls>(
            make_server_ssl_context(tls_config_, files), files.generation, tls_config_.verify);
    }

    const TlsConfig tls_config_;
    TlsFiles files_;
    std::mutex tls_mutex_;
    std::shared_ptr<ServerTls> tls_;
    std::uint64_t unusable_ = 0;
    const Connection::CurrentTls current_tls_ = [this] { return current_tls(); };
    std::vector<Route> routes_;
    std::vector<TlsExport> exporters_;
    std::shared_ptr<const Authorizer> authorizer_;
    std::string nf_instance_id_;
    Told told_;
    std::mutex told_mutex_;
    std::string told_setting_;
    std::vector<ToldProtocol> told_protocols_;
    TokenBucket rate_limit_;
    std::size_t max_body_bytes_ = default_max_body_bytes();

public:
    void set_max_body_bytes(std::size_t max_bytes) { max_body_bytes_ = max_bytes; }

    void set_tps_limit(double sustained_tps, double burst_capacity) {
        rate_limit_.set(sustained_tps, burst_capacity);
    }

    std::uint64_t shed_count() const { return rate_limit_.shed_count(); }
};

Server::Server(boost::asio::io_context& ioc,
               std::string address,
               unsigned short port,
               TlsConfig tls)
    : impl_(std::make_unique<Impl>(ioc, std::move(address), port, std::move(tls))) {}

Server::~Server() = default;

void Server::set_tps_limit(double sustained_tps, double burst_capacity) {
    impl_->set_tps_limit(sustained_tps, burst_capacity);
}

std::vector<std::pair<std::string, std::string>> Server::route_patterns() const {
    return impl_->route_patterns();
}

void Server::set_interceptor(const Interceptor& interceptor) {
    impl_->set_interceptor(interceptor);
}

void Server::set_max_body_bytes(std::size_t max_bytes) {
    impl_->set_max_body_bytes(max_bytes);
}

std::uint64_t Server::shed_count() const {
    return impl_->shed_count();
}

void Server::set_tls_exporters(std::vector<TlsExport> exporters) {
    impl_->set_tls_exporters(std::move(exporters));
}

void Server::add_route(std::string method,
                       std::string path_pattern,
                       Handler handler,
                       RouteAuth auth) {
    impl_->add_route(std::move(method), std::move(path_pattern), std::move(handler), auth);
}

void Server::add_told_protocol(ToldProtocol protocol) {
    impl_->add_told_protocol(std::move(protocol));
}

void Server::set_nf_instance_id(std::string id) {
    impl_->set_nf_instance_id(std::move(id));
}

std::shared_ptr<const ToldParameters> Server::told_parameters() const {
    return impl_->told_parameters();
}

void Server::set_told_parameters(const nlohmann::json& setting, const std::string& nrf_base) {
    impl_->set_told_parameters(setting, nrf_base, true);
}

void Server::set_authorizer(std::shared_ptr<const Authorizer> authorizer) {
    impl_->set_authorizer(std::move(authorizer));
}

void Server::start() {
    impl_->start();
}

unsigned short Server::local_port() const {
    return impl_->local_port();
}

} // namespace sbi_core::http2
