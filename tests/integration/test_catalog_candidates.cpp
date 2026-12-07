// ADR-0752: every price of an offering is a rating candidate, not only the first.
//
// Found by the v0.3.0 qualification run (ADR-0744): seed-voice-data-offering.sh creates ONE
// offering with TWO prices (RG 1 data, RG 2 voice), and the CHF never rated RG 2, because both its
// catalog snapshot and its live-fetch path consulted only productOfferingPrice.front(). These
// tests pin the candidate order the CHF rates in: offerings in collection order, then each
// offering's price refs in their own order, first match wins.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "catalog_candidates.hpp"
#include "charging_engine.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

bss_sid::ProductOfferingPrice price_for_rating_group(const std::string& id, std::int64_t rg) {
    bss_sid::ProductOfferingPrice price{};
    price.id = id;
    price.name = "price " + id;
    price.lifecycleStatus = "Active";
    bss_sid::ProductSpecificationCharacteristicValueUse use;
    use.id = "rg-" + id;
    use.name = "ratingGroup";
    bss_sid::CharacteristicValueSpecification value;
    value.value = json(rg);
    use.productSpecCharacteristicValue.push_back(value);
    price.prodSpecCharValueUse.push_back(use);
    return price;
}

bss_sid::ProductOffering offering_with_prices(const std::string& id,
                                              const std::vector<std::string>& price_ids) {
    bss_sid::ProductOffering offering{};
    offering.id = id;
    offering.name = "offering " + id;
    offering.lifecycleStatus = "Active";
    offering.isSellable = true;
    for (const auto& price_id : price_ids) {
        bss_sid::ProductOfferingPriceRef ref;
        ref.id = price_id;
        offering.productOfferingPrice.push_back(ref);
    }
    return offering;
}

// The rating-group part of the CHF's first-match scan over the candidates, using the CHF's own
// matcher: the id of the first candidate price whose ratingGroup covers `rg`.
std::optional<std::string> first_price_for(const std::vector<chf::CatalogCandidate>& candidates,
                                           std::int64_t rg) {
    for (const auto& candidate : candidates) {
        for (const auto& use : candidate.price.prodSpecCharValueUse) {
            if (use.name != "ratingGroup" || use.productSpecCharacteristicValue.empty()) {
                continue;
            }
            const auto& value = use.productSpecCharacteristicValue.front().value;
            if (value.has_value() && chf::rating_group_matches(*value, rg)) {
                return candidate.price.id;
            }
        }
    }
    return std::nullopt;
}

} // namespace

TEST(CatalogCandidates, AnOfferingsSecondPriceIsRatedForItsRatingGroup) {
    // The voice kit's shape: one offering, data on RG 1 and voice on RG 2 as two prices.
    const std::vector<bss_sid::ProductOfferingPrice> prices{price_for_rating_group("data", 1),
                                                            price_for_rating_group("voice", 2)};
    const std::vector<bss_sid::ProductOffering> offerings{
        offering_with_prices("voice-data", {"data", "voice"})};

    const auto candidates = chf::build_catalog_candidates(offerings, prices);

    ASSERT_EQ(candidates.size(), 2U);
    EXPECT_EQ(candidates[0].price.id, "data");
    EXPECT_EQ(candidates[1].price.id, "voice");
    EXPECT_EQ(first_price_for(candidates, 1), "data");
    EXPECT_EQ(first_price_for(candidates, 2), "voice")
        << "an offering's second price must be rated for its own rating group";
}

TEST(CatalogCandidates, OfferingOrderStillDecidesTheFirstMatch) {
    // Offering A prices RG 1; offering B prices RG 1 and RG 2. RG 1 stays with A (first offering
    // in collection order, as before ADR-0752); RG 2 now reaches B's second price.
    const std::vector<bss_sid::ProductOfferingPrice> prices{price_for_rating_group("a-data", 1),
                                                            price_for_rating_group("b-data", 1),
                                                            price_for_rating_group("b-voice", 2)};
    const std::vector<bss_sid::ProductOffering> offerings{
        offering_with_prices("A", {"a-data"}), offering_with_prices("B", {"b-data", "b-voice"})};

    const auto candidates = chf::build_catalog_candidates(offerings, prices);

    ASSERT_EQ(candidates.size(), 3U);
    EXPECT_EQ(candidates[0].offering.id, "A");
    EXPECT_EQ(candidates[1].offering.id, "B");
    EXPECT_EQ(candidates[2].offering.id, "B");
    EXPECT_EQ(first_price_for(candidates, 1), "a-data");
    EXPECT_EQ(first_price_for(candidates, 2), "b-voice");
}

TEST(CatalogCandidates, AMissingPriceSkipsOnlyThatRef) {
    const std::vector<bss_sid::ProductOfferingPrice> prices{price_for_rating_group("voice", 2)};
    const std::vector<bss_sid::ProductOffering> offerings{
        offering_with_prices("voice-data", {"not-in-catalog", "voice"})};

    const auto candidates = chf::build_catalog_candidates(offerings, prices);

    ASSERT_EQ(candidates.size(), 1U);
    EXPECT_EQ(candidates[0].price.id, "voice");
}

TEST(CatalogCandidates, AnOfferingWithoutPriceRefsHasNoCandidate) {
    const std::vector<bss_sid::ProductOfferingPrice> prices{price_for_rating_group("data", 1)};
    const std::vector<bss_sid::ProductOffering> offerings{offering_with_prices("empty", {})};

    EXPECT_TRUE(chf::build_catalog_candidates(offerings, prices).empty());
}
