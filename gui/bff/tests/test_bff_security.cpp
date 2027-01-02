// oam-gui-bff security tests (ADR-0423, ADR-0424, ADR-0425).
//
// Everything real except the far ends: real TLS 1.3 + mTLS on every leg (two independent roots,
// make_test_pki.sh), the real route table, the real IamStore against a PRIVATE PostgreSQL database
// built from deploy/db/operator_iam/*.sql (dropped afterwards), a fake OIDC IdP that signs real
// ES256 ID tokens, and a fake upstream standing in for product-catalog + provisioning. The BFF
// connects to the database as the least-privileged `oam_gui_bff` role, exactly as deployed.
//
// What the owner required these tests to prove:
//   * an agent cannot see or create customers / orders outside their shop;
//   * a maker cannot approve their own request (BFF and DB both refuse);
//   * SIM keys never appear in any response, log line, audit row or stored payload;
//   * every allowed AND denied action lands in the audit trail.
//
// Ports: 2874x on loopback -- outside the 7700-7899 / 9400-9499 ranges the NFs and CI use, and
// below the kernel ephemeral range (32768+), where an outgoing connection can squat a port.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <jwt-cpp/jwt.h>
#include <jwt-cpp/traits/nlohmann-json/traits.h>
#include <mutex>
#include <pqxx/pqxx>
#include <regex>
#include <sstream>
#include <thread>
#include <unistd.h>
#include <vector>

#include "../../../bss/node-config/src/routes.hpp"
#include "../../../tests/conformance/node_config_memory.hpp"
#include "auth.hpp"
#include "bff.hpp"
#include "config_mgmt.hpp"
#include "iam.hpp"
#include "util.hpp"

#include <gtest/gtest.h>

#ifndef TEST_PKI_SCRIPT
#error "TEST_PKI_SCRIPT must be defined by CMake"
#endif

namespace {

namespace fs = std::filesystem;
using nlohmann::json;
using sbi_core::http2::Client;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::ClientResponse;
using sbi_core::http2::Request;
using sbi_core::http2::Response;
using sbi_core::http2::Server;
using sbi_core::http2::TlsConfig;
using namespace oam_gui_bff;

constexpr unsigned short kUpstreamPort = 28741;
constexpr unsigned short kIdpPort = 28742;
constexpr unsigned short kNodeConfigPort = 28744;
constexpr unsigned short kBffPort = 28743;
constexpr unsigned short kDeadPort = 28744;

constexpr const char* kIssuer = "https://127.0.0.1:28742/realm";
constexpr const char* kSecretK = "0123456789ABCDEF0123456789ABCDEF";
constexpr const char* kSecretOpc = "FEDCBA9876543210FEDCBA9876543210";

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

class RunningServer {
public:
    RunningServer(unsigned short port, TlsConfig tls) : server_(ioc_, "127.0.0.1", port, tls) {}
    Server& server() { return server_; }
    void start() {
        server_.start();
        for (int i = 0; i < 3; ++i)
            threads_.emplace_back([this] { ioc_.run(); });
    }
    ~RunningServer() {
        ioc_.stop();
        for (auto& t : threads_)
            t.join();
    }

private:
    boost::asio::io_context ioc_;
    Server server_;
    std::vector<std::thread> threads_;
};

// ---- the private database ----------------------------------------------------------------------

struct Db {
    std::string admin_base; // postgresql://<superuser>@host:port/
    std::string name;
    std::string admin_url() const { return admin_base + name; }
    std::string bff_url() const {
        return std::regex_replace(admin_base, std::regex("//[^@/]+@"), "//oam_gui_bff@") + name;
    }
};

Db make_db() {
    const char* env =
        std::getenv("TEST_POSTGRES_URL"); // CI: postgresql://postgres@localhost:15434/charging
    const std::string url = env ? env : "postgresql://postgres@127.0.0.1:5434/postgres";
    std::smatch m;
    const std::regex re("^(postgres(?:ql)?://[^/]+/)[^?]*$");
    if (!std::regex_match(url, m, re))
        throw std::runtime_error("unparseable TEST_POSTGRES_URL");
    Db db{m[1].str(), "oam_iam_test_" + std::to_string(::getpid())};
    pqxx::connection admin(db.admin_base + "postgres");
    pqxx::nontransaction n(admin);
    n.exec("DROP DATABASE IF EXISTS " + db.name);
    n.exec("CREATE DATABASE " + db.name);
    pqxx::connection c(db.admin_url());
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(IAM_DDL_DIR))
        files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        if (f.extension() != ".sql")
            continue;
        pqxx::nontransaction t(c);
        t.exec(slurp(f)); // multi-statement, simple-query protocol
    }
    // Test organisation: hq > retail > dealer1 > {shop-a, shop-b}; plus back office.
    pqxx::nontransaction t(c);
    t.exec(R"SQL(
        SET search_path = iam;
        INSERT INTO org_unit(id, kind, parent_id, name) VALUES
          ('retail','CHANNEL','hq','Retail'), ('dealer1','DEALER','retail','Dealer 1'),
          ('shop-a','SHOP','dealer1','Shop A'), ('shop-b','SHOP','dealer1','Shop B'),
          ('bo','BACK_OFFICE','hq','Back office');
        INSERT INTO operator_user(id, idp_issuer, idp_subject, username, home_org_unit_id) VALUES
          ('u-agent-a', 'https://127.0.0.1:28742/realm', 'sub-agent-a', 'agent.a', 'shop-a'),
          ('u-agent-b', 'https://127.0.0.1:28742/realm', 'sub-agent-b', 'agent.b', 'shop-b'),
          ('u-super',   'https://127.0.0.1:28742/realm', 'sub-super',   'dealer.super', 'dealer1'),
          ('u-pm',      'https://127.0.0.1:28742/realm', 'sub-pm',      'pm', 'hq'),
          ('u-appr',    'https://127.0.0.1:28742/realm', 'sub-appr',    'approver', 'hq'),
          ('u-both',    'https://127.0.0.1:28742/realm', 'sub-both',    'maker.and.checker', 'hq'),
          ('u-cfg',     'https://127.0.0.1:28742/realm', 'sub-cfg',     'cfg.engineer', 'hq'),
          ('u-cfgappr', 'https://127.0.0.1:28742/realm', 'sub-cfgappr', 'cfg.approver', 'hq'),
          ('u-li',      'https://127.0.0.1:28742/realm', 'sub-li',      'li.engineer', 'hq'),
          ('u-liappr',  'https://127.0.0.1:28742/realm', 'sub-liappr',  'li.approver', 'hq'),
          ('u-bo',      'https://127.0.0.1:28742/realm', 'sub-bo',      'back.office', 'bo');
        INSERT INTO operator_user(id, idp_issuer, idp_subject, username, home_org_unit_id,
                                  last_login_at) VALUES
          ('u-dormant', 'https://127.0.0.1:28742/realm', 'sub-dormant', 'dormant', 'shop-a',
           now() - interval '400 days');
        INSERT INTO role_assignment(id, user_id, role_id, org_unit_id) VALUES
          ('ra1','u-agent-a','shop_agent','shop-a'), ('ra2','u-agent-b','shop_agent','shop-b'),
          ('ra3','u-super','shop_supervisor','dealer1'), ('ra4','u-pm','product_manager','hq'),
          ('ra5','u-appr','catalog_approver','hq'),
          -- u-both violates sod-catalog on purpose: the SoD check at grant time is a later
          -- increment, so this proves the four-eyes rule holds even for such a user.
          ('ra6','u-both','product_manager','hq'), ('ra7','u-both','catalog_approver','hq'),
          ('ra8','u-cfg','network_config_engineer','hq'),
          ('ra9','u-cfgappr','network_config_approver','hq'),
          ('ra12','u-li','li_config_engineer','hq'), ('ra13','u-liappr','li_config_approver','hq'),
          ('ra10','u-dormant','shop_agent','shop-a'),
          ('ra11','u-bo','back_office_agent','bo');
    )SQL");
    return db;
}

void drop_db(const Db& db) {
    try {
        pqxx::connection admin(db.admin_base + "postgres");
        pqxx::nontransaction n(admin);
        n.exec("SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE datname = '" +
               db.name + "' AND pid <> pg_backend_pid()");
        n.exec("DROP DATABASE IF EXISTS " + db.name);
    } catch (const std::exception&) {
    }
}

// ---- fixture -----------------------------------------------------------------------------------

class BffSecurity : public ::testing::Test {
protected:
    static inline fs::path pki;
    static inline Db db;
    static inline fs::path config_dir;

    static void SetUpTestSuite() {
        pki = fs::path(TEST_WORK_DIR) / "pki";
        const std::string cmd = std::string("bash ") + TEST_PKI_SCRIPT + " " + pki.string();
        ASSERT_EQ(std::system(cmd.c_str()), 0);
        db = make_db();
        config_dir = fs::path(TEST_WORK_DIR) / "nf-config";
        fs::create_directories(config_dir);
    }
    static void TearDownTestSuite() { drop_db(db); }

    static TlsConfig tls(const std::string& leaf, const std::string& ca) {
        return TlsConfig{(pki / leaf / "cert.pem").string(),
                         (pki / leaf / "key.pem").string(),
                         (pki / (ca + ".crt")).string()};
    }

    // ----- fake IdP -----
    std::mutex idp_mu_;
    std::string expected_challenge_, next_nonce_, next_sub_;
    json next_amr_ = json::array({"pwd", "otp"});
    std::string tamper_nonce_;

    std::string sign_id_token() {
        const auto priv = slurp(pki / "idp-sign" / "key.pem");
        const auto pub = slurp(pki / "idp-sign" / "pub.pem");
        const auto now = std::chrono::system_clock::now();
        auto b =
            jwt::create<jwt::traits::nlohmann_json>()
                .set_type("JWT")
                .set_key_id("k1")
                .set_issuer(kIssuer)
                .set_audience("oam-gui")
                .set_subject(next_sub_)
                .set_issued_at(now)
                .set_expires_at(now + std::chrono::minutes(5))
                .set_payload_claim("nonce",
                                   jwt::basic_claim<jwt::traits::nlohmann_json>(
                                       tamper_nonce_.empty() ? next_nonce_ : tamper_nonce_))
                .set_payload_claim(
                    "sid", jwt::basic_claim<jwt::traits::nlohmann_json>(std::string("idp-sid-1")))
                .set_payload_claim("amr", jwt::basic_claim<jwt::traits::nlohmann_json>(next_amr_));
        return b.sign(jwt::algorithm::es256(pub, priv, "", ""));
    }

