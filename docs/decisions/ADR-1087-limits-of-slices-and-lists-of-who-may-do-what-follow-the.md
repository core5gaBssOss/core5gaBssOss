## ADR-1087: Limits of slices and lists of who may do what follow the settings

**Date:** 2027-01-02. **Status:** Accepted (point 9 of ADR-1024), sixth step after ADR-1029 and ADR-1035 to ADR-1038.

**Context.** When an operator takes a permission away from an application's provider, it must end at once, not at the next restart. The same holds for the number of phones of a slice when a large event begins.

**Decision.** While they run,

- **the NSACF** takes `slices` (how many phones and sessions each may have) and `eac_activation_percent`, in the way a slice manager sets them (ADR-0935): what is admitted stays admitted, also above a lower limit, and nothing new comes in until the number is below it. A slice that is taken out is not known any more.
- **the EES** takes `providers`, `location_providers`, `client_info_providers`, `influence_providers` and `load_consumers`.
- **the ECS** takes `providers` and `consumers`; **the ADAES** takes `consumers` and `group_consumers`.

The lists of a function are taken together or not at all, and count from the next request on.

**Rejected alternatives.**

- *Ending what was allowed before.* A subscription of a provider whose permission goes may serve a phone at that moment. The operator removes it, or it ends with its lifetime.

**Limits.**

- Subscriptions that exist go on after the permission of their owner was taken away, until their lifetime is over (`subscription_max_lifetime_seconds`).
- With a primary NSACF the numbers come from there, as before (ADR-0914).
- The addresses, partners, sites and lifetimes of the edge functions still need a restart.

**Verified.** 2027-01-02: `scripts/test/node-config-cluster.py`, 84 of 84. A running NSACF tells other limits for a slice, knows a new slice, and refuses a negative limit and keeps what it had; a running ADAES refuses a caller that is no longer on the list. `ees_tests` (43), `ecs_tests` (15), `adaes_tests` (14) and `nsacf_hierarchy_integration_tests` (2) pass. Not tried: a change of the lists of the EES and the ECS while they run; they are taken by the same code as those of the ADAES.
