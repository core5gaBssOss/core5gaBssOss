## ADR-0940: NWDAF SM_CONGESTION: how long congestion control kept each phone waiting

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (user decision: the missing NWDAF parts on a branch of their own).

**Context.** SM_CONGESTION (TS 23.288 6.12) tells how the congestion control has treated each phone, so that it can be fair. The SMF itself keeps no
such history.

**Decision.**

- The NWDAF subscribes once to SMCC_EXP at the SMF, for any UE (6.12.4 step 2), and keeps the events as long as its other collected data.
- The experience of a UE is the sum of the back-off times it was told in the target period, per DNN and S-NSSAI. The limits for medium and high are the
  operator's (table 6.12.3-1, NOTE 1): setting `sm_congestion` of the NWDAF, 60 and 600 seconds as shipped, on its operator screen.
- A UE that asked for a session and never had to wait is in the low list. One that did not ask is in none.
- As TS 29.520 demands: SUPIs, and a DNN, a slice or both. The subsets of `listOfAnaSubsets` are applied. A period that ends in the future is refused
  with `PREDICTION_NOT_ALLOWED`.

**Verified** on 2026-12-27. `NwdafSmCongestion.*`; with the real NRF, SMF and NWDAF `NwdafSmCongestionE2e.WhoHadToWaitForACongestedDnnIsKnown`.

**Not done (disclosed).**

- One SMF, the configured one. If it loses the subscription (a restart), the NWDAF does not notice; the same holds for QOS_MON (ADR-0379).
- What was told counts, not what the phone did: a phone that asks again too early and is refused again adds up both times.
- Establishment requests only, as the SMF reports no others.

**Rejected alternatives.** To count refusals: ten waits of two seconds are not worse than one of ten minutes.
