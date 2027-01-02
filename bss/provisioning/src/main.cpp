// Provisioning module (project_customer_onboarding_orchestration). Order-to-activation runner:
// accepts a customer order (from the operator GUI / sales point), decomposes it (TMF622->641->652),
// and provisions the customer across nodes as a resumable saga (ADR-0382) -- BSS SID chain, then
// UDR subscription/auth/policy through the UDR's OAM provisioning API. Its own domain DB
// (orchestration) + writes the consolidated charging DB. Fail-fast on any dependency.

#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/otel.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <nf_config/nf_config.hpp>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <thread>

#include "consent.hpp"
#include "order_api_errors.hpp"
#include "provisioning_store.hpp"
#include "slice_service.hpp"
#include "tmf640_events.hpp"
#include "tmf640_service.hpp"
#include "tmf_core/error.hpp"

using nlohmann::json;

namespace {

sbi_core::http2::Response order_answer(const provisioning::ProvisionResult& result, int done) {
    const auto why = result.error.value_or("");
    if (result.status == "rejected") {
        return provisioning::order_api::order_rejected(why);
    }
    if (result.status == "conflict") {
        return provisioning::order_api::order_conflict(why);
    }
    if (result.status == "notFound") {
        return provisioning::order_api::customer_not_found();
    }
    if (result.status == "unavailable") {
        return provisioning::order_api::unavailable(why);
    }
    json out{{"orderId", result.order_id},
             {"accountId", result.customer_account_id},
             {"subscriberId", result.subscriber_id},
             {"supi", result.supi},
             {"msisdn", result.msisdn},
             {"status", result.status},
             {"provisioningTasks", result.tasks}};
    if (result.error) {
        out["error"] = *result.error;
    }
    // 502: a downstream node task failed; the body lists which, and a resend resumes it.
    return sbi_core::http2::Response::json(result.status == "completed" ? done : 502, out.dump());
}

} // namespace

