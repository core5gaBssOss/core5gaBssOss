## ADR-0752: CHF rates every price of an offering, not only the first

**Date:** 2026-12-06. **Status:** Accepted. User-approved (2026-12-06, "approve A and B"), after
the v0.3.0 qualification run (ADR-0744) on mastermind-007 found the defect.

**Context.** The CHF picks the price to rate a request against by scanning (offering, price) pairs
in catalogue order, first match wins (ADR-0303, ADR-0446). Both sources of those pairs looked only
at the FIRST `productOfferingPrice` ref of each offering:

- the catalogue snapshot, `nfs/chf/src/catalog_snapshot.cpp` ("only the FIRST price ref is ever
  consulted there, so only it is cached here");
- the live-fetch fallback in `build_rating_grant`, `nfs/chf/src/charging_engine.cpp`
  (`offering.productOfferingPrice.front().id`).

So an offering that prices several rating groups as separate prices rated only the first. The
voice kit's own `seed-voice-data-offering.sh` (ADR-0745) builds exactly that shape: one offering,
RG 1 data price and RG 2 voice price. The qualification run's smoke test charged nothing on RG 2
("no Active/isSellable ProductOfferingPrice configures ratingGroup 2"). The run worked around it with
one price whose `ratingGroup` is the array `[1, 2]` (ADR-0309).

TMF620 lets a ProductOffering carry many prices, and the README's product table describes
offerings with separate data and voice prices; consulting only the first was an implementation
shortcut, not a product rule.

**Decision:** Every price ref of an offering is a rating candidate.

- `build_catalog_candidates` (new, `nfs/chf/src/catalog_candidates.cpp`, a pure function) builds one
  candidate per (offering, price ref) pair: offerings in collection order, then each offering's refs
  in its own order. A ref whose price is missing is skipped on its own; the offering's other prices
  stay candidates. `CatalogSnapshot::refresh` uses it.
- The live-fetch path in `build_rating_grant` walks the same order: one
  `GET /productOfferingPrice/{id}` per ref, stopping at the first match.
- Matching itself is unchanged: `try_rate_against` (offering Active/isSellable, ratingGroup,
  chargingScope, unitOfMeasure) decides, first match wins. An offering whose first price already
  matched rates exactly as before.

Tests: `tests/integration/test_catalog_candidates.cpp`, `CatalogCandidates.*` (4 tests). Three fail
on the old first-ref-only rule (checked by building them against it):
`AnOfferingsSecondPriceIsRatedForItsRatingGroup`, `OfferingOrderStillDecidesTheFirstMatch`,
`AMissingPriceSkipsOnlyThatRef`.

**Verified:** `CatalogCandidates.*` (4 tests) pass, built standalone against this tree with the
CHF's `catalog_candidates.cpp` and `charging_scope.cpp`; 3 of them fail against the old
first-ref-only rule (built and run). `catalog_snapshot.cpp` and `charging_engine.cpp` pass a
syntax-only compile. Full build and suites: this PR's CI.

**Rejected alternatives.**

- *Keep first-price-only and document "one price per offering".* The voice kit, the README product
  table and TMF620 all model several prices per offering; the rule would have to be worked around
  in every catalogue.
- *Pick the "best" price across all candidates (cheapest, most specific scope).* A different
  rating policy, not a fix; it would change which offering wins for existing catalogues. First match
  in catalogue order stays (ADR-0303).
- *Group candidates by rating group in the snapshot.* Faster lookup, but it re-orders candidates and
  could change first-match results; the snapshot stays a dumb, order-preserving cache (ADR-0446).

**Limits.** The price's own `lifecycleStatus` is still not checked (only the offering's), as before
this ADR; with all refs now consulted, a Retired price on an Active offering can match. Disclosed,
not changed here. The live-fetch path now makes one price GET per ref instead of one per offering
until it matches; it is only the fallback before the snapshot is ready. No end-to-end run of this
change yet; the next qualification run is the first.
