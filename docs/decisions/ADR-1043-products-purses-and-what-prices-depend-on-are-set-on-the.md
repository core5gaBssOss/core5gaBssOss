## ADR-1043: Products, purses and what prices depend on are set on the operator's screens

**Date:** 2026-12-31. **Status:** Accepted: the user made it a binding rule on 2026-12-31 ("All new products should have gui level configuration", "I want to see everything in gui and dashboard configured").

**Context.** The 53 ideas and 55 packages were made by scripts. On the console a price could only be written as the raw TMF620 object with its rules in JSON, an offering and its prices were separate proposals, and purses (ADR-1002) and facts (ADR-1003) had no screen.

**Decision:**
- **Products.** One form for a whole product: its term, its prices, and for each price the services, the conditions on any parameter (ADR-1042) and each rule that the CHF knows. `product.schema.json` describes it once, for the browser and for the console's backend, which checks it again. The backend translates it into the TMF620 prices and the offering. It is one proposal, and a second person approves it. If the catalogue refuses a part, the prices made before are taken back.
- **The list** shows every offering of the catalogue in words, and names each rule that the form does not know.
- **Ready products.** 146 products and 12 purses can be loaded into the forms: the 46 standard ones, the 53 ideas and the 55 packages. `derive_product_templates.py` makes them from the scripts that test the same products, and CI fails when they differ.
- **Change.** A customer keeps the product that was bought. A change is a new product, and the old one goes out of sale: `PATCH /productOffering/{id}` is new in the catalogue, for the name, description, version, state and `isSellable`.
- **Purses** can be opened, shown, given members, confirmed and closed. **Charging** shows and sets facts, with a reason, and shows how a charge came about (ADR-0867). Both are for the back office (`purse:manage`, `charging_fact:read`, `charging_fact:set`, `charge:read`) and leave a trail. The backend gets a token for the CHF from the NRF (`chf_base_url`, `nrf_base_url`).
- **The check.** `check_product_schema.py` reads which rules the CHF takes from a price and which members the service takes for a purse. CI fails when one has no field, or a field has no rule.
- **Settings.** `derive_nf_config_schemas.py` refuses a setting that the console could only show as raw text: a list, group or value whose content nobody described. 17 were left; they have fields now.

**Not done:**
- A purse and a fact take effect at once, without a second person, as the limits of a company do (ADR-0987).
- The purses are not listed: one is shown by its name.
- The check covers prices and purses. Settings of the functions have their own derivation (ADR-1022); the other tables of the databases have no such check yet.
- The time of an end of sale cannot be set. `serviceCandidate`, the speed profile, is typed, not chosen.
- The Helm chart of the console still has no settings file (ADR-1022).

**Rejected alternatives.** *Rules in the raw TMF620 form*: an operator would have to know the JSON of the CHF. *Changing a price in place*: customers would pay something else than what they bought.

**Verified:** `Products.*` (5) and `BffSecurity.*` (AWholeProductIsProposedOnceAndMadeAfterApproval, OnlyTheBackOfficeHandlesPurses, OnlyTheBackOfficeSetsWhatAPriceDependsOn), `ProductCatalogPostgresTest.AnOfferingGoesOutOfSaleAndKeepsTheRest`; `gui/web/scripts/render_smoke.py` sends every ready product through the form in a browser and compares what is proposed. Not tried: the screens against the running installation.