    json jwks() {
        const auto der = slurp(pki / "idp-sign" / "pub.der");
        const std::string xy = der.substr(der.size() - 64); // uncompressed point tail: X || Y
        return json{{"keys",
                     json::array({{{"kty", "EC"},
                                   {"crv", "P-256"},
                                   {"kid", "k1"},
                                   {"use", "sig"},
                                   {"alg", "ES256"},
                                   {"x", base64url(xy.substr(0, 32))},
                                   {"y", base64url(xy.substr(32))}}})}};
    }

    // ----- fake upstream (product-catalog + provisioning) -----
    struct Seen {
        std::string method, path, body;
    };
    std::mutex up_mu_;
    std::vector<Seen> seen_;
    std::atomic<int> prices_made_{0};

    void SetUp() override {
        log_ = std::make_shared<std::ostringstream>();
        auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(*log_);
        auto logger = std::make_shared<spdlog::logger>("bff-sec", sink);
        logger->set_level(spdlog::level::trace);
        prev_logger_ = spdlog::default_logger();
        spdlog::set_default_logger(logger);

        std::ofstream(config_dir / "product-catalog.json")
            << json{{"port", 7785},
                    {"db_pool_size", 16},
                    {"advertised_ipv4", "127.0.0.1"},
                    {"sbi_bind_address", "0.0.0.0"},
                    {"metrics_bind_address", "0.0.0.0:9473"},
                    {"database_url", "postgresql://postgres:s3cr3t@127.0.0.1:5434/charging"}}
                   .dump(2);

        static_dir_ = fs::path(TEST_WORK_DIR) / "static";
        fs::create_directories(static_dir_ / "assets");
        std::ofstream(static_dir_ / "index.html") << "<!doctype html><title>OAM</title>";

        upstream_ = std::make_unique<RunningServer>(kUpstreamPort, tls("upstream", "lab"));
        auto& us = upstream_->server();
        const auto rec = [this](const Request& r) {
            std::lock_guard l(up_mu_);
            seen_.push_back({r.method, r.path, r.body});
        };
        us.add_route(
            "POST", std::string(kTmf620Root) + "/productOffering", [rec](const Request& r) {
                rec(r);
                auto j = json::parse(r.body);
                j["id"] = "po-1";
                return Response::json(201, j.dump());
            });
        us.add_route("POST",
                     std::string(kTmf620Root) + "/productOfferingPrice",
                     [this, rec](const Request& r) {
                         rec(r);
                         auto j = json::parse(r.body);
                         if (j.at("name").get<std::string>().ends_with("refused"))
                             return Response::json(400, R"({"code":"400","reason":"no"})");
                         j["id"] = "pp-" + std::to_string(++prices_made_);
                         return Response::json(201, j.dump());
                     });
        us.add_route("DELETE",
                     std::string(kTmf620Root) + "/productOfferingPrice/{id}",
                     [rec](const Request& r) {
                         rec(r);
                         Response gone;
                         gone.status = 204;
                         return gone;
                     });
        us.add_route(
            "PATCH", std::string(kTmf620Root) + "/productOffering/{id}", [rec](const Request& r) {
                rec(r);
                return Response::json(200, r.body);
            });
        // The CHF's own routes ask for a token (ADR-0499).
        us.add_route("POST", "/oauth2/token", [](const Request&) {
            return Response::json(
                200, R"({"access_token":"for-the-chf","token_type":"Bearer","expires_in":300})");
        });
        const auto with_token = [rec](const Request& r, int status, const std::string& body) {
            const auto token = r.headers.find("authorization");
            if (token == r.headers.end() || token->second != "Bearer for-the-chf")
                return Response::json(401, "{}");
            rec(r);
            return Response::json(status, body);
        };
        us.add_route("PUT", "/chf-admin/v1/facts/{subject}/{fact}", [with_token](const Request& r) {
            return with_token(r, 204, "");
        });
        us.add_route("GET", "/chf-admin/v1/facts/{subject}", [with_token](const Request& r) {
            return with_token(r, 200, R"({"load":5})");
        });
        for (const auto* path : {"/purse", "/purse/{purse}/close", "/purse/{purse}/members"}) {
            us.add_route("POST", std::string(kProvisioningRoot) + path, [rec](const Request& r) {
                rec(r);
                return Response::json(200, json{{"purse", "trip"}}.dump());
            });
        }
        us.add_route(
            "POST", std::string(kProvisioningRoot) + "/customerOrder", [rec](const Request& r) {
                rec(r);
                const auto in = json::parse(r.body);
                const std::string supi = in.value("supi", "");
                std::string d;
                for (char ch : supi)
                    if (ch >= '0' && ch <= '9')
                        d += ch;
                // A deliberately LEAKY stand-in: it echoes the whole request back
                // (keys included). The real service never does; the BFF must still
                // keep the keys off the screen and out of the audit trail.
                return Response::json(201,
                                      json{{"orderId", "ord-" + in.value("idempotencyKey", "")},
                                           {"accountId", "acc-" + d},
                                           {"subscriberId", "sub-" + d},
                                           {"supi", supi},
                                           {"msisdn", in.value("msisdn", "")},
                                           {"status", "completed"},
                                           {"echo", in}}
                                          .dump());
            });
        us.add_route(
            "POST", std::string(kProvisioningRoot) + "/companyLimit", [rec](const Request& r) {
                rec(r);
                return Response::json(200, json{{"company", "c-1"}}.dump());
            });
        us.add_route(
            "GET", std::string(kProvisioningRoot) + "/subscriber/{supi}", [](const Request& r) {
                return Response::json(
                    r.path_params.at("supi") == "imsi-999700000000001" ? 200 : 404,
                    R"({"hasCredentials":true,"networks":[{"servingPlmnId":"99970"}]})");
            });
        us.add_route("POST", std::string(kProvisioningRoot) + "/consent", [rec](const Request& r) {
            rec(r);
            return Response::json(200, r.body);
        });
        us.add_route(
            "POST", std::string(kProvisioningRoot) + "/customerChange", [rec](const Request& r) {
                rec(r);
                const auto in = json::parse(r.body);
                return Response::json(200,
                                      json{{"orderId", "ord-" + in.value("idempotencyKey", "")},
                                           {"supi", in.value("supi", "")},
                                           {"status", "completed"}}
                                          .dump());
            });
        us.add_route(
            "GET", std::string(kProvisioningRoot) + "/included/{supi}", [rec](const Request& r) {
                rec(r);
                return Response::json(200, json::array({{{"name", "data"}, {"left", 5}}}).dump());
            });
        us.add_route(
            "GET", std::string(kProvisioningRoot) + "/customerOrder/{id}", [rec](const Request& r) {
                rec(r);
                return Response::json(200,
                                      json{{"id", r.path_params.at("id")},
                                           {"state", "completed"},
                                           {"customerId", "acc-999700000000001"}}
                                          .dump());
            });
        upstream_->start();

        idp_ = std::make_unique<RunningServer>(kIdpPort, tls("idp", "lab"));
        idp_->server().add_route("GET", "/realm/certs", [this](const Request&) {
            return Response::json(200, jwks().dump());
        });
        idp_->server().add_route("POST", "/realm/token", [this](const Request& r) {
            std::lock_guard l(idp_mu_);
            // Parse the form minimally and enforce PKCE the way a real IdP does.
            std::map<std::string, std::string> f;
            std::stringstream ss(r.body);
            std::string kv;
            while (std::getline(ss, kv, '&')) {
                const auto eq = kv.find('=');
                f[kv.substr(0, eq)] = kv.substr(eq + 1);
            }
            if (f["code"] != "code-ok" || f["client_secret"] != "test-secret" ||
                pkce_challenge(f["code_verifier"]) != expected_challenge_) {
                return Response::json(400, R"({"error":"invalid_grant"})");
            }
            return Response::json(200,
                                  json{{"id_token", sign_id_token()},
                                       {"access_token", "opaque"},
                                       {"token_type", "Bearer"}}
                                      .dump());
        });
        idp_->start();

        start_bff("https://127.0.0.1:" + std::to_string(kUpstreamPort));
    }

    void start_bff(const std::string& upstream, bool central = false) {
        bff_.reset();
        iam_ = std::make_unique<IamStore>(db.bff_url(), 4, "test-chain");
        iam_->ensure_audit_partitions();
        OidcConfig oc;
        oc.issuer = kIssuer;
        oc.authorization_endpoint = std::string(kIssuer) + "/auth";
        oc.token_endpoint = std::string(kIssuer) + "/token";
        oc.jwks_uri = std::string(kIssuer) + "/certs";
        oc.client_id = "oam-gui";
        oc.client_secret = "test-secret";
        oc.redirect_uri = "https://127.0.0.1:28743/auth/callback";
        oc.mfa_amr = {"otp"};
        auth_ = std::make_unique<OidcAuthenticator>(oc, *iam_, tls("bff", "lab"));
        services_ = std::make_unique<Client>(tls("bff", "lab"));
        central_ = std::make_unique<CentralSettings>(
            // The first instance of node-config is down.
            std::vector<std::string>{"https://127.0.0.1:1",
                                     "https://127.0.0.1:" + std::to_string(kNodeConfigPort)},
            *services_);
        configs_ = std::make_unique<NfConfigManager>(
            config_dir.string(),
            NF_CONFIG_SCHEMA_DIR,
            std::set<std::string>{central ? "*" : "product-catalog"},
            central ? central_.get() : nullptr);
        chf_token_ = std::make_unique<sbi_core::OAuth2Client>(
            *services_, upstream + "/oauth2/token", "console", "chf-admin", "CHF");
        deps_ = std::make_unique<Deps>(Deps{*services_,
                                            *iam_,
                                            *auth_,
                                            *configs_,
                                            Config{.product_catalog_base_url = upstream,
                                                   .provisioning_base_url = upstream,
                                                   .chf_base_url = upstream,
                                                   .settings_database = db.name,
                                                   .own_database_url = db.bff_url(),
                                                   .static_dir = static_dir_.string()},
                                            chf_token_.get()});
        bff_ = std::make_unique<RunningServer>(kBffPort, tls("bff", "operator"));
        register_routes(bff_->server(), *deps_, load_static_files(static_dir_.string()));
        bff_->start();
    }