int main() {
    sbi_core::init_logging("provisioning");
    sbi_core::init_tracing("provisioning");

    const auto config = nf_config::load("provisioning", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "PROVISIONING_PORT");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "PROVISIONING_METRICS_BIND_ADDRESS");
    const auto orchestration_url = nf_config::require<std::string>(
        config, "orchestration_database_url", "PROVISIONING_ORCHESTRATION_DATABASE_URL");
    const auto charging_url = nf_config::require<std::string>(
        config, "charging_database_url", "PROVISIONING_CHARGING_DATABASE_URL");
    const auto db_pool_size = static_cast<std::size_t>(
        nf_config::require<int>(config, "db_pool_size", "PROVISIONING_DB_POOL_SIZE"));

    // ADR-0382: UDR adapter -- base URL, serving PLMN, AKA parameters and per-offering network
    // profiles all from config/provisioning.json.
    const auto udr_config = provisioning::parse_udr_adapter_config(config);

    sbi_core::init_metrics(metrics_bind_address);

    // This service's own mTLS identity (CN=provisioning) is what the UDR's OAM API admits.
    provisioning::UdrAdapter udr(udr_config,
                                 sbi_core::http2::TlsConfig{
                                     .cert_path = CERTS_DIR "/provisioning/cert.pem",
                                     .key_path = CERTS_DIR "/provisioning/key.pem",
                                     .ca_path = CERTS_DIR "/ca/ca.crt",
                                 });
    // ADR-1082: what a product costs and includes is asked of the product catalogue.
    sbi_core::http2::Client catalog_client({.cert_path = CERTS_DIR "/provisioning/cert.pem",
                                            .key_path = CERTS_DIR "/provisioning/key.pem",
                                            .ca_path = CERTS_DIR "/ca/ca.crt",
                                            .verify = {}});
    provisioning::ProductCatalog catalog(
        [&catalog_client](const auto& req) { return catalog_client.send(req); },
        nf_config::require<std::string>(
            config, "product_catalog_base_url", "PROVISIONING_PRODUCT_CATALOG_BASE_URL"),
        std::chrono::seconds(nf_config::require<int>(config, "product_catalog_keep_seconds")));
    provisioning::ProvisioningStore store(
        orchestration_url, charging_url, db_pool_size, udr, catalog);
    // ADR-0569: TMF640 Services live in the same orchestration DB, on their own pool.
    provisioning::tmf640::ServiceStore service_store(orchestration_url, db_pool_size);
    // ADR-0936: network slices are Services too; realised by the network slice manager.
    sbi_core::http2::Client slice_manager({.cert_path = CERTS_DIR "/provisioning/cert.pem",
                                           .key_path = CERTS_DIR "/provisioning/key.pem",
                                           .ca_path = CERTS_DIR "/ca/ca.crt",
                                           .verify = {}});
    std::optional<provisioning::tmf640::SliceServices> slices;
    try {
        if (auto settings = provisioning::tmf640::parse_slice_settings(config)) {
            if (udr.has_profile(settings->specification_id)) {
                throw std::invalid_argument("network_slices.service_specification_id is in "
                                            "network_profiles too");
            }
            slices.emplace(std::move(*settings),
                           [&slice_manager](const auto& req) { return slice_manager.send(req); });
        }
    } catch (const std::exception& e) {
        nf_config::fatal("provisioning: " + std::string(e.what()));
    }
    spdlog::info("provisioning: connected to orchestration + charging PostgreSQL");

    auto meter = sbi_core::get_meter("provisioning");
    auto order_counter = meter->CreateUInt64Counter("provisioning_customer_orders_total",
                                                    "Customer provisioning orders processed");
    auto service_create_counter = meter->CreateUInt64Counter(
        "provisioning_tmf640_service_create_total", "TMF640 POST /service requests answered 201");
    auto service_patch_counter =
        meter->CreateUInt64Counter("provisioning_tmf640_service_patch_total",
                                   "TMF640 PATCH /service/{id} requests answered 200");
    auto service_delete_counter =
        meter->CreateUInt64Counter("provisioning_tmf640_service_delete_total",
                                   "TMF640 DELETE /service/{id} requests answered 204");

    // ADR-0450: real observability for ADR-0449's PgPool hardening -- two real, independent pools
    // (orchestration DB, charging DB), reported separately since an exhausted orchestration pool
    // and an exhausted charging pool point an operator at different databases.
    auto orch_pool_in_use_gauge = meter->CreateInt64ObservableGauge(
        "provisioning_orchestration_db_pool_in_use",
        "Connections currently leased from the orchestration-DB pool");
    orch_pool_in_use_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* s = static_cast<provisioning::ProvisioningStore*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(s->orch_pool_in_use()));
            }
        },
        &store);
    auto orch_pool_exhaustion_gauge = meter->CreateInt64ObservableGauge(
        "provisioning_orchestration_db_pool_exhaustion_total",
        "Total times the orchestration-DB pool had no connection free within its timeout");
    orch_pool_exhaustion_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* s = static_cast<provisioning::ProvisioningStore*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(s->orch_pool_exhaustion_count()));
            }
        },
        &store);
    auto charging_pool_in_use_gauge =
        meter->CreateInt64ObservableGauge("provisioning_charging_db_pool_in_use",
                                          "Connections currently leased from the charging-DB pool");
    charging_pool_in_use_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* s = static_cast<provisioning::ProvisioningStore*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(s->charging_pool_in_use()));
            }
        },
        &store);
    auto charging_pool_exhaustion_gauge = meter->CreateInt64ObservableGauge(
        "provisioning_charging_db_pool_exhaustion_total",
        "Total times the charging-DB pool had no connection free within its timeout");
    charging_pool_exhaustion_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* s = static_cast<provisioning::ProvisioningStore*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(s->charging_pool_exhaustion_count()));
            }
        },
        &store);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/provisioning/cert.pem",
        .key_path = CERTS_DIR "/provisioning/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);

    server.add_route("POST",
                     "/provisioning/v1/customerOrder",
                     [&store, &order_counter](const sbi_core::http2::Request& req) {
                         json body;
                         try {
                             body = json::parse(req.body);
                         } catch (const std::exception&) {
                             // parse_error's text can quote the input, and the body carries SIM
                             // keys.
                             return provisioning::order_api::malformed_body();
                         }
                         order_counter->Add(1);
                         return order_answer(store.create_customer_order(body), 201);
                     });

    // ADR-0876, ADR-0986: change, suspend, resume or end a customer's service, or add a product for
    // a time. Answered 200.
    server.add_route("POST",
                     "/provisioning/v1/customerChange",
                     [&store, &order_counter](const sbi_core::http2::Request& req) {
                         const auto body = json::parse(req.body, nullptr, false);
                         if (!body.is_object()) {
                             return provisioning::order_api::malformed_body();
                         }
                         order_counter->Add(1);
                         return order_answer(store.change_customer(body), 200);
                     });

    // ADR-0987: the limits of a company's departments and employees.
    server.add_route(
        "POST", "/provisioning/v1/companyLimit", [&store](const sbi_core::http2::Request& req) {
            const auto body = json::parse(req.body, nullptr, false);
            if (!body.is_object()) {
                return provisioning::order_api::malformed_body();
            }
            const auto result = store.set_company_limit(body);
            if (result.status == "completed") {
                return sbi_core::http2::Response::json(
                    200, store.company_limits(body.at("company"))->dump());
            }
            return result.status == "notFound"
                       ? provisioning::order_api::company_not_found()
                       : provisioning::order_api::order_rejected(*result.error);
        });
    server.add_route("GET",
                     "/provisioning/v1/companyLimit/{company}",
                     [&store](const sbi_core::http2::Request& req) {
                         const auto limits = store.company_limits(req.path_params.at("company"));
                         return limits.has_value()
                                    ? sbi_core::http2::Response::json(200, limits->dump())
                                    : provisioning::order_api::company_not_found();
                     });

    // ADR-1065: what a customer agrees to. It is kept in the UDR, where the core reads it.
    const auto consent_answer = [&udr](const std::string& supi, const json& change) {
        const auto now = udr.consent(supi, change);
        if (now.has_value()) {
            return sbi_core::http2::Response::json(200,
                                                   provisioning::consent_shown(supi, *now).dump());
        }
        return now.error() == 404 ? provisioning::order_api::customer_not_found()
                                  : provisioning::order_api::udr_unavailable();
    };
    server.add_route(
        "POST", "/provisioning/v1/consent", [consent_answer](const sbi_core::http2::Request& req) {
            const auto body = json::parse(req.body, nullptr, false);
            if (!body.is_object()) {
                return provisioning::order_api::malformed_body();
            }
            const auto change = provisioning::consent_document(body);
            return change.has_value() ? consent_answer(body.at("supi").get<std::string>(), *change)
                                      : provisioning::order_api::order_rejected(change.error());
        });
    server.add_route("GET",
                     "/provisioning/v1/consent/{supi}",
                     [consent_answer](const sbi_core::http2::Request& req) {
                         return consent_answer(req.path_params.at("supi"), nullptr);
                     });

    // ADR-1006: what is left of the included amounts.
    server.add_route(
        "GET", "/provisioning/v1/included/{supi}", [&store](const sbi_core::http2::Request& req) {
            return sbi_core::http2::Response::json(
                200, store.included(req.path_params.at("supi")).dump());
        });

    // ADR-1002: purses.
    const auto purse_answer = [&store](const provisioning::ProvisionResult& result,
                                       const std::string& purse,
                                       int status) {
        namespace api = provisioning::order_api;
        if (result.status == "completed") {
            return sbi_core::http2::Response::json(status, store.purse(purse)->dump());
        }
        return result.status == "conflict"   ? api::order_conflict(*result.error)
               : result.status == "notFound" ? api::purse_not_found()
                                             : api::order_rejected(*result.error);
    };
    server.add_route("POST",
                     "/provisioning/v1/purse",
                     [&store, purse_answer](const sbi_core::http2::Request& req) {
                         const auto body = json::parse(req.body, nullptr, false);
                         if (!body.is_object()) {
                             return provisioning::order_api::malformed_body();
                         }
                         const auto result = store.open_purse(body);
                         if (result.status == "notFound") { // the owner's balance, not the purse
                             return provisioning::order_api::order_rejected(*result.error);
                         }
                         const auto name = result.status == "completed"
                                               ? body.at("purse").get<std::string>()
                                               : std::string();
                         return purse_answer(result, name, 201);
                     });
    server.add_route(
        "GET", "/provisioning/v1/purse/{purse}", [&store](const sbi_core::http2::Request& req) {
            const auto purse = store.purse(req.path_params.at("purse"));
            return purse.has_value() ? sbi_core::http2::Response::json(200, purse->dump())
                                     : provisioning::order_api::purse_not_found();
        });
    server.add_route("POST",
                     "/provisioning/v1/purse/{purse}/close",
                     [&store, purse_answer](const sbi_core::http2::Request& req) {
                         const auto& purse = req.path_params.at("purse");
                         return purse_answer(store.close_purse(purse), purse, 200);
                     });
    using PurseChange = provisioning::ProvisionResult (provisioning::ProvisioningStore::*)(
        const std::string&, const json&);
    for (const auto& [what, change] :
         {std::pair<const char*, PurseChange>{"confirm",
                                              &provisioning::ProvisioningStore::confirm_purse},
          {"members", &provisioning::ProvisioningStore::change_purse_members}}) {
        server.add_route("POST",
                         std::string("/provisioning/v1/purse/{purse}/") + what,
                         [&store, purse_answer, change](const sbi_core::http2::Request& req) {
                             const auto body = json::parse(req.body, nullptr, false);
                             if (!body.is_object()) {
                                 return provisioning::order_api::malformed_body();
                             }
                             const auto& purse = req.path_params.at("purse");
                             return purse_answer((store.*change)(purse, body), purse, 200);
                         });
    }

    server.add_route("GET",
                     "/provisioning/v1/customerOrder/{id}",
                     [&store](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("id");
                         const auto order = store.get_order(id);
                         if (!order) {
                             // ADR-0615: ProblemDetails like the rest of this API, was
                             // {"error": "order not found"}.
                             return provisioning::order_api::order_not_found();
                         }
                         return sbi_core::http2::Response::json(200, order->dump());
                     });

    // --- TMF640 Service Activation and Configuration v4 (ADR-0558 increment 1, ADR-0569) ---
    // Errors are the TMF640 Error {code, reason, message, status} built by tmf_core (ADR-0612,
    // ADR-0615), not ProblemDetails.
    const auto tmf_error = [](int status, std::string message) {
        return tmf_core::error_response(status, std::move(message));
    };
    const std::string service_root = std::string(provisioning::tmf640::kApiRoot) + "/service";

    // TMF640 event notifications (ADR-0586, N1-N5): in-memory listeners, best-effort delivery.
    namespace t640 = provisioning::tmf640;
    t640::EventHub event_hub(
        sbi_core::http2::TlsConfig{
            .cert_path = CERTS_DIR "/provisioning/cert.pem",
            .key_path = CERTS_DIR "/provisioning/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
        },
        64,
        1024);
    const std::string hub_root = std::string(t640::kApiRoot) + "/hub";

    server.add_route(
        "POST", hub_root, [&event_hub, hub_root, tmf_error](const sbi_core::http2::Request& req) {
            auto sub = event_hub.register_listener(req.body);
            if (!sub.has_value()) {
                return t640::error_response(sub.error());
            }
            auto resp = sbi_core::http2::Response::json(201, sub->dump());
            resp.headers.emplace("location", hub_root + "/" + sub->at("id").get<std::string>());
            return resp;
        });

    server.add_route(
        "DELETE", hub_root + "/{id}", [&event_hub, tmf_error](const sbi_core::http2::Request& req) {
            if (!event_hub.unregister_listener(req.path_params.at("id"))) {
                return tmf_error(404, "no listener with this id");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        service_root,
        [&service_store, &udr, &slices, &service_create_counter, &event_hub](
            const sbi_core::http2::Request& req) {
            const auto answer = [&](const tl::expected<json, t640::ServiceError>& created) {
                if (!created.has_value()) {
                    return t640::error_response(created.error());
                }
                service_create_counter->Add(1);
                event_hub.publish(t640::make_event(t640::kServiceCreateEvent, *created));
                auto resp = sbi_core::http2::Response::json(201, created->dump());
                resp.headers.emplace("location", created->at("href").get<std::string>());
                return resp;
            };
            if (slices.has_value() && slices->is_slice(json::parse(req.body, nullptr, false))) {
                return answer(slices->create(service_store, req.body));
            }
            auto valid = provisioning::tmf640::validate_create(
                req.body, [&udr](const std::string& id) { return udr.has_profile(id); });
            if (!valid.has_value()) {
                return t640::error_response(valid.error());
            }
            return answer(t640::create_service(service_store, udr, *valid));
        });

    server.add_route(
        "GET", service_root, [&service_store, tmf_error](const sbi_core::http2::Request& req) {
            if (req.query_params.contains("fields")) {
                return tmf_error(400, "the fields parameter is deferred for future implementation");
            }
            const auto number = [&req](const char* name,
                                       std::size_t dflt) -> std::optional<std::size_t> {
                const auto it = req.query_params.find(name);
                if (it == req.query_params.end()) {
                    return dflt;
                }
                const auto& s = it->second;
                if (s.empty() || s.size() > 9 ||
                    !std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                    return std::nullopt;
                }
                return static_cast<std::size_t>(std::stoul(s));
            };
            const auto offset = number("offset", 0);
            const auto limit = number("limit", 100);
            if (!offset || !limit || *limit == 0 || *limit > 1000) {
                return tmf_error(400, "offset must be a non-negative integer and limit 1 to 1000");
            }
            const auto page = service_store.list(*offset, *limit);
            auto resp = sbi_core::http2::Response::json(200, json(page.items).dump());
            resp.headers.emplace("x-total-count", std::to_string(page.total));
            resp.headers.emplace("x-result-count", std::to_string(page.items.size()));
            return resp;
        });

    server.add_route("GET",
                     service_root + "/{id}",
                     [&service_store, tmf_error](const sbi_core::http2::Request& req) {
                         if (req.query_params.contains("fields")) {
                             return tmf_error(
                                 400, "the fields parameter is deferred for future implementation");
                         }
                         const auto service = service_store.get(req.path_params.at("id"));
                         if (!service) {
                             return tmf_error(404, "no Service with this id");
                         }
                         return sbi_core::http2::Response::json(200, service->dump());
                     });

    server.add_route(
        "PATCH",
        service_root + "/{id}",
        [&service_store, &udr, &slices, &service_patch_counter, &event_hub, tmf_error](
            const sbi_core::http2::Request& req) {
            // TMF640 Service_Update is applied as RFC 7396 merge-patch (ADR-0576).
            const auto ct = req.headers.find("content-type");
            if (ct != req.headers.end() && ct->second.rfind("application/json", 0) != 0 &&
                ct->second.rfind("application/merge-patch+json", 0) != 0) {
                return tmf_error(400,
                                 "content-type must be application/merge-patch+json or "
                                 "application/json");
            }
            std::string previous_state;
            const auto id = req.path_params.at("id");
            const auto stored = slices.has_value() ? service_store.get(id) : std::nullopt;
            auto patched =
                stored.has_value() && slices->is_slice(*stored)
                    ? slices->patch(service_store, id, req.body, &previous_state)
                    : t640::patch_service(service_store, udr, id, req.body, &previous_state);
            if (!patched.has_value()) {
                return t640::error_response(patched.error());
            }
            service_patch_counter->Add(1);
            event_hub.publish(t640::make_event(t640::kServiceAttributeValueChangeEvent, *patched));
            if (patched->value("state", std::string()) != previous_state) {
                event_hub.publish(t640::make_event(t640::kServiceStateChangeEvent, *patched));
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    // DELETE /service/{id} (ADR-0585): an active or inactive Service is barred at the UDR first;
    // the subscriber stays provisioned there (mapping row A5).
    server.add_route("DELETE",
                     service_root + "/{id}",
                     [&service_store, &udr, &slices, &service_delete_counter, &event_hub](
                         const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("id");
                         const auto stored =
                             slices.has_value() ? service_store.get(id) : std::nullopt;
                         auto deleted = stored.has_value() && slices->is_slice(*stored)
                                            ? slices->remove(service_store, id)
                                            : t640::delete_service(service_store, udr, id);
                         if (!deleted.has_value()) {
                             return t640::error_response(deleted.error());
                         }
                         service_delete_counter->Add(1);
                         event_hub.publish(t640::make_event(t640::kServiceDeleteEvent, *deleted));
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // ADR-0986: bought products end by themselves.
    const auto product_end_check = std::chrono::seconds(nf_config::require<int>(
        config, "product_end_check_seconds", "PROVISIONING_PRODUCT_END_CHECK_SECONDS"));
    if (product_end_check < std::chrono::seconds(1)) {
        nf_config::fatal("provisioning: product_end_check_seconds must be 1 or more");
    }
    const std::jthread product_ends([&store, product_end_check](const std::stop_token& stop) {
        std::mutex mutex;
        std::condition_variable_any wake;
        std::unique_lock lock(mutex);
        while (!stop.stop_requested()) {
            wake.wait_for(lock, stop, product_end_check, [] { return false; });
            if (stop.stop_requested()) {
                return;
            }
            try {
                // ADR-1072: many can end at the same moment, such as at the start of a month.
                std::size_t ended = 1;
                while (ended > 0 && !stop.stop_requested()) {
                    ended = store.end_expired_products();
                    if (ended > 0) {
                        spdlog::info("provisioning: {} step(s) for products whose time is over",
                                     ended);
                    }
                }
                if (const auto ended = store.end_purses(); ended > 0) { // ADR-1002
                    spdlog::info("provisioning: {} purse(s) ended", ended);
                }
            } catch (const std::exception& e) {
                spdlog::warn("provisioning: ended products are looked for again: {}", e.what());
            }
        }
    });

    spdlog::info("provisioning: listening on https://0.0.0.0:{} (TLS 1.3 + mTLS)", port);
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
