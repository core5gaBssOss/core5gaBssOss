## ADR-0671: TMF620 ProductSpecificationCharacteristicValueUse id is optional, as the spec defines it

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** The E2E load run's catalog provisioning on mastermind-007 (2026-12-04) posted
product offering prices whose `prodSpecCharValueUse` entries (e.g. `ratingGroup`) had no `id`.
The product catalog rejected them, because `bss_sid::ProductSpecificationCharacteristicValueUse`
held `id` as a required `std::string` and its `from_json` called `j.at("id")`.

`specs/tmforum/TMF620-ProductCatalog-v4.1.0.swagger.json` defines
`ProductSpecificationCharacteristicValueUse` with no `required` list. None of its properties,
`id` included, is mandatory. The catalog was stricter than the spec, so a TMF620-valid request
failed.

**Decision.** `id` is `std::optional<std::string>`:

- `from_json` reads it when present;
- `to_json` writes it only when set, so no id is invented;
- the product-catalog store already keeps it in the nullable `use_id` column, and reads it back
  as optional.

Nothing keys on this id. The CHF finds characteristics by `name` (`find_characteristic_value`),
and the store uses its own surrogate key per owner.

Disclosed limits:

- **Other TMF620 types not re-checked.** Only this schema was compared with the swagger. Other
  bss-sid types may also be stricter than TMF620; that is a separate audit.

**Rejected alternatives.**

- *Generate an id when it is missing.* The response would then carry an id the client never
  sent and the spec does not require.

**Verified** (2026-12-04, this branch):

- `BssSidProduct.CharacteristicValueUseWithoutIdIsAccepted` in
  `tests/conformance/test_bss_sid_product.cpp` parses a use with no `id` and serialises it back
  without one. All 9 tests of that file pass, built standalone. Against the old struct the test
  does not compile, and the old `from_json` throws on the missing key.
- Every file using the struct compiles syntax-only (6 files in bss, libs, nfs and tests).