    void TearDown() override {
        bff_.reset();
        idp_.reset();
        upstream_.reset();
        spdlog::set_default_logger(prev_logger_);
    }

    // ----- helpers -----
    tl::expected<ClientResponse, std::string>
    call(const std::string& method,
         const std::string& path,
         const std::string& body = "",
         std::multimap<std::string, std::string> headers = {},
         const std::string& terminal = "terminal-shop-a") {
        Client browser(tls(terminal, "lab"));
        auto r = browser.send(ClientRequest{method,
                                            "https://127.0.0.1:" + std::to_string(kBffPort) + path,
                                            std::move(headers),
                                            body});
        if (r)
            bodies_.push_back(r->body);
        return r;
    }
    std::multimap<std::string, std::string> as(const std::string& session, bool write = false) {
        std::multimap<std::string, std::string> h{
            {"cookie", std::string(kSessionCookie) + "=" + session}};
        if (write) {
            h.emplace("content-type", "application/json");
            h.emplace("x-requested-by", "oam-gui");
        }
        return h;
    }
    // A session opened directly in the store (the OIDC path has its own tests below).
    std::string session_for(const std::string& subject, const std::string& terminal) {
        const auto u = iam_->find_user(kIssuer, subject);
        EXPECT_TRUE(u.has_value()) << subject;
        return iam_->create_session(*u, "test", "", "", {"otp"}, terminal, "127.0.0.1", "gtest");
    }
    static std::string header(const ClientResponse& r, const std::string& n) {
        const auto it = r.headers.find(n);
        return it == r.headers.end() ? std::string() : it->second;
    }
    static std::string set_cookie_value(const ClientResponse& r, const std::string& name) {
        const auto [lo, hi] = r.headers.equal_range("set-cookie");
        for (auto it = lo; it != hi; ++it) {
            if (it->second.rfind(name + "=", 0) == 0) {
                const auto v = it->second.substr(name.size() + 1);
                return v.substr(0, v.find(';'));
            }
        }
        return {};
    }
    // Audit rows, read as the superuser (the BFF role could too; the auditor screen will).
    std::vector<json> audit_rows(const std::string& where = "true") {
        pqxx::connection c(db.admin_url());
        pqxx::nontransaction t(c);
        std::vector<json> out;
        for (const auto& r : t.exec("SELECT row_to_json(e)::text FROM iam.audit_export e WHERE " +
                                    where + " ORDER BY chain_seq")) {
            out.push_back(json::parse(r[0].as<std::string>()));
        }
        return out;
    }
    std::size_t count_audit(const std::string& where) { return audit_rows(where).size(); }
    std::vector<Seen> seen() {
        std::lock_guard l(up_mu_);
        return seen_;
    }

    std::shared_ptr<std::ostringstream> log_;
    std::shared_ptr<spdlog::logger> prev_logger_;
    fs::path static_dir_;
    std::vector<std::string> bodies_;
    std::unique_ptr<RunningServer> upstream_, idp_, bff_;
    std::unique_ptr<IamStore> iam_;
    std::unique_ptr<OidcAuthenticator> auth_;
    std::unique_ptr<CentralSettings> central_;
    std::unique_ptr<NfConfigManager> configs_;
    std::unique_ptr<Client> services_;
    std::unique_ptr<sbi_core::OAuth2Client> chf_token_;
    std::unique_ptr<Deps> deps_;
};

std::map<std::string, std::string> query_of(const std::string& url) {
    std::map<std::string, std::string> q;
    std::stringstream ss(url.substr(url.find('?') + 1));
    std::string kv;
    while (std::getline(ss, kv, '&')) {
        const auto eq = kv.find('=');
        q[kv.substr(0, eq)] = kv.substr(eq + 1);
    }
    return q;
}

// ================================== authentication ==============================================

TEST_F(BffSecurity, OidcLoginWithMfaCreatesATerminalBoundSessionAndIsAudited) {
    auto start = call("GET", "/auth/login");
    ASSERT_TRUE(start.has_value()) << start.error();
    ASSERT_EQ(start->status, 302);
    const auto loc = header(*start, "location");
    ASSERT_EQ(loc.rfind(std::string(kIssuer) + "/auth?", 0), 0u) << loc;
    const auto q = query_of(loc);
    EXPECT_EQ(q.at("code_challenge_method"), "S256");
    const std::string login = set_cookie_value(*start, kLoginCookie);
    ASSERT_FALSE(login.empty());
    {
        std::lock_guard l(idp_mu_);
        expected_challenge_ = q.at("code_challenge");
        next_nonce_ = q.at("nonce");
        next_sub_ = "sub-agent-a";
    }
    auto cb = call("GET",
                   "/auth/callback?code=code-ok&state=" + q.at("state"),
                   "",
                   {{"cookie", std::string(kLoginCookie) + "=" + login}});
    ASSERT_TRUE(cb.has_value());
    ASSERT_EQ(cb->status, 200) << cb->body;
    const std::string session = set_cookie_value(*cb, kSessionCookie);
    ASSERT_FALSE(session.empty());

    auto me = call("GET", "/api/me", "", as(session));
    ASSERT_TRUE(me.has_value());
    ASSERT_EQ(me->status, 200) << [&] {
        std::string d;
        for (const auto& row : audit_rows("outcome = 'DENIED'"))
            d += row.dump() + "\n";
        return d;
    }();
    const auto j = json::parse(me->body);
    EXPECT_EQ(j["username"], "agent.a");
    EXPECT_EQ(j["orgUnit"], "shop-a");
    EXPECT_EQ(j["terminal"], "terminal-shop-a");

    EXPECT_EQ(
        count_audit("action = 'auth.login' AND outcome = 'ALLOWED' AND user_id = "
                    "'u-agent-a' AND terminal_cn = 'terminal-shop-a' AND client_ip IS NOT NULL"),
        1u);

    // The same state cannot be replayed.
    auto replay = call("GET",
                       "/auth/callback?code=code-ok&state=" + q.at("state"),
                       "",
                       {{"cookie", std::string(kLoginCookie) + "=" + login}});
    ASSERT_TRUE(replay.has_value());
    EXPECT_EQ(replay->status, 403);

    // The session cookie replayed from ANOTHER terminal is refused and the session is ended.
    auto stolen = call("GET", "/api/me", "", as(session), "terminal-shop-b");
    ASSERT_TRUE(stolen.has_value());
    EXPECT_EQ(stolen->status, 401);
    auto after = call("GET", "/api/me", "", as(session));
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(after->status, 401) << "a hijack attempt must kill the session everywhere";
    EXPECT_EQ(count_audit("action = 'auth.whoami' AND outcome = 'DENIED' AND reason = "
                          "'session presented from a different terminal'"),
              1u);
}

TEST_F(BffSecurity, LoginWithoutMfaEvidenceIsRefusedAndAudited) {
    auto start = call("GET", "/auth/login");
    ASSERT_TRUE(start.has_value());
    const auto q = query_of(header(*start, "location"));
    {
        std::lock_guard l(idp_mu_);
        expected_challenge_ = q.at("code_challenge");
        next_nonce_ = q.at("nonce");
        next_sub_ = "sub-agent-b";
        next_amr_ = json::array({"pwd"});
    }
    auto cb = call(
        "GET",
        "/auth/callback?code=code-ok&state=" + q.at("state"),
        "",
        {{"cookie", std::string(kLoginCookie) + "=" + set_cookie_value(*start, kLoginCookie)}});
    ASSERT_TRUE(cb.has_value());
    EXPECT_EQ(cb->status, 403);
    EXPECT_TRUE(set_cookie_value(*cb, kSessionCookie).empty());
    EXPECT_EQ(count_audit("action = 'auth.login' AND outcome = 'DENIED' AND user_id = "
                          "'u-agent-b' AND reason LIKE 'no MFA evidence%'"),
              1u);
}

TEST_F(BffSecurity, NonceMismatchForeignBrowserAndDormantAccountAreRefused) {
    const auto foreign_before = count_audit(
        "action = 'auth.login' AND reason LIKE 'unknown, expired, replayed or foreign-browser%'");
    const auto attempt = [this](const std::string& sub, bool swap_cookie, bool bad_nonce) {
        auto start = call("GET", "/auth/login");
        const auto q = query_of(header(*start, "location"));
        {
            std::lock_guard l(idp_mu_);
            expected_challenge_ = q.at("code_challenge");
            next_nonce_ = q.at("nonce");
            next_sub_ = sub;
            next_amr_ = json::array({"otp"});
            tamper_nonce_ = bad_nonce ? "not-the-nonce" : "";
        }
        const std::string login =
            swap_cookie ? "another-browser" : set_cookie_value(*start, kLoginCookie);
        return call("GET",
                    "/auth/callback?code=code-ok&state=" + q.at("state"),
                    "",
                    {{"cookie", std::string(kLoginCookie) + "=" + login}});
    };
    EXPECT_EQ(attempt("sub-agent-a", false, true)->status, 403);
    EXPECT_EQ(attempt("sub-agent-a", true, false)->status, 403);
    EXPECT_EQ(attempt("sub-dormant", false, false)->status, 403);
    EXPECT_EQ(attempt("sub-nobody", false, false)->status, 403);
    EXPECT_EQ(count_audit("action = 'auth.login' AND reason = 'id_token nonce mismatch'"), 1u);
    EXPECT_EQ(count_audit("action = 'auth.login' AND reason LIKE 'unknown, expired, replayed or "
                          "foreign-browser%'"),
              foreign_before + 1);
    EXPECT_EQ(count_audit("action = 'auth.login' AND user_id = 'u-dormant' AND reason LIKE "
                          "'account dormant%'"),
              1u);
    EXPECT_EQ(count_audit("action = 'auth.login' AND resource_ref = 'idp-subject/sub-nobody'"), 1u);
    pqxx::connection c(db.admin_url());
    pqxx::nontransaction t(c);
    EXPECT_EQ(t.exec("SELECT status FROM iam.operator_user WHERE id = 'u-dormant'")
                  .one_field()
                  .as<std::string>(),
              "DORMANT");
}

