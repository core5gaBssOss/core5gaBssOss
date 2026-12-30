## ADR-0943: NWDAF NSI_LOAD_LEVEL: the load of a slice and its instance

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (user decision: the missing NWDAF parts on a branch of their own).

**Context.** NSI_LOAD_LEVEL (TS 23.288 6.3) tells the load of a network slice, of its instances, and the numbers behind it. The NWDAF has the NSACF's
counts for SLICE_LOAD_LEVEL (ADR-0649) already. The maximums it needs could be set in its file only, not on the operator screen.

**Decision.**

- One entry per slice: the load level as SLICE_LOAD_LEVEL has it, and average and variance of the registered UEs and the PDU sessions, over the reports
  of the NSACF in the target period.
- The slice instance (`nsiId`) is told only if the operator names it (`nsi_id` in `data_collection.slice_quotas`), for a slice with exactly one. Then
  the load of the slice is that of the instance. A request for another instance gets no entry.
- A subscription with `nsiLevelThrds` gets the slices that have reached theirs, or with EXCEED_LOAD_LEVEL_THR_IND all of them and whether they have.
- `slice_quotas` is on the NWDAF's operator screen now, empty as shipped.

**Verified** on 2026-12-27. `NwdafNsiLoad.*`, `NwdafSliceLoad.*`; with the real NRF and NWDAF `NwdafNsiLoadE2e.TheLoadOfASliceInstanceIsTold`, where the
test brings the NSACF's reports.

**Not done (disclosed).**

- No resource usage (processor, memory, disk) nor how often it crossed a threshold: nothing measures it per slice. No area, no NF types, no
  predictions, no threshold met from above.
- Slices with several instances: nothing here counts per instance.
- "Number of PDU Session establishments" is the number established at the time of each report, which is what the NSACF tells.
- The maximums are typed in twice, at the NSACF and here: no API of the NSACF tells them (ADR-0649).

**Rejected alternatives.** To take the instance from the NSSF: its API tells a UE's instance to an AMF, not the list to the NWDAF.
