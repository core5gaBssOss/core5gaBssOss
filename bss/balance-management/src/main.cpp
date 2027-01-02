// bss/balance-management: a real, standalone TM Forum TMF654 Prepay Balance Management service --
// the ABMF (Account Balance Management Function) half of CHARGING_PROMPT.md's P4.3
// ("Rating engine (E5) + ABMF (E6)"). Source: TM Forum's real public TMF654 v4.0.0 swagger
// (github.com/tmforum-apis/TMF654_PrepayBalanceManagement,
// TMF654-PrepayBalance-v4.0.0.swagger.json, fetched and parsed directly, not vendored -- see
// libs/bss-sid/include/bss_sid/balance.hpp's own header for why). Real basePath:
// /tmf-api/prepayBalanceManagement/v4.
//
// Why a standalone BSS component, not code inside nfs/chf: same reasoning as bss/product-catalog
// (its own file header) -- TMF654 is a TM Forum Open API, a different ecosystem from the 3GPP SBI
// stack CHF's Nchf_* APIs live in, and CLAUDE.md's "align to TM Forum ODA component boundaries"
// goal argues for a real component boundary here too.
//
// Scope, per CHARGING_PROMPT.md's P4.3 real requirements ("unit reservation and refund, multi-
// balance..., explicit currency and rounding rules...strong consistency on balance mutation --
// prove it under concurrent debit tests"): Bucket (GET only -- the real TMF654 API has NO
// `POST /bucket` at all, confirmed directly against the swagger), TopupBalance (POST/GET -- the
// real credit/bucket-creation path, see store.hpp's own disclosed interpretation),
// AdjustBalance (POST/GET -- real signed debit/credit), ReserveBalance (POST/GET -- real signed
// reserve/unreserve, sign convention disclosed as this project's own interpretation, not
// confirmed from spec prose), AccumulatedBalance (GET, filtered by `partyAccount.id` -- disclosed:
// this specific query parameter is NOT itemized in the real swagger's own `parameters` list for
// this operation (only fields/offset/limit are), but matches TM Forum's well-known general
// attribute-path filtering convention for Open APIs -- not confirmed from this specific spec
// file's text, flagged rather than silently assumed). Deliberately NOT modeled this pass:
// TransferBalance, BalanceActionHistory (real resources, not needed to prove P4.3's core ask).
//
// Persistence: real PostgreSQL (libpqxx) alone -- see schema.sql's own header for why this
// deliberately deviates from docs/DATA_MODEL.md's original two-store (Redis hot + PostgreSQL
// ledger) E6 sketch: a single-statement atomic `UPDATE ... WHERE balance >= amount` already gives
// genuine strong consistency via PostgreSQL's row-level locking, with no two-store desync risk.
//
// Disclosed simplifications:
// - Not a 3GPP NF: no NRF registration, no OAuth2 bearer-token verification -- same reasoning and
//   same mTLS-only security boundary as bss/product-catalog's own disclosure.
// - Not wired into deploy/docker/docker-compose.yml yet -- verified via a manually-run postgres
//   container, same disclosed gap bss/product-catalog had before its own follow-up closed it.
// - Not yet wired to CHF's rating engine (build_rating_grant) -- CHF still does not call this
//   service to actually debit a real balance when it grants units. That real integration (closing
//   ADR-0048/0050's own disclosed "no balance/wallet deduction against what was already consumed"
//   gap) is P4.3's Rating Function (E5) half, a separate, not-yet-built piece.
// - Real, disclosed sign-convention interpretations for TopupBalance's implicit bucket-creation
//   and ReserveBalance's reserve-vs-unreserve direction -- see the file-level comment above and
//   bss_sid/balance.hpp's own header for the full reasoning.
// - Errors (ADR-0618): the handlers' 400s and 404s are the TMF654 `Error` body via libs/tmf-core
//   (balance_errors.hpp). The sbi-core framework's own errors (404 no route, 405, 501, 413, the
//   duplicate-member 400, the TPS ceiling's 503, the pool-exhaustion and uncaught-exception 500s)
//   are still ProblemDetails -- BSS SBI-03 PR 7.

#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "balance_errors.hpp"
#include "bss_sid/balance.hpp"
#include "order_balances.hpp"
#include "shared_balances.hpp"
#include "store.hpp"
#include "tmf_core/error.hpp"

// docs/DECISIONS.md ADR-0077 -- no hardcoded DB URL/deployment literal in source.
#include "nf_config/nf_config.hpp"

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see bss/balance-management/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see bss/balance-management/CMakeLists.txt)"
#endif