TEST_F(BffSecurity, UnauthenticatedCallsAreDeniedAndAudited) {
    const auto before = count_audit("user_id IS NULL AND outcome = 'DENIED' AND action = "
                                    "'customer_order:create'");
    auto r = call("POST",
                  "/api/provisioning/customerOrder",
                  R"({"supi":"imsi-1"})",
                  {{"content-type", "application/json"}, {"x-requested-by", "oam-gui"}});
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->status, 401);
    EXPECT_EQ(count_audit("user_id IS NULL AND outcome = 'DENIED' AND action = "
                          "'customer_order:create' AND terminal_cn = 'terminal-shop-a'"),
              before + 1);
    EXPECT_TRUE(seen().empty());
}

TEST_F(BffSecurity, AnNfCertificateCannotEvenConnect) {
    auto r = call("GET", "/", "", {}, "rogue-nf");
    EXPECT_FALSE(r.has_value()) << "lab-CA (NF) certificates are not operator terminals";
}

// ================================== shop scope ==================================================

TEST_F(BffSecurity, AnAgentCannotSeeOrCreateCustomersOutsideTheirShop) {
    const auto a = session_for("sub-agent-a", "terminal-shop-a");
    const auto b = session_for("sub-agent-b", "terminal-shop-b");
    const std::string order =
        std::string(
            R"({"supi":"imsi-999700000000001","msisdn":"4670000001","idempotencyKey":"k1",)") +
        R"("sim":{"k":")" + kSecretK + R"(","opc":")" + kSecretOpc + R"("}})";

    auto created = call("POST", "/api/provisioning/customerOrder", order, as(a, true));
    ASSERT_TRUE(created.has_value());
    ASSERT_EQ(created->status, 201) << created->body;
    const auto cj = json::parse(created->body);
    EXPECT_EQ(cj["orderId"], "ord-shop-a.k1") << "idempotency keys are namespaced per unit";
    EXPECT_EQ(cj["supi"], "****************0001") << "PII masked by default";
    EXPECT_EQ(cj["accountId"], "***************0001");

    // Agent B: reading A's order is indistinguishable from a missing one.
    auto peek =
        call("GET", "/api/provisioning/customerOrder/ord-shop-a.k1", "", as(b), "terminal-shop-b");
    ASSERT_TRUE(peek.has_value());
    EXPECT_EQ(peek->status, 404);
    // Agent B: onboarding the same subscriber (A's customer) is refused before any forwarding.
    const auto forwarded_before = seen().size();
    auto steal =
        call("POST", "/api/provisioning/customerOrder", order, as(b, true), "terminal-shop-b");
    ASSERT_TRUE(steal.has_value());
    EXPECT_EQ(steal->status, 409);
    EXPECT_EQ(seen().size(), forwarded_before);
    // Agent B reusing A's idempotency key for a different subscriber lands in B's namespace.
    auto own = call("POST",
                    "/api/provisioning/customerOrder",
                    R"({"supi":"imsi-999700000000002","idempotencyKey":"k1","sim":{"k":")" +
                        std::string(kSecretK) + R"(","opc":")" + kSecretOpc + R"("}})",
                    as(b, true),
                    "terminal-shop-b");
    ASSERT_TRUE(own.has_value());
    EXPECT_EQ(json::parse(own->body)["orderId"], "ord-shop-b.k1");

    // ADR-0876: a change of A's customer: B sees no such customer, A's reaches the service with the
    // key of the unit.
    const std::string change =
        R"({"supi":"imsi-999700000000001","idempotencyKey":"c1","action":"suspend"})";
    const auto before_change = seen().size();
    auto foreign =
        call("POST", "/api/provisioning/customerChange", change, as(b, true), "terminal-shop-b");
    ASSERT_TRUE(foreign.has_value());
    EXPECT_EQ(foreign->status, 404);
    EXPECT_EQ(seen().size(), before_change);
    auto allowed = call("POST", "/api/provisioning/customerChange", change, as(a, true));
    ASSERT_TRUE(allowed.has_value());
    EXPECT_EQ(allowed->status, 200) << allowed->body;
    EXPECT_EQ(json::parse(allowed->body)["orderId"], "ord-shop-a.c1");
    EXPECT_EQ(json::parse(allowed->body)["supi"], "****************0001");

    // ADR-1006: nobody adds another unit's customer to a shared product, or sees what is left
    // there.
    const auto before_members = seen().size();
    const auto shared = call(
        "POST",
        "/api/provisioning/customerChange",
        R"({"supi":"imsi-999700000000001","idempotencyKey":"c2","action":"buy","productOfferingId":"p",)"
        R"("members":["imsi-999700000000002"]})",
        as(a, true));
    ASSERT_TRUE(shared.has_value());
    EXPECT_EQ(shared->status, 404) << shared->body;
    const std::string left = "/api/provisioning/included/imsi-999700000000001";
    EXPECT_EQ(call("GET", left, "", as(b), "terminal-shop-b")->status, 404);
    EXPECT_EQ(seen().size(), before_members) << "the service was asked";
    const auto own_left = call("GET", left, "", as(a));
    ASSERT_EQ(own_left->status, 200) << own_left->body;
    EXPECT_EQ(json::parse(own_left->body).at(0).at("left"), 5);

    // Agent A reads their own order; the dealer supervisor (anchored above both shops) too.
    auto mine = call("GET", "/api/provisioning/customerOrder/ord-shop-a.k1", "", as(a));
    ASSERT_TRUE(mine.has_value());
    EXPECT_EQ(mine->status, 200);
    EXPECT_EQ(json::parse(mine->body)["customerId"], "***************0001");
    const auto sup = session_for("sub-super", "terminal-shop-a");
    auto sup_read = call("GET", "/api/provisioning/customerOrder/ord-shop-a.k1", "", as(sup));
    ASSERT_TRUE(sup_read.has_value());
    EXPECT_EQ(sup_read->status, 200);
    // Unmask: agent A lacks pii:unmask (403, audited); the supervisor has it (audited with reason).
    auto a_unmask = call("GET", "/api/provisioning/customerOrder/ord-shop-a.k1", "", [&] {
        auto h = as(a);
        h.emplace("x-oam-unmask-reason", "curious");
        return h;
    }());
    EXPECT_EQ(a_unmask->status, 403);
    auto s_unmask = call("GET", "/api/provisioning/customerOrder/ord-shop-a.k1", "", [&] {
        auto h = as(sup);
        h.emplace("x-oam-unmask-reason", "ticket 42");
        return h;
    }());
    ASSERT_EQ(s_unmask->status, 200);
    EXPECT_EQ(json::parse(s_unmask->body)["customerId"], "acc-999700000000001");

    // Every one of those decisions is in the trail -- allowed and denied.
    EXPECT_EQ(count_audit("user_id = 'u-agent-b' AND action = 'customer_order:read' AND "
                          "outcome = 'DENIED' AND http_status = 404 AND customer_ref = "
                          "'imsi-999700000000001'"),
              2u); // the order and what is left
    EXPECT_EQ(count_audit("user_id = 'u-agent-b' AND action = 'customer_order:create' AND "
                          "outcome = 'DENIED' AND http_status = 409"),
              1u);
    EXPECT_EQ(count_audit("user_id = 'u-agent-a' AND action = 'customer_order:create' AND "
                          "outcome = 'ALLOWED' AND reason = 'decision'"),
              2u); // the order and its change
    EXPECT_EQ(count_audit("user_id = 'u-agent-a' AND resource_ref = 'customerChange' AND "
                          "outcome = 'ALLOWED' AND reason = 'decision'"),
              1u);
    EXPECT_EQ(count_audit("user_id = 'u-agent-b' AND action = 'customer_order:create' AND "
                          "outcome = 'DENIED' AND http_status = 404"),
              1u);
    EXPECT_EQ(count_audit("user_id = 'u-agent-a' AND action = 'pii:unmask' AND outcome = 'DENIED'"),
              1u);
    EXPECT_EQ(count_audit("user_id = 'u-super' AND action = 'pii:unmask' AND outcome = "
                          "'ALLOWED' AND reason = 'ticket 42'"),
              1u);
}

// ADR-0987: a company is not a customer of one shop, so its limits are the back office's.
TEST_F(BffSecurity, OnlyTheBackOfficeSetsTheLimitsOfACompany) {
    const auto shop = session_for("sub-super", "terminal-shop-a");
    const auto office = session_for("sub-bo", "terminal-shop-a");
    const std::string limit =
        R"({"company":"c-1","party":"imsi-999700000000001","department":"sales","amount":10})";
    const auto before = seen().size();
    EXPECT_EQ(call("POST", "/api/provisioning/companyLimit", limit, as(shop, true))->status, 403);
    EXPECT_EQ(call("GET", "/api/provisioning/companyLimit/c-1", "", as(shop))->status, 403);
    EXPECT_EQ(call("POST", "/api/provisioning/companyLimit", limit, as(office))->status, 403)
        << "without the CSRF token";
    EXPECT_EQ(call("POST",
                   "/api/provisioning/companyLimit",
                   R"({"company":7,"party":"x"})",
                   as(office, true))
                  ->status,
              400);
    EXPECT_EQ(seen().size(), before) << "a refused call reached the service";
    EXPECT_EQ(call("POST", "/api/provisioning/companyLimit", limit, as(office, true))->status, 200);
    EXPECT_EQ(seen().size(), before + 1);
    EXPECT_EQ(count_audit("user_id = 'u-bo' AND resource_ref = 'companyLimit/c-1' AND outcome = "
                          "'ALLOWED' AND customer_ref = 'imsi-999700000000001'"),
              2u); // the decision and the result
}

