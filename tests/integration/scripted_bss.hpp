#pragma once

// A product catalogue with one price for one rating group, and a balance that keeps what is held
// and what is spent: the BSS side of the CHF, for tests of NFs that charge single events. The CHF
// gets its address in CHF_PRODUCT_CATALOG_BASE and CHF_BALANCE_MANAGEMENT_BASE.

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <map>
#include <mutex>
#include <string>

namespace nf_test {

class ScriptedBss {
public:
    ScriptedBss(int rating_group, double price) : rating_group_(rating_group), price_(price) {}

    double held() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return held_;
    }
    double spent() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return spent_;
    }
    std::atomic<double> credit{10.0};

    // The server must not outlive this object.
    void add_routes(sbi_core::http2::Server& server) {
        const std::string catalog = "/tmf-api/productCatalogManagement/v4";
        const std::string prepay = "/tmf-api/prepayBalanceManagement/v4";
        const nlohmann::json price{
            {"id", "price-events"},
            {"name", "Events"},
            {"price", {{"value", price_ * 100}, {"unit", "EUR"}}},
            {"unitOfMeasure", {{"amount", 100.0}, {"units", "unit"}}},
            {"prodSpecCharValueUse",
             nlohmann::json::array({{{"name", "ratingGroup"},
                                     {"productSpecCharacteristicValue",
                                      nlohmann::json::array({{{"value", rating_group_}}})}}})}};
        const nlohmann::json offering{
            {"id", "offering-events"},
            {"name", "Events"},
            {"isSellable", true},
            {"lifecycleStatus", "Active"},
            {"productOfferingPrice", nlohmann::json::array({{{"id", "price-events"}}})}};
        const auto ok = [](const nlohmann::json& body) {
            return [body](const sbi_core::http2::Request&) {
                return sbi_core::http2::Response::json(200, body.dump());
            };
        };
        server.add_route(
            "GET", catalog + "/productOffering", ok(nlohmann::json::array({offering})));
        server.add_route(
            "GET", catalog + "/productOfferingPrice", ok(nlohmann::json::array({price})));
        server.add_route("GET", catalog + "/productOfferingPrice/{id}", ok(price));
        server.add_route("GET", prepay + "/bucket", ok(nlohmann::json::array()));
        server.add_route(
            "POST", prepay + "/reserveBalance", [this](const sbi_core::http2::Request& req) {
                auto body = nlohmann::json::parse(req.body);
                const double amount = body.at("amount").at("amount").get<double>();
                const std::lock_guard<std::mutex> lock(mutex_);
                if (const auto first = answered_.find(key_of(req)); first != answered_.end()) {
                    return first->second;
                }
                const bool covered = amount <= credit - spent_ - held_ + 1e-9;
                held_ += covered ? amount : 0.0;
                body["id"] = "r";
                body["status"] = covered ? "completed" : "failed";
                return answer(req, body);
            });
        server.add_route(
            "POST", prepay + "/adjustBalance", [this](const sbi_core::http2::Request& req) {
                auto body = nlohmann::json::parse(req.body);
                const std::lock_guard<std::mutex> lock(mutex_);
                if (const auto first = answered_.find(key_of(req)); first != answered_.end()) {
                    return first->second;
                }
                spent_ -= body.at("amount").at("amount").get<double>();
                body["id"] = "a";
                body["status"] = "completed";
                return answer(req, body);
            });
    }

private:
    static std::string key_of(const sbi_core::http2::Request& req) {
        const auto it = req.headers.find("idempotency-key");
        return it == req.headers.end() ? "none" : it->second;
    }
    // As the balance management: a repeated request gets the first answer. Holds mutex_.
    sbi_core::http2::Response answer(const sbi_core::http2::Request& req,
                                     const nlohmann::json& body) {
        auto resp = sbi_core::http2::Response::json(201, body.dump());
        if (key_of(req) != "none") {
            answered_.emplace(key_of(req), resp);
        }
        return resp;
    }

    const int rating_group_;
    const double price_; // of one unit
    std::mutex mutex_;
    std::map<std::string, sbi_core::http2::Response> answered_;
    double held_ = 0.0;
    double spent_ = 0.0;
};

} // namespace nf_test