namespace {

using balance_management::guarded;
using balance_management::not_found;
using nlohmann::json;

constexpr const char* kApiRoot = "/tmf-api/prepayBalanceManagement/v4";

// ADR-0862: not a TMF654 field; the CHF sends it when it settles a session.
std::optional<std::string> idempotency_key_of(const sbi_core::http2::Request& req) {
    const auto it = req.headers.find("idempotency-key");
    return it == req.headers.end() ? std::nullopt : std::make_optional(it->second);
}
} // namespace

int main() {
    const auto config = nf_config::load("balance-management", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto self_base = nf_config::require<std::string>(
        config, "self_base_url", "BALANCE_MANAGEMENT_SELF_BASE_URL");
    const auto conninfo =
        nf_config::require<std::string>(config, "database_url", "BALANCE_MANAGEMENT_DATABASE_URL");

    sbi_core::init_logging("balance-management");
    sbi_core::init_tracing("balance-management");
    sbi_core::init_metrics(metrics_bind_address);

    spdlog::info("balance-management: starting (TM Forum TMF654 Prepay Balance Management)");

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/balance-management/cert.pem",
        .key_path = CERTS_DIR "/balance-management/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    const auto db_pool_size = static_cast<std::size_t>(
        nf_config::require<int>(config, "db_pool_size", "BALANCE_MANAGEMENT_DB_POOL_SIZE"));
    balance_management::BalanceStore store(self_base + kApiRoot, conninfo, db_pool_size);
    // Connections of their own, so that orders and purses cannot take those of the charging.
    nf_config::PgPool order_pool(conninfo, std::min<std::size_t>(db_pool_size, 8));
    balance_management::SharedBalances shared(order_pool);
    spdlog::info("balance-management: connected to PostgreSQL");

    auto meter = sbi_core::get_meter("balance-management");
    auto topup_counter =
        meter->CreateUInt64Counter("balance_management_topup_total", "Total TopupBalance creates");
    auto adjust_counter = meter->CreateUInt64Counter("balance_management_adjust_total",
                                                     "Total AdjustBalance creates");
    auto adjust_rejected_counter =
        meter->CreateUInt64Counter("balance_management_adjust_rejected_total",
                                   "Total AdjustBalance creates rejected for insufficient balance");
    auto reserve_counter = meter->CreateUInt64Counter("balance_management_reserve_total",
                                                      "Total ReserveBalance creates");
    auto reserve_rejected_counter = meter->CreateUInt64Counter(
        "balance_management_reserve_rejected_total",
        "Total ReserveBalance creates rejected for insufficient balance");

    // ADR-0450: real observability for ADR-0449's PgPool hardening.
    auto db_pool_in_use_gauge = meter->CreateInt64ObservableGauge(
        "balance_management_db_pool_in_use", "Connections currently leased from the DB pool");
    db_pool_in_use_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* s = static_cast<balance_management::BalanceStore*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(s->pool_in_use()));
            }
        },
        &store);
    auto db_pool_exhaustion_gauge = meter->CreateInt64ObservableGauge(
        "balance_management_db_pool_exhaustion_total",
        "Total times the DB pool had no connection free within its timeout");
    db_pool_exhaustion_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* s = static_cast<balance_management::BalanceStore*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(s->pool_exhaustion_count()));
            }
        },
        &store);

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);

    // P15 / P4.12 (ADR-0280): optional TPS ceiling from this NF's own config (`max_tps`,
    // `tps_burst`), overridable per deployment via SBI_MAX_TPS. Absent means unlimited, so this
    // changes nothing until an operator opts in.
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
        spdlog::info("TPS ceiling active: {} req/s sustained, burst {}",
                     tps_limit.sustained_tps,
                     tps_limit.burst > 0.0 ? tps_limit.burst : tps_limit.sustained_tps);
    }

    // --- Bucket (GET only -- see file header) ---

    server.add_route(
        "GET",
        std::string(kApiRoot) + "/bucket",
        guarded([&store](const sbi_core::http2::Request& req) {
            // ADR-0307: `?relatedParty.id=` is TM Forum's own standard dot-path
            // collection filter, not a bespoke query parameter -- which is why C1
            // needed no new resource. It returns the SHARED buckets that party belongs
            // to, so CHF can ask "does this subscriber draw from a family bucket?" in
            // one call.
            const auto filter = req.query_params.find("relatedParty.id");
            if (filter != req.query_params.end() && !filter->second.empty()) {
                const auto shared = store.find_shared_bucket_for(filter->second);
                json out = json::array();
                if (shared.has_value()) {
                    out.push_back(*shared);
                }
                return sbi_core::http2::Response::json(200, out.dump());
            }
            // ADR-0906: the same kind of filter, for one subscriber's own buckets.
            const auto resource = req.query_params.find("logicalResource.id");
            if (resource != req.query_params.end() && !resource->second.empty()) {
                return sbi_core::http2::Response::json(
                    200, json(store.find_buckets_of_resource(resource->second)).dump());
            }
            return sbi_core::http2::Response::json(200, json(store.list_buckets()).dump());
        }));

    server.add_route("GET",
                     std::string(kApiRoot) + "/bucket/{id}",
                     guarded([&store](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("id");
                         const auto bucket = store.get_bucket(id);
                         if (!bucket.has_value()) {
                             return not_found("Bucket", id);
                         }
                         return sbi_core::http2::Response::json(200, json(*bucket).dump());
                     }));

    // --- AccumulatedBalance (GET, real query filter -- see file header's disclosure) ---

    server.add_route("GET",
                     std::string(kApiRoot) + "/accumulatedBalance",
                     guarded([&store](const sbi_core::http2::Request& req) {
                         const auto it = req.query_params.find("partyAccount.id");
                         if (it == req.query_params.end()) {
                             return balance_management::party_account_id_required();
                         }
                         const auto accumulated = store.get_accumulated_balance(it->second);
                         return sbi_core::http2::Response::json(200, json(accumulated).dump());
                     }));

    // --- TopupBalance ---

    server.add_route("POST",
                     std::string(kApiRoot) + "/topupBalance",
                     guarded([&store, &topup_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = tmf_core::parse_json_body<bss_sid::TopupBalance>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         if (!body->bucket.has_value() || body->bucket->id.empty()) {
                             return balance_management::bucket_id_required();
                         }
                         const auto result = store.topup(*body);
                         topup_counter->Add(1);

                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace("location", *result.record.href);
                         resp.body = json(result.record).dump();
                         return resp;
                     }));

    server.add_route("GET",
                     std::string(kApiRoot) + "/topupBalance/{id}",
                     guarded([&store](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("id");
                         const auto record = store.get_topup(id);
                         if (!record.has_value()) {
                             return not_found("TopupBalance", id);
                         }
                         return sbi_core::http2::Response::json(200, json(*record).dump());
                     }));

    // --- AdjustBalance (real signed debit/credit -- the strong-consistency-under-concurrency
    // mutation P4.3 asks to be proven) ---

    server.add_route("POST",
                     std::string(kApiRoot) + "/adjustBalance",
                     guarded([&store, &adjust_counter, &adjust_rejected_counter](
                                 const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = tmf_core::parse_json_body<bss_sid::AdjustBalance>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         if (!body->bucket.has_value() || body->bucket->id.empty()) {
                             return balance_management::bucket_id_required();
                         }
                         const auto result = store.adjust(*body, idempotency_key_of(req));
                         adjust_counter->Add(1);
                         if (!result.succeeded) {
                             adjust_rejected_counter->Add(1);
                         }

                         // Real TMF654 semantics: an insufficient-balance rejection is a real
                         // business outcome (ActionStatusType "failed"), not an HTTP error -- the
                         // resource is still created (an audit record of the attempt), same as a
                         // declined real-world charge.
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         if (result.replayed) {
                             resp.headers.emplace("x-idempotent-replay", "true");
                         }
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace("location", *result.record.href);
                         resp.body = json(result.record).dump();
                         return resp;
                     }));

    server.add_route("GET",
                     std::string(kApiRoot) + "/adjustBalance/{id}",
                     guarded([&store](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("id");
                         const auto record = store.get_adjust(id);
                         if (!record.has_value()) {
                             return not_found("AdjustBalance", id);
                         }
                         return sbi_core::http2::Response::json(200, json(*record).dump());
                     }));

    // --- ReserveBalance (real signed reserve/unreserve) ---

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/reserveBalance",
        guarded([&store, &reserve_counter, &reserve_rejected_counter](
                    const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = tmf_core::parse_json_body<bss_sid::ReserveBalance>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (!body->bucket.has_value() || body->bucket->id.empty()) {
                return balance_management::bucket_id_required();
            }
            // ADR-0445/0446 increment 2: NOT a TMF654 field -- see
            // BalanceStore::reserve's own header comment. Absent on any caller that
            // isn't CHF's own real charging path, a real, valid state.
            std::optional<std::string> charging_data_ref;
            if (const auto it = req.headers.find("x-chf-charging-data-ref");
                it != req.headers.end()) {
                charging_data_ref = it->second;
            }
            std::optional<double> debit; // ADR-1000: no TMF654 field either
            if (const auto it = req.headers.find("x-chf-debit"); it != req.headers.end()) {
                double value = 0.0;
                const auto* end = it->second.data() + it->second.size();
                const auto [at, error] = std::from_chars(it->second.data(), end, value);
                if (error != std::errc{} || at != end || !std::isfinite(value) || value <= 0.0 ||
                    !body->amount.has_value() || body->amount->amount >= 0.0) {
                    return tmf_core::error_response(
                        400, "x-chf-debit is a positive amount, with an unreserve");
                }
                debit = value;
            }
            // ADR-1006: as much as is left, if that is less. The answer has what was taken.
            const bool up_to = req.headers.contains("x-chf-take-up-to");
            const auto result =
                store.reserve(*body, charging_data_ref, idempotency_key_of(req), debit, up_to);
            reserve_counter->Add(1);
            if (!result.succeeded) {
                reserve_rejected_counter->Add(1);
            }

            sbi_core::http2::Response resp;
            resp.status = 201;
            if (result.debited.has_value()) {
                resp.headers.emplace("x-debit-status", *result.debited);
            }
            if (result.replayed) {
                resp.headers.emplace("x-idempotent-replay", "true");
            }
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", *result.record.href);
            resp.body = json(result.record).dump();
            return resp;
        }));

    server.add_route("GET",
                     std::string(kApiRoot) + "/reserveBalance/{id}",
                     guarded([&store](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("id");
                         const auto record = store.get_reserve(id);
                         if (!record.has_value()) {
                             return not_found("ReserveBalance", id);
                         }
                         return sbi_core::http2::Response::json(200, json(*record).dump());
                     }));

    // ADR-1071: for the bill of a postpaid customer. Not a TMF654 operation, so outside its root.
    server.add_route("POST",
                     "/internal-balance/v1/payers",
                     guarded([&store](const sbi_core::http2::Request& req) {
                         const auto body = json::parse(req.body, nullptr, false);
                         if (!body.is_array() || body.size() > 1000 ||
                             !std::all_of(body.begin(), body.end(), [](const json& one) {
                                 return one.is_string();
                             })) {
                             return tmf_core::error_response(
                                 400, "a list of at most 1000 charging sessions is expected");
                         }
                         return sbi_core::http2::Response::json(
                             200,
                             json(store.payers_of(body.get<std::vector<std::string>>())).dump());
                     }));

    balance_management::add_shared_balance_routes(server, shared);
    balance_management::OrderBalances orders(order_pool);
    balance_management::add_order_balance_routes(server, orders);

    // ADR-1002: a purse ends by itself, and its rest goes back.
    const std::chrono::seconds end_check(
        nf_config::require<int>(config, "purse_end_check_seconds"));
    const std::jthread ending([&shared, end_check](const std::stop_token& stop) {
        std::mutex mutex;
        std::condition_variable_any wake;
        std::unique_lock lock(mutex);
        while (!wake.wait_for(lock, stop, end_check, [&] { return stop.stop_requested(); })) {
            if (stop.stop_requested()) {
                return;
            }
            try {
                if (const auto ended = shared.end_purses(); ended > 0) {
                    spdlog::info("balance-management: {} purse(s) ended", ended);
                }
            } catch (const std::exception& e) {
                spdlog::warn("balance-management: ended purses are looked for again: {}", e.what());
            }
        }
    });

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("balance-management: listening on https://0.0.0.0:{} (TLS 1.3 + mTLS)", port);
    spdlog::info("balance-management: Prometheus metrics at http://{}/metrics",
                 metrics_bind_address);
    // ADR-0808: serve on sbi_core's worker pool (ADR-0239/0670), not one thread. Every CHF grant
    // calls reserveBalance, and on one thread those reserves queued behind each other (measured on
    // the v0.3.3 qualification host: 90.6 CDR/s at 250 UEs, 72.7 at 350). Safe to run in parallel:
    // each handler leases its own connection from the mutex-guarded PgPool (db_pool_size), and a
    // reserve is one conditional UPDATE in its own transaction, so parallel reserves cannot
    // overdraw a bucket (test_balance_lossless ParallelReservesNeverOverdraw). The store has no
    // other shared state; the OpenTelemetry counters are thread-safe.
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