TEST_F(BffSecurity, OnlyTheBackOfficeRecordsWhatACustomerAgreesTo) {
    const auto shop = session_for("sub-agent-a", "terminal-shop-a");
    const auto office = session_for("sub-bo", "terminal-shop-a");
    // ADR-1110: what a subscriber has in the UDR.
    const std::string subscriber = "/api/provisioning/subscriber/imsi-999700000000001";
    EXPECT_EQ(call("GET", subscriber, "", as(shop))->status, 403);
    EXPECT_EQ(call("GET", subscriber + "9", "", as(office))->status, 404);
    const auto has = call("GET", subscriber, "", as(office));
    ASSERT_EQ(has->status, 200) << has->body;
    EXPECT_TRUE(json::parse(has->body).at("hasCredentials").get<bool>());
    EXPECT_EQ(count_audit("user_id = 'u-bo' AND action = 'subscriber_data:read' AND "
                          "outcome = 'ALLOWED'"),
              1);
    const std::string consent = R"({"supi":"imsi-999700000000001","location":true})";
    const auto before = seen().size();
    EXPECT_EQ(call("POST", "/api/provisioning/consent", consent, as(shop, true))->status, 403);
    EXPECT_EQ(call("POST", "/api/provisioning/consent", consent, as(office))->status, 403)
        << "without the CSRF token";
    EXPECT_EQ(
        call("POST", "/api/provisioning/consent", R"({"location":true})", as(office, true))->status,
        400);
    EXPECT_EQ(seen().size(), before) << "a refused call reached the service";
    EXPECT_EQ(call("POST", "/api/provisioning/consent", consent, as(office, true))->status, 200);
    EXPECT_EQ(count_audit("user_id = 'u-bo' AND resource_ref = 'consent/imsi-999700000000001' AND "
                          "outcome = 'ALLOWED'"),
              2u); // the decision and the result
}

TEST_F(BffSecurity, SimKeysNeverAppearInAnyResponseLogAuditRowOrStoredPayload) {
    const auto a = session_for("sub-agent-a", "terminal-shop-a");
    const auto b = session_for("sub-agent-b", "terminal-shop-b");
    const std::string order = std::string(R"({"supi":"imsi-999700000000009","sim":{"k":")") +
                              kSecretK + R"(","opc":")" + kSecretOpc +
                              R"(","sqn":"000000000001"}})";
    auto ok = call("POST", "/api/provisioning/customerOrder", order, as(a, true));
    ASSERT_EQ(ok->status, 201);
    ASSERT_EQ(seen().back().body.find(kSecretK) != std::string::npos, true)
        << "the keys must still reach the provisioning service";
    EXPECT_EQ(call("POST", "/api/provisioning/customerOrder", order, as(b, true), "terminal-shop-b")
                  ->status,
              409);
    EXPECT_EQ(call("POST",
                   "/api/provisioning/customerOrder",
                   "{\"supi\":\"imsi-1\",\"sim\":{\"k\":\"" + std::string(kSecretK) + "\"",
                   as(a, true))
                  ->status,
              400); // malformed JSON
    start_bff("https://127.0.0.1:" + std::to_string(kDeadPort));
    auto dead = call("POST",
                     "/api/provisioning/customerOrder",
                     std::string(R"({"supi":"imsi-999700000000010","sim":{"k":")") + kSecretK +
                         R"(","opc":")" + kSecretOpc + R"("}})",
                     as(a, true));
    EXPECT_EQ(dead->status, 502);

    spdlog::default_logger()->flush();
    const std::string logs = log_->str();
    ASSERT_NE(logs.find("POST /api/provisioning/customerOrder"), std::string::npos)
        << "the log capture must contain the access log, or this proves nothing";
    std::string everything = logs;
    for (const auto& body : bodies_)
        everything += body;
    for (const auto& row : audit_rows())
        everything += row.dump();
    {
        pqxx::connection c(db.admin_url());
        pqxx::nontransaction t(c);
        for (const auto& r : t.exec("SELECT payload::text FROM iam.approval_request")) {
            everything += r[0].as<std::string>();
        }
    }
    for (const std::string& secret : {std::string(kSecretK), std::string(kSecretOpc)}) {
        std::string lower = secret;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        EXPECT_EQ(everything.find(secret), std::string::npos) << secret;
        EXPECT_EQ(everything.find(lower), std::string::npos) << lower;
    }
    EXPECT_NE(everything.find("[secret: not retained]"), std::string::npos);
}

// ADR-1043: purses hold customers' money.
TEST_F(BffSecurity, OnlyTheBackOfficeHandlesPurses) {
    const auto shop = session_for("sub-super", "terminal-shop-a");
    const auto office = session_for("sub-bo", "terminal-shop-a");
    const std::string purse =
        R"({"purse":"trip","owner":"imsi-999700000000001","amount":20,"members":["imsi-999700000000002"]})";
    const auto before = seen().size();
    EXPECT_EQ(call("POST", "/api/provisioning/purse", purse, as(shop, true))->status, 403);
    EXPECT_EQ(call("GET", "/api/provisioning/purse/trip", "", as(shop))->status, 403);
    EXPECT_EQ(call("POST", "/api/provisioning/purse/trip/close", "{}", as(shop, true))->status,
              403);
    EXPECT_EQ(call("POST", "/api/provisioning/purse", purse, as(office))->status, 403)
        << "without the CSRF token";
    EXPECT_EQ(
        call("POST", "/api/provisioning/purse", R"({"purse":"a/b"})", as(office, true))->status,
        400);
    EXPECT_EQ(seen().size(), before) << "a refused call reached the service";
    EXPECT_EQ(call("POST", "/api/provisioning/purse", purse, as(office, true))->status, 200);
    EXPECT_EQ(call("POST",
                   "/api/provisioning/purse/trip/members",
                   R"({"add":["imsi-999700000000003"]})",
                   as(office, true))
                  ->status,
              200);
    EXPECT_EQ(call("POST", "/api/provisioning/purse/trip/close", "{}", as(office, true))->status,
              200);
    ASSERT_EQ(seen().size(), before + 3);
    EXPECT_EQ(seen()[before].body, json::parse(purse).dump());
    EXPECT_EQ(seen()[before + 1].path, "/provisioning/v1/purse/trip/members");
    EXPECT_EQ(count_audit("user_id = 'u-bo' AND resource_ref = 'purse/trip/close'"), 2u);
}

// ADR-1043: a fact changes what somebody pays.
TEST_F(BffSecurity, OnlyTheBackOfficeSetsWhatAPriceDependsOn) {
    const auto shop = session_for("sub-super", "terminal-shop-a");
    const auto office = session_for("sub-bo", "terminal-shop-a");
    const std::string fact = "/api/charging/facts/imsi-999700000000001/rain-check";
    auto h = as(office, true);
    h.emplace("x-oam-reason", "storm");
    const auto before = seen().size();
    EXPECT_EQ(call("GET", "/api/charging/facts/network", "", as(shop))->status, 403);
    EXPECT_EQ(call("GET", "/api/charging/charges/abc", "", as(shop))->status, 403);
    EXPECT_EQ(call("POST", fact, R"({"value":true})", as(shop, true))->status, 403);
    EXPECT_EQ(call("POST", fact, R"({"value":true})", as(office, true))->status, 400)
        << "without a reason";
    EXPECT_EQ(call("POST", fact, R"({"until":"2030-01-01T00:00:00Z"})", h)->status, 400);
    EXPECT_EQ(seen().size(), before) << "a refused call reached the service";
    EXPECT_EQ(call("POST", fact, R"({"value":true})", h)->status, 200);
    auto calls = seen();
    ASSERT_EQ(calls.size(), before + 1);
    EXPECT_EQ(calls.back().method, "PUT");
    EXPECT_EQ(calls.back().path, "/chf-admin/v1/facts/imsi-999700000000001/rain-check");
    EXPECT_EQ(calls.back().body, R"({"value":true})");
    EXPECT_EQ(call("GET", "/api/charging/facts/network", "", as(office))->body, R"({"load":5})");
    EXPECT_EQ(count_audit("user_id = 'u-bo' AND outcome = 'ALLOWED' AND reason = 'storm'"), 1U);
}

// ================================== maker-checker ===============================================

// ADR-1043: a product with its prices and rules is one request, and one other person decides.
// ADR-1075: the sign-in page shows it too, so it needs no session.
TEST_F(BffSecurity, EveryScreenCanSayWhichVersionIsInstalled) {
    const auto none = call("GET", "/api/version");
    ASSERT_TRUE(none.has_value());
    EXPECT_EQ(none->status, 404);
    for (const std::string version : {"9.8.6", "9.8.7"}) {
        {
            pqxx::connection admin(db.admin_url());
            pqxx::nontransaction t(admin);
            t.exec("INSERT INTO iam.product_version (version, state) VALUES ($1, 'released')",
                   pqxx::params{version});
        }
        const auto shown = call("GET", "/api/version");
        ASSERT_TRUE(shown.has_value());
        ASSERT_EQ(shown->status, 200) << shown->body;
        const auto body = json::parse(shown->body);
        EXPECT_EQ(body.at("version"), version);
        EXPECT_EQ(body.at("state"), "released");
        EXPECT_EQ(body.at("installedAt").get<std::string>().size(), 20U);
    }
}

TEST_F(BffSecurity, AWholeProductIsProposedOnceAndMadeAfterApproval) {
    const auto maker = session_for("sub-both", "terminal-shop-a");
    const auto checker = session_for("sub-appr", "terminal-shop-a");
    const auto office = session_for("sub-bo", "terminal-shop-a"); // may not propose
    const auto with_reason = [this](const auto& who) {
        auto h = as(who, true);
        h.emplace("x-oam-reason", "spring offer");
        return h;
    };
    const auto product = [](const std::string& second) {
        return json{
            {"name", "Drone day"},
            {"prices",
             {{{"name", "flight"},
               {"services", {82}},
               {"amount", 1},
               {"unit", "UNIT"},
               {"price", 5},
               {"chargedIf", {{"fact", "arrived"}, {"test", "is"}, {"value", true}}}},
              {{"name", second}, {"services", {10}}, {"amount", 1}, {"unit", "GB"}, {"price", 2}}}}}
            .dump();
    };
    const auto propose = [&](const std::string& path, const std::string& body) {
        const auto r = call("POST", path, body, with_reason(maker));
        EXPECT_EQ(r->status, 202) << r->body;
        return json::parse(r->body).value("approvalRequestId", "");
    };
    const auto approve = [&](const std::string& id) {
        return call("POST",
                    "/api/approvals/" + id + "/decision",
                    R"({"decision":"approve","reason":"checked"})",
                    as(checker, true));
    };
    EXPECT_EQ(call("POST", "/api/products", product("data"), with_reason(office))->status, 403);
    EXPECT_EQ(call("POST", "/api/products", product("data"), as(maker, true))->status, 400)
        << "without a reason";
    auto wrong = json::parse(product("data"));
    wrong["prices"][0]["unit"] = "TB";
    EXPECT_EQ(call("POST", "/api/products", wrong.dump(), with_reason(maker))->status, 400);
    const auto id = propose("/api/products", product("data"));
    EXPECT_TRUE(seen().empty()) << "nothing reaches the catalogue before the approval";

    ASSERT_EQ(approve(id)->status, 200);
    auto calls = seen();
    ASSERT_EQ(calls.size(), 3U) << "two prices, then the offering that names them";
    EXPECT_EQ(json::parse(calls[0].body).at("prodSpecCharValueUse")[1].at("name"), "chargedIf");
    EXPECT_EQ(json::parse(calls[2].body).at("productOfferingPrice"),
              json::parse(R"([{"id": "pp-1"}, {"id": "pp-2"}])"));

    // The catalogue refuses the second price: the first one goes away again.
    const auto half = approve(propose("/api/products", product("refused")));
    calls = seen();
    ASSERT_EQ(calls.size(), 6U) << half->body;
    EXPECT_EQ(calls[5].method, "DELETE");
    EXPECT_TRUE(calls[5].path.ends_with("/productOfferingPrice/pp-3"));

    // Out of sale, in the same way.
    EXPECT_EQ(call("POST",
                   "/api/products/po-1/sale",
                   R"({"sellable":false,"name":"x"})",
                   with_reason(maker))
                  ->status,
              400);
    const auto out_of_sale = propose("/api/products/po-1/sale", R"({"sellable":false})");
    EXPECT_EQ(seen().size(), 6U);
    ASSERT_EQ(approve(out_of_sale)->status, 200);
    calls = seen();
    ASSERT_EQ(calls.size(), 7U);
    EXPECT_EQ(calls[6].method, "PATCH");
    EXPECT_EQ(calls[6].body, R"({"isSellable":false})");
}

