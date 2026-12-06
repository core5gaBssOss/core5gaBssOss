#pragma once

#include <vector>

#include "bss_sid/product.hpp"

// ADR-0752: the CHF's rating candidates from the product-catalog's two collections, kept free of
// any SBI client so the ordering rule is testable on its own (tests/integration/
// test_catalog_candidates.cpp). Used by CatalogSnapshot; the live-fetch path in
// charging_engine.cpp walks the same order.
namespace chf {

struct CatalogCandidate {
    bss_sid::ProductOffering offering;
    bss_sid::ProductOfferingPrice price;
};

// One candidate per (offering, price ref) pair whose price is in `prices`: offerings in their
// collection order, then each offering's price refs in its own ref order. A ref whose price is
// missing is skipped on its own; the offering's other prices stay candidates.
std::vector<CatalogCandidate>
build_catalog_candidates(const std::vector<bss_sid::ProductOffering>& offerings,
                         const std::vector<bss_sid::ProductOfferingPrice>& prices);

} // namespace chf
