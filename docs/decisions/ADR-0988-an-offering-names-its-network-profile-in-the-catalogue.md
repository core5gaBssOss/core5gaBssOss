## ADR-0988: An offering names its network profile in the catalogue

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** A customer's slice, data network, speed and policy counter come from `network_profiles` in `config/provisioning.json`. The provisioning looked a profile up by the id of the product offering, so each new product with, for example,
speed steps needed a new entry there and a restart. "Configuration over code" asks for less: a product manager adds a product in the catalogue only.

**Decision:** the offering's `serviceCandidate.id` (TMF620) names the network profile.

- The order of the search: the offering's own id in `network_profiles` (as before), then its service candidate, then `default`.
- It holds for the first order, for a change of product, and for suspend and resume, which write the profile again.
- A service candidate without a profile is no error: the catalogue may use the member for something else. The customer gets the default profile, and the log has a warning.
- The product round has an offering with speed steps of 100, 10 and 1 Mbps (cases 132 to 135). After the charges it asks the PCF for a session policy of each customer and compares the speed in it with the step.

**Rejected alternatives.**

- *A project-owned characteristic on the offering.* TMF620 has a member for what the product needs from the services.
- *Refusing an offering with an unknown candidate.* It would stop orders that work today.

**Not done.**

- A pass that is bought next to the customer's product (ADR-0986) does not change the network profile.
- A change of the candidate in the catalogue reaches a customer with the next order, not at once.
- The speed itself is measured on a phone in the load run, not in the product round.

**Verified.** `CustomerOrders.AnOfferingNamesItsNetworkProfile` with the real UDR and database: first order, change of product, suspend and resume, and a candidate without a profile.