TEST_F(BffSecurity, AMakerCannotApproveTheirOwnRequestAndACheckerExecutesIt) {
    const auto both = session_for("sub-both", "terminal-shop-a");
    const auto appr = session_for("sub-appr", "terminal-shop-a");
    const auto agent = session_for("sub-agent-a", "terminal-shop-a");
    auto h = as(both, true);
    h.emplace("x-oam-reason", "launch Gold 5G");
    auto proposed = call("POST", "/api/tmf620/productOffering", R"({"name":"Gold 5G"})", h);
    ASSERT_TRUE(proposed.has_value());
    ASSERT_EQ(proposed->status, 202) << proposed->body;
    const std::string id = json::parse(proposed->body)["approvalRequestId"];
    EXPECT_TRUE(seen().empty()) << "nothing reaches the catalog before approval";

    // Agents cannot propose catalog changes at all.
    auto ah = as(agent, true);
    ah.emplace("x-oam-reason", "x");
    EXPECT_EQ(call("POST", "/api/tmf620/productOffering", R"({"name":"X"})", ah)->status, 403);

    // The maker -- who DOES hold the approver permission -- cannot decide it.
    auto self = call("POST",
                     "/api/approvals/" + id + "/decision",
                     R"({"decision":"approve","reason":"lgtm"})",
                     as(both, true));
    ASSERT_TRUE(self.has_value());
    EXPECT_EQ(self->status, 403);
    // And the database refuses it even if the BFF check were bypassed.
    {
        pqxx::connection c(db.bff_url());
        pqxx::work t(c);
        EXPECT_THROW(t.exec("UPDATE iam.approval_request SET status = 'APPROVED', decided_by = "
                            "requested_by, decided_at = now() WHERE id = '" +
                            id + "'"),
                     pqxx::check_violation);
    }
    // A different checker approves; the change executes under their session.
    auto ok = call("POST",
                   "/api/approvals/" + id + "/decision",
                   R"({"decision":"approve","reason":"reviewed tariff sheet"})",
                   as(appr, true));
    ASSERT_TRUE(ok.has_value());
    EXPECT_EQ(ok->status, 200) << ok->body;
    ASSERT_EQ(seen().size(), 1u);
    EXPECT_EQ(seen()[0].path, "/tmf-api/productCatalogManagement/v4/productOffering");
    // Deciding twice is a conflict.
    EXPECT_EQ(call("POST",
                   "/api/approvals/" + id + "/decision",
                   R"({"decision":"reject","reason":"late"})",
                   as(appr, true))
                  ->status,
              409);

    EXPECT_EQ(count_audit("user_id = 'u-both' AND outcome = 'PENDING_APPROVAL' AND "
                          "approval_request_id = '" +
                          id + "'"),
              1u);
    EXPECT_EQ(count_audit("user_id = 'u-both' AND outcome = 'DENIED' AND reason LIKE "
                          "'four-eyes%'"),
              1u);
    EXPECT_EQ(count_audit("user_id = 'u-appr' AND outcome = 'APPROVED' AND "
                          "approval_request_id = '" +
                          id + "'"),
              1u);
    EXPECT_EQ(count_audit("user_id = 'u-appr' AND action = 'product_offering:create' AND "
                          "outcome = 'ALLOWED' AND approval_request_id = '" +
                          id + "'"),
              1u);
    EXPECT_EQ(count_audit("user_id = 'u-agent-a' AND action = 'product_offering:create' AND "
                          "outcome = 'DENIED'"),
              1u);
}

// ================================== NF configuration ============================================

TEST_F(BffSecurity, NfConfigChangeIsSchemaCheckedFourEyesVersionedAndRollbackable) {
    const auto eng = session_for("sub-cfg", "terminal-shop-a");
    const auto appr = session_for("sub-cfgappr", "terminal-shop-a");
    const auto agent = session_for("sub-agent-a", "terminal-shop-a");

    EXPECT_EQ(call("GET", "/api/config/product-catalog", "", as(agent))->status, 403);

    auto view = call("GET", "/api/config/product-catalog", "", as(eng));
    ASSERT_EQ(view->status, 200) << view->body;
    auto v = json::parse(view->body);
    EXPECT_EQ(v["content"]["database_url"], kCredentialMask);
    EXPECT_EQ(v["apply"], "restart");
    ASSERT_EQ(v["versions"].size(), 1u) << "the file on disk is imported as version 1";

    // An invented key is refused by the derived schema.
    json bad = v["content"];
    bad["max_connections"] = 5;
    auto rej = call("POST",
                    "/api/config/product-catalog",
                    json{{"content", bad}, {"reason", "tune"}}.dump(),
                    as(eng, true));
    EXPECT_EQ(rej->status, 400);

    json change = v["content"]; // credential stays masked = unchanged
    change["db_pool_size"] = 24;
    auto prop = call("POST",
                     "/api/config/product-catalog",
                     json{{"content", change}, {"reason", "peak season"}}.dump(),
                     as(eng, true));
    ASSERT_EQ(prop->status, 202) << prop->body;
    const std::string id = json::parse(prop->body)["approvalRequestId"];
    // The engineer cannot approve (no approver role; and would be the maker anyway).
    EXPECT_EQ(call("POST",
                   "/api/approvals/" + id + "/decision",
                   R"({"decision":"approve","reason":"x"})",
                   as(eng, true))
                  ->status,
              403);
    auto ok = call("POST",
                   "/api/approvals/" + id + "/decision",
                   R"({"decision":"approve","reason":"CAB-7"})",
                   as(appr, true));
    ASSERT_EQ(ok->status, 200) << ok->body;
    auto on_disk = json::parse(slurp(config_dir / "product-catalog.json"));
    EXPECT_EQ(on_disk["db_pool_size"], 24);
    EXPECT_EQ(on_disk["database_url"], "postgresql://postgres:s3cr3t@127.0.0.1:5434/charging")
        << "a masked credential in the proposal means unchanged";

    // Roll back to version 1 through the same four-eyes path.
    auto rb = call("POST",
                   "/api/config/product-catalog/rollback",
                   R"({"version":1,"reason":"revert after peak"})",
                   as(eng, true));
    ASSERT_EQ(rb->status, 202) << rb->body;
    const std::string rid = json::parse(rb->body)["approvalRequestId"];
    ASSERT_EQ(call("POST",
                   "/api/approvals/" + rid + "/decision",
                   R"({"decision":"approve","reason":"CAB-8"})",
                   as(appr, true))
                  ->status,
              200);
    EXPECT_EQ(json::parse(slurp(config_dir / "product-catalog.json"))["db_pool_size"], 16);
    auto hist = json::parse(call("GET", "/api/config/product-catalog", "", as(eng))->body);
    ASSERT_EQ(hist["versions"].size(), 3u);
    EXPECT_EQ(hist["versions"][0]["comment"], "rollback to version 1");
    EXPECT_EQ(hist["versions"][1]["createdBy"], "cfg.engineer");

    // The credential never reaches the audit trail or an approvals listing in clear.
    std::string everything;
    for (const auto& row : audit_rows())
        everything += row.dump();
    everything += call("GET", "/api/approvals", "", as(appr))->body;
    EXPECT_EQ(everything.find("s3cr3t"), std::string::npos);
    EXPECT_EQ(count_audit("user_id = 'u-agent-a' AND action = 'nf_config:read' AND outcome = "
                          "'DENIED'"),
              1u);
    EXPECT_GE(count_audit("action = 'nf_config:change' AND outcome = 'DENIED' AND reason = "
                          "'schema validation failed'"),
              1u);
}

// ================================== all nodes (ADR-1022) ========================================

// The console against the real node-config service, whose store is in memory here.
class Console : public BffSecurity {
protected:
    void SetUp() override {
        BffSecurity::SetUp();
        node_config_ = std::make_unique<RunningServer>(kNodeConfigPort, tls("upstream", "lab"));
        node_config::register_routes(node_config_->server(), nodes_, operators_);
        node_config::register_table_routes(node_config_->server(), *tables_, operators_);
        node_config_->start();
        start_bff("https://127.0.0.1:" + std::to_string(kUpstreamPort), /*central=*/true);
        begin("product-catalog", "pc-1", catalog_);
        begin("li-admf", "li-1", {{"port", 1}});
        eng_ = session_for("sub-cfg", "terminal-shop-a");
        appr_ = session_for("sub-cfgappr", "terminal-shop-a");
        li_ = session_for("sub-li", "terminal-shop-a");
    }
    void TearDown() override {
        BffSecurity::TearDown();
        node_config_.reset();
    }
    json begin(const std::string& node, const std::string& instance, const json& initial) {
        ++now_;
        return nodes_.start(node,
                            {{"component", node},
                             {"instance", instance},
                             {"host", instance},
                             {"initial", initial}});
    }
    json get(const std::string& path, const std::string& who, int status = 200) {
        const auto r = call("GET", path, "", as(who));
        EXPECT_EQ(r->status, status) << path << r->body;
        return json::parse(r->body, nullptr, false);
    }
    // Proposes it, and has it approved: the status of the approval.
    long propose_and_approve(const std::string& path,
                             const json& body,
                             const std::string& maker,
                             const std::string& checker) {
        const auto p = call("POST", path, body.dump(), as(maker, true));
        EXPECT_EQ(p->status, 202) << p->body;
        return approve(json::parse(p->body).value("approvalRequestId", ""), checker);
    }
    long approve(const std::string& id, const std::string& checker) {
        last_ = call("POST",
                     "/api/approvals/" + id + "/decision",
                     R"({"decision":"approve","reason":"CAB-9"})",
                     as(checker, true))
                    ->body;
        const auto a = iam_->approval(id);
        return a && a->status == "EXECUTED" ? 200 : 502;
    }

