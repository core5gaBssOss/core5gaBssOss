## ADR-0855: Speed levels of 100, 10 and 1 Mbps for throttled bundles

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** The user asked for throttled bundles with several speeds. Policy counters (ADR-0833), the
PCF's actions and the UPF's Session-AMBR (ADR-0846) can do it, but nothing was configured, and onboarding
could not say which customer has a throttled bundle.

**Decision.**

| Spent this month | Status (CHF `policy_counters`) | Speed (PCF `policy_counter_actions`) |
|---|---|---|
| below 10 | `full-speed` | the customer's own |
| 10 | `100-mbps` | 100 Mbps up and down |
| 20 | `10-mbps` | 10 Mbps |
| 30 | `1-mbps` | 1 Mbps |

The counter is `speed-limit`. A network profile with `policy_counter` gives its customers this limit: onboarding
writes `subscSpendingLimits` and `spendLimInfo` (TS29519_Policy_Data.yaml), which the PCF already reads. The
shipped profile is `rfs-5g-data-speed-limit`. All other customers keep their speed. Amounts, speeds and
statuses are data and can be changed on the operator screens; the amounts are lab values.

**Not done (disclosed).**

- The counter counts money, in one currency, not gigabytes (ADR-0833).
- The CHF counts for every customer, also those without a limit: one Valkey write per grant. The cost at
  100,000 subscribers is not measured.
- A level replaces the session's speed. A customer whose own speed is lower would get faster, so a bundle
  below 100 Mbps needs its own counter.
- `spendLimInfo` needs a status; onboarding writes `unknown`, and the PCF uses the CHF's answer.

**Verified.** `N28SpendingCounters.AThrottledBundleStepsDownThroughTheShippedSpeedLevels` with the real nrf, chf and pcf, the shipped counter and actions, and a tenth of the amounts: 100, 10 and 1 Mbps reach the SMF's endpoint, and the next session starts at 1 Mbps. Not run with a real UPF.
