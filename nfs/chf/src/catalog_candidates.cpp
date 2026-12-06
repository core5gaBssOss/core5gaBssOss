#include "catalog_candidates.hpp"

#include <string>
#include <unordered_map>

namespace chf {

std::vector<CatalogCandidate>
build_catalog_candidates(const std::vector<bss_sid::ProductOffering>& offerings,
                         const std::vector<bss_sid::ProductOfferingPrice>& prices) {
    std::unordered_map<std::string, const bss_sid::ProductOfferingPrice*> price_by_id;
    price_by_id.reserve(prices.size());
    for (const auto& price : prices) {
        if (price.id.has_value()) {
            price_by_id.emplace(*price.id, &price);
        }
    }

    // Same order as the real GET /productOffering response -- "first match wins" (the decoy/
    // wanted-offering ordering test in tests/integration/test_cap_scoped_charging.cpp) depends on
    // this, so it is preserved exactly rather than re-sorted or grouped by rating group.
    std::vector<CatalogCandidate> new_candidates;
    new_candidates.reserve(offerings.size());
    for (const auto& offering : offerings) {
        // ADR-0752: EVERY price ref of the offering is a candidate, in the offering's own ref
        // order, so an offering that prices RG 1 and RG 2 as two prices rates both. Until
        // ADR-0752 only the first ref was consulted, so such an offering could never rate its
        // second rating group. Mirrors the live-fetch path in charging_engine.cpp.
        for (const auto& price_ref : offering.productOfferingPrice) {
            const auto it = price_by_id.find(price_ref.id);
            if (it == price_by_id.end()) {
                // Mirrors the live-fetch path's own "price GET returned non-200/malformed" skip,
                // per price ref: the offering's other prices are still candidates.
                continue;
            }
            new_candidates.push_back(CatalogCandidate{offering, *it->second});
        }
    }
    return new_candidates;
}

} // namespace chf