    const json catalog_{{"port", 7785},
                        {"sbi_bind_address", "0.0.0.0"},
                        {"metrics_bind_address", "0.0.0.0:9473"},
                        {"database_url", "postgresql://pc:s3cr3t@pg-1:5432/charging"},
                        {"db_pool_size", 16},
                        {"node_config_base_url", "https://node-config-1:7857"},
                        {"node_config_certs_dir", "/build/certs"}};
    std::int64_t now_ = 1'000'000;
    node_config_test::Memory store_;
    node_config::Nodes nodes_{store_, node_config_test::test_ring(), [this] { return now_; }};
    const std::vector<std::string> operators_{"bff"};
    // ADR-1112: with its tables only in the test that needs them.
    std::unique_ptr<node_config::FunctionTables> tables_ =
        std::make_unique<node_config::FunctionTables>(db.admin_url());
    std::unique_ptr<RunningServer> node_config_;
    std::string eng_, appr_, li_, last_;
};

TEST_F(Console, AChangeReachesTheNodeWithItsNextStart) {
    auto content = get("/api/config/product-catalog", eng_).at("content");
    EXPECT_EQ(content.at("database_url"), kCredentialMask);
    EXPECT_FALSE(content.contains("node_config_base_url"));
    content["db_pool_size"] = 24;
    EXPECT_EQ(
        propose_and_approve(
            "/api/config/product-catalog", {{"content", content}, {"reason", "peak"}}, eng_, appr_),
        200)
        << last_;
    auto expected = catalog_;
    expected["db_pool_size"] = 24;
    EXPECT_EQ(begin("product-catalog", "pc-1", catalog_),
              (json{{"version", 1}, {"settings", expected}}));
    // Back to version 1, which has no password: the one of today stays.
    EXPECT_EQ(propose_and_approve("/api/config/product-catalog/rollback",
                                  {{"version", 1}, {"reason", "after the peak"}},
                                  eng_,
                                  appr_),
              200)
        << last_;
    EXPECT_EQ(begin("product-catalog", "pc-1", catalog_).at("settings"), catalog_);
    pqxx::connection c(db.admin_url());
    pqxx::nontransaction t(c);
    EXPECT_EQ(t.exec("SELECT count(*) FROM iam.nf_config_version WHERE content::text LIKE "
                     "'%s3cr3t%' AND comment LIKE 'rollback%'")
                  .one_field()
                  .as<int>(),
              0);
}

TEST_F(Console, AnOldRequestDoesNotUndoANewerChange) {
    const auto ask = [&](int size) {
        auto content = get("/api/config/product-catalog", eng_).at("content");
        content["db_pool_size"] = size;
        return json::parse(call("POST",
                                "/api/config/product-catalog",
                                json{{"content", content}, {"reason", "r"}}.dump(),
                                as(eng_, true))
                               ->body)
            .at("approvalRequestId")
            .get<std::string>();
    };
    const auto first = ask(20);
    const auto second = ask(30);
    EXPECT_EQ(approve(second, appr_), 200) << last_;
    EXPECT_EQ(approve(first, appr_), 502);
    EXPECT_NE(last_.find("changed since"), std::string::npos) << last_;
    EXPECT_EQ(nodes_.one("product-catalog")->at("settings").at("db_pool_size"), 30);
}

TEST_F(Console, ANodesOwnAddressAndAnUnstartedNodeAreNotChanged) {
    auto content = get("/api/config/product-catalog", eng_).at("content");
    content["port"] = 7000;
    EXPECT_EQ(call("POST",
                   "/api/config/product-catalog",
                   json{{"content", content}, {"reason", "r"}}.dump(),
                   as(eng_, true))
                  ->status,
              409);
    get("/api/config/udr", eng_, 404); // neither started nor a file in this test
}

TEST_F(Console, ADatabaseMovesAndItsPasswordIsNeverShown) {
    const auto path = "/api/nodes/product-catalog/databases";
    const auto before = get(path, eng_);
    ASSERT_EQ(before.at("databases").size(), 2U); // the second one has its settings (ADR-1110)
    EXPECT_EQ(before.at("databases").at(0),
              (json{{"setting", "database_url"},
                    {"kind", "PostgreSQL"},
                    {"host", "pg-1"},
                    {"port", 5432},
                    {"name", "charging"},
                    {"user", "pc"}}));
    EXPECT_EQ(propose_and_approve(path,
                                  {{"setting", "database_url"},
                                   {"change", {{"host", "pg-2"}, {"password", "n3w-s3cr3t"}}},
                                   {"reason", "new server"}},
                                  eng_,
                                  appr_),
              200)
        << last_;
    EXPECT_EQ(nodes_.one("product-catalog")->at("settings").at("database_url"),
              "postgresql://pc:n3w-s3cr3t@pg-2:5432/charging");
    std::string everything = get("/api/approvals", appr_).dump() + get(path, eng_).dump();
    for (const auto& row : audit_rows())
        everything += row.dump();
    EXPECT_EQ(everything.find("s3cr3t"), std::string::npos);
}

// ADR-1112: an operator keeps the devices of the EIR on the console.
TEST_F(Console, TheBusinessTablesOfTheFunctions) {
    {
        pqxx::connection c(db.admin_url());
        pqxx::work txn(c);
        txn.exec("DO $$ BEGIN IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'eir') THEN"
                 " CREATE ROLE eir LOGIN; END IF; END $$");
        const fs::path ddl = fs::path(IAM_DDL_DIR).parent_path() / "migrations/functions";
        txn.exec(slurp(ddl / "0001-common.sql"));
        txn.exec(slurp(ddl / "0002-eir-equipment.sql"));
        txn.exec("DO $$ BEGIN IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'gmlc') THEN"
                 " CREATE ROLE gmlc LOGIN; END IF; END $$");
        txn.exec(slurp(ddl / "0005-gmlc-location-request.sql"));
        txn.commit();
    }
    const auto send = [this](const std::string& path,
                             const json& body,
                             const std::string& who,
                             const std::string& reason = {}) {
        auto headers = as(who, true);
        if (!reason.empty())
            headers.emplace("x-oam-reason", reason);
        return call("POST", "/api/tables/" + path, body.dump(), headers);
    };
    const auto all = get("/api/tables", appr_).at("tables");
    EXPECT_TRUE(std::any_of(all.begin(), all.end(), [](const json& t) {
        return t.at("function") == "eir" && t.at("name") == "equipment" && !t.at("help").empty();
    }));
    const json change{
        {"by", "somebody else"},
        {"reason", "invented"},
        {"rows", json::array({{{"digits", "35209900123456"}, {"status", "BLACKLISTED"}}})}};
    const auto shop = session_for("sub-agent-a", "terminal-shop-a");
    EXPECT_EQ(call("GET", "/api/tables", "", as(shop))->status, 403);
    EXPECT_EQ(send("eir/equipment", change, shop, "r")->status, 403);
    EXPECT_EQ(send("eir/equipment", change, appr_, "r")->status, 403); // may read only
    EXPECT_EQ(send("eir/equipment", change, eng_)->status, 400);       // why?
    EXPECT_EQ(call("POST", "/api/tables/eir/equipment", change.dump(), as(eng_))->status, 403);
    EXPECT_EQ(send("eir/other", change, eng_, "r")->status, 404);
    EXPECT_EQ(send("li-admf/warrant", change, eng_, "r")->status, 400); // never of interception
    const auto taken = send("eir/equipment", change, eng_, "report%2012");
    ASSERT_EQ(taken->status, 200) << taken->body;

    // ADR-1114: where somebody was is not for everybody who may see tables, whatever they send.
    const auto where = send("gmlc/location_request/rows", {{"personal", true}}, eng_);
    EXPECT_EQ(where->status, 403) << where->body;

    const auto found = send("eir/equipment/rows", {{"find", "352099"}}, appr_);
    ASSERT_EQ(found->status, 200) << found->body;
    const auto row = json::parse(found->body).at("rows").at(0);
    EXPECT_EQ(row.at("changed_by"), "cfg.engineer");
    EXPECT_EQ(get("/api/tables/eir/equipment/history", appr_).at("changes").at(0).at("reason"),
              "report 12");
    EXPECT_EQ(count_audit("action = 'function_table:change' AND outcome = 'ALLOWED' AND "
                          "resource_ref = 'tables/eir/tables/equipment' AND user_id = 'u-cfg'"),
              1U);
}

