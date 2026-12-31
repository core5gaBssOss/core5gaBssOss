## ADR-1035: Rules of the PCF and default products follow the settings

**Date:** 2026-12-31. **Status:** Accepted (point 9 of ADR-1024), second step after ADR-1029.

**Context.** ADR-1029 lets a node take settings while it runs. The rules of the PCF for traffic influence and analytics, and the default products of the CHF, still waited for a restart.

**Decision:**

- **`traffic_influence_policies` of the PCF.** With other policies the PCF renews its subscription at the UDR and looks at each running session again. A session gets the rule that it has now, or loses it. Without policies the subscription ends.
- **`analytics_actions` of the PCF.** With other actions the PCF renews its subscription at the NWDAF. A limit that has started keeps its rate and ends at its time.
- **`customer_products` of the CHF.** `default_offering_ids` and `cache_seconds` are taken from the next request on. `enabled` waits for a restart: it changes how every customer is priced and whether a bill has products paid once.

**Rejected alternatives.**

- *Ending a limit when its action is removed.* The operator changes what is to happen from now on; a subscriber with abnormal traffic a minute ago is still that.
- *All of `customer_products` at a restart.* A new default product is what an operator changes in the middle of a day.

**Limits.**

- `traffic_influence_resync_seconds`, `analytics_resync_seconds` and all other settings of these nodes still need a restart, but for those of ADR-1029.
- An open session of a customer without an own product gets the price of the other default product at its next request for quota, as with a price that changes in the catalogue. Its use is settled as a share of all that it was granted, so such a session pays a mix of the two prices.

**Verified.** `PcfInfluence.OtherPoliciesAreTakenWhileItRuns`, `PcfAnalytics.OtherActionsAreTakenWhileItRuns`, `ChfDefaultProducts.AreTakenWhileItRuns`.
