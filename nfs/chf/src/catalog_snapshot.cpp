#include "catalog_snapshot.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>

#include "charging_engine.hpp"

namespace chf {

namespace {
using nlohmann::json;
}

bool CatalogSnapshot::refresh(sbi_core::http2::Client& catalog_client) {
    sbi_core::http2::ClientRequest offerings_req;
    offerings_req.method = "GET";
    offerings_req.url = product_catalog_base() + kProductCatalogApiRoot + "/productOffering";
    auto offerings_resp = catalog_client.send(offerings_req);
    if (!offerings_resp.has_value() || offerings_resp->status != 200) {
        spdlog::warn("chf: catalog snapshot refresh could not reach product-catalog for "
                     "productOffering, keeping previous snapshot");
        return false;
    }

    sbi_core::http2::ClientRequest prices_req;
    prices_req.method = "GET";
    prices_req.url = product_catalog_base() + kProductCatalogApiRoot + "/productOfferingPrice";
    auto prices_resp = catalog_client.send(prices_req);
    if (!prices_resp.has_value() || prices_resp->status != 200) {
        spdlog::warn("chf: catalog snapshot refresh could not reach product-catalog for "
                     "productOfferingPrice, keeping previous snapshot");
        return false;
    }

    std::vector<bss_sid::ProductOffering> offerings;
    std::vector<bss_sid::ProductOfferingPrice> prices;
    try {
        offerings = json::parse(offerings_resp->body).get<std::vector<bss_sid::ProductOffering>>();
        prices = json::parse(prices_resp->body).get<std::vector<bss_sid::ProductOfferingPrice>>();
    } catch (const json::exception& e) {
        spdlog::warn("chf: catalog snapshot refresh got malformed JSON from product-catalog: {}, "
                     "keeping previous snapshot",
                     e.what());
        return false;
    }

    auto new_candidates = build_catalog_candidates(offerings, prices);

    bool uses_facts = false; // ADR-1003
    for (const auto& price : prices) {
        const auto scope = find_characteristic_value(price.prodSpecCharValueUse, "chargingScope");
        if (scope.has_value() && scope->is_object()) {
            for (const auto& [name, required] : scope->items()) {
                uses_facts = uses_facts || name.starts_with("fact.");
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        candidates_ = std::move(new_candidates);
    }
    uses_facts_.store(uses_facts, std::memory_order_release);
    ready_.store(true, std::memory_order_release);
    generation_.fetch_add(1, std::memory_order_acq_rel);
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    last_refresh_unix_ms_.store(now_ms, std::memory_order_release);
    return true;
}

double CatalogSnapshot::age_seconds() const {
    const auto last_ms = last_refresh_unix_ms_.load(std::memory_order_acquire);
    if (last_ms < 0) {
        return -1.0;
    }
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    return static_cast<double>(now_ms - last_ms) / 1000.0;
}

std::vector<CatalogCandidate> CatalogSnapshot::candidates() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return candidates_;
}

} // namespace chf