// ADR-1068: the structure and the figures of a database, and nothing of what is in it.
TEST_F(Console, ShowsADatabaseAsItsAdministratorSeesItButNoRowOfIt) {
    begin("smsc", "s-1", {{"database_url", db.bff_url()}});
    const std::string path = "/api/nodes/smsc/databases/database_url";
    const auto view = get(path, eng_);
    EXPECT_EQ(view.at("kind"), "PostgreSQL");
    EXPECT_TRUE(view.at("server").at("leads").get<bool>());
    EXPECT_GT(view.at("server").at("bytes").get<std::int64_t>(), 0);
    EXPECT_GT(view.at("sessions").size(), 0U);
    const auto named = [](const json& list, const std::string& name) {
        const auto it =
            std::ranges::find_if(list, [&](const json& x) { return x.at("name") == name; });
        return it == list.end() ? json(nullptr) : *it;
    };
    EXPECT_EQ(named(view.at("settings"), "max_connections").at("takesEffect"), "restart");
    EXPECT_TRUE(named(view.at("settings"), "primary_conninfo").is_null());
    const auto users = named(view.at("tables"), "operator_user");
    EXPECT_EQ(users.at("schema"), "iam");
    EXPECT_EQ(users.at("rights"), json::array({"SELECT", "UPDATE"}));
    EXPECT_GT(named(view.at("tables"), "audit_event").at("partitions").get<int>(), 0);

    const auto table = get(path + "/tables/iam.operator_user", eng_);
    EXPECT_TRUE(named(table.at("columns"), "id").at("key").get<bool>());
    EXPECT_EQ(named(table.at("columns"), "username").at("type"), "text");
    EXPECT_GT(table.at("indexes").size(), 0U);
    EXPECT_GT(table.at("rules").size(), 0U);
    EXPECT_EQ((view.dump() + table.dump()).find("maker.and.checker"), std::string::npos);

    get(path + "/tables/iam.nothing", eng_, 404);
    get(path + "/tables/pg_catalog.pg_authid", eng_, 404);
    get("/api/nodes/smsc/databases/port", eng_, 404);
    get(path, li_, 403);
    // Another server, where the console has no login.
    const auto other = get("/api/nodes/product-catalog/databases/database_url", eng_, 502);
    EXPECT_NE(other.dump().find("a server of its own"), std::string::npos);
    EXPECT_EQ(other.dump().find("s3cr3t"), std::string::npos);
}

TEST_F(Console, ShowsTheSettingsTablesOfAFunctionOnItsOwnPageOnly) { // ADR-1110
    {
        pqxx::connection admin(db.admin_url());
        pqxx::nontransaction n(admin);
        n.exec("CREATE SCHEMA udm; CREATE TABLE udm.setting (id bigint PRIMARY KEY);"
               "CREATE SCHEMA li_admf; CREATE TABLE li_admf.setting (id bigint PRIMARY KEY)");
    }
    begin("udm", "u-1", {{"port", 1}}); // it opens no database itself
    const auto list = get("/api/nodes/udm/databases", eng_).at("databases");
    ASSERT_EQ(list.size(), 1U) << list;
    EXPECT_EQ(list.at(0).at("setting"), "settings");
    EXPECT_EQ(list.at(0).at("name"), db.name);
    const std::string path = "/api/nodes/udm/databases/settings";
    const auto tables = get(path, eng_).at("tables");
    ASSERT_EQ(tables.size(), 1U) << tables;
    EXPECT_EQ(tables.at(0).at("schema"), "udm");
    EXPECT_FALSE(get(path + "/tables/udm.setting", eng_).at("columns").empty());
    get(path + "/tables/li_admf.setting", eng_, 404);
    get("/api/nodes/li-admf/databases/settings", eng_, 403);
    EXPECT_EQ(get("/api/nodes/li-admf/databases/settings", li_).at("tables").size(), 1U);
    const auto all = get("/api/databases", eng_).at("databases");
    const auto it =
        std::ranges::find_if(all, [](const json& d) { return d.at("setting") == "settings"; });
    ASSERT_NE(it, all.end());
    EXPECT_GE(it->at("usedBy").size(), 60U);
    EXPECT_EQ(std::ranges::count(it->at("usedBy"), json("li-admf")), 0);
}

TEST_F(Console, ShowsHowHardADatabaseWorksAndWhatWouldMakeItBetter) {
    begin("smsc", "s-1", {{"database_url", db.bff_url()}});
    const std::string path = "/api/nodes/smsc/databases/database_url";
    const auto first = get(path + "/pulse", eng_);
    const auto second = get(path + "/pulse", eng_);
    for (const auto& [name, count] : first.at("counters").items())
        EXPECT_GE(second.at("counters").at(name).get<double>(), count.get<double>()) << name;
    EXPECT_GE(second.at("at").get<std::int64_t>(), first.at("at").get<std::int64_t>());
    EXPECT_GT(second.at("now").at("connections").get<int>(), 0);

    const auto load = get(path + "/load", eng_);
    EXPECT_TRUE(load.at("server").at("leads").get<bool>());
    const auto& tables = load.at("tables");
    EXPECT_TRUE(std::ranges::any_of(
                    tables, [](const json& t) { return t.at("name") == "iam.audit_event"; }) ||
                tables.size() > 5);
    for (const auto* list : {"unused", "double", "broken", "missing"})
        EXPECT_TRUE(load.at("indexes").at(list).is_array()) << list;
    EXPECT_TRUE(load.at("statements").at("list").is_array());
    for (const auto& i : load.at("improvements"))
        EXPECT_FALSE(i.at("how").get<std::string>().empty());
    get(path + "/load", li_, 403);

    const auto all = get("/api/databases", eng_).at("databases");
    EXPECT_TRUE(std::ranges::any_of(
        all, [](const json& d) { return std::ranges::count(d.at("usedBy"), json("smsc")) == 1; }));
    EXPECT_TRUE(std::ranges::none_of(all, [](const json& d) {
        return std::ranges::any_of(
            d.at("usedBy"), [](const json& n) { return n.get<std::string>().starts_with("li-"); });
    }));
    EXPECT_EQ(all.dump().find("s3cr3t"), std::string::npos);
    get("/api/databases", session_for("sub-agent-a", "terminal-shop-a"), 403);
}

TEST_F(Console, ShowsWhatRunsAndLawfulInterceptionOnlyToItsOwnEngineers) {
    const auto row = [](const json& view, const std::string& node) {
        for (const auto& n : view.at("nodes")) {
            if (n.at("node") == node) {
                return n;
            }
        }
        return json();
    };
    auto view = get("/api/nodes", eng_);
    EXPECT_TRUE(view.at("answers").get<bool>());
    EXPECT_GE(view.at("nodes").size(), 60U); // those that have never started too
    EXPECT_TRUE(row(view, "product-catalog").at("instances").at(0).at("running").get<bool>());
    EXPECT_TRUE(row(view, "udr").at("version").is_null());
    EXPECT_EQ(row(view, "udr").at("group"), "Core network");
    EXPECT_TRUE(row(view, "li-admf").is_null());
    EXPECT_FALSE(row(get("/api/nodes", li_), "li-admf").is_null());
    get("/api/config/li-admf", eng_, 403);
    get("/api/nodes/li-admf/databases", eng_, 403);
    // ADR-1053: the catalogue's settings are not in tables yet, so it has no history.
    get("/api/nodes/product-catalog/history", eng_, 404);
    get("/api/nodes/li-admf/history", eng_, 403);
    get("/api/nodes/product-catalog/history", session_for("sub-agent-a", "terminal-shop-a"), 403);
    get("/api/config/li-admf", li_);
    get("/api/config/product-catalog", li_, 403);
    get("/api/nodes", session_for("sub-agent-a", "terminal-shop-a"), 403);
    now_ += 40'000;
    EXPECT_FALSE(row(get("/api/nodes", eng_), "product-catalog")
                     .at("instances")
                     .at(0)
                     .at("running")
                     .get<bool>());
    node_config_.reset();
    EXPECT_FALSE(get("/api/nodes", eng_).at("answers").get<bool>());
}

TEST_F(Console, ARestartNeedsASecondPerson) {
    const auto told = [&] {
        return nodes_.report("product-catalog", {{"instance", "pc-1"}, {"host", "pc-1"}})
            .at("restart")
            .get<bool>();
    };
    const auto path = "/api/nodes/product-catalog/restart";
    EXPECT_EQ(call("POST", path, R"({"reason":"r"})", as(appr_, true))->status, 403);
    EXPECT_EQ(call("POST", path, "{}", as(eng_, true))->status, 400);
    const auto p = call("POST", path, R"({"reason":"new settings"})", as(eng_, true));
    ASSERT_EQ(p->status, 202) << p->body;
    const std::string id = json::parse(p->body)["approvalRequestId"];
    EXPECT_FALSE(told());
    EXPECT_EQ(approve(id, eng_), 502) << "the maker";
    EXPECT_FALSE(told());
    EXPECT_EQ(approve(id, appr_), 200) << last_;
    EXPECT_TRUE(told());
    // One of lawful interception: its own second person.
    const auto l = call("POST", "/api/nodes/li-admf/restart", R"({"reason":"r"})", as(li_, true));
    ASSERT_EQ(l->status, 202) << l->body;
    const std::string li_id = json::parse(l->body)["approvalRequestId"];
    EXPECT_EQ(approve(li_id, appr_), 502);
    EXPECT_EQ(approve(li_id, session_for("sub-liappr", "terminal-shop-a")), 200) << last_;
}

// ================================== the audit trail itself ======================================

TEST_F(BffSecurity, TheAuditTrailIsAppendOnlyForTheBffAndTamperingIsDetected) {
    const auto a = session_for("sub-agent-a", "terminal-shop-a");
    ASSERT_EQ(call("GET", "/api/me", "", as(a))->status, 200);
    {
        pqxx::connection c(db.bff_url());
        pqxx::nontransaction t(c);
        EXPECT_THROW(t.exec("UPDATE iam.audit_event SET outcome = 'ALLOWED'"), pqxx::sql_error);
        EXPECT_THROW(t.exec("DELETE FROM iam.audit_event"), pqxx::sql_error);
        EXPECT_THROW(t.exec("TRUNCATE iam.audit_event"), pqxx::sql_error);
        EXPECT_TRUE(t.exec("SELECT * FROM iam.audit_verify_chain('test-chain')").empty());
    }
    // A superuser can switch the triggers off -- and verification then exposes the edit.
    pqxx::connection c(db.admin_url());
    pqxx::nontransaction t(c);
    ASSERT_GE(count_audit("chain_key = 'test-chain'"), 1u) << "nothing to tamper with";
    t.exec("ALTER TABLE iam.audit_event DISABLE TRIGGER USER");
    t.exec("UPDATE iam.audit_event SET reason = 'nothing to see' WHERE chain_seq = 1");
    t.exec("ALTER TABLE iam.audit_event ENABLE TRIGGER USER");
    const auto bad = t.exec("SELECT bad_id, problem FROM iam.audit_verify_chain('test-chain')");
    ASSERT_EQ(bad.size(), 1u);
    EXPECT_EQ(bad[0][1].as<std::string>(), "row content changed");
}

} // namespace
