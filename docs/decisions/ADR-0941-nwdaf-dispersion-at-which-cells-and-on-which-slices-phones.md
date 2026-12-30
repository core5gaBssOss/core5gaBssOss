## ADR-0941: NWDAF DISPERSION: at which cells and on which slices phones use their data

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (user decision: the missing NWDAF parts on a branch of their own).

**Context.** DISPERSION (TS 23.288 6.10) tells where phones use the network most: at which places and on which slices, as data volume and as number of
messages. The NWDAF has the UPF's usage reports and the AMF's location reports already. Nothing counts a phone's messages.

**Decision.**

- Data Volume Dispersion Analytics (`DVDA`) as statistics, for UEs named by SUPI, one of them or several added up. Per cell; per slice if S-NSSAIs are
  given; per cell of an area (`tais`, `ncgis`) if that is given; both kinds if both are.
- `disperAmount` is the number of octets, both directions. Neither specification names a unit.
- The share is the amount divided by all data of these UEs in the period. From it come the class (fixed, camper, traveller; one UE only) and the rank
  (1 to 3). The limits are the operator's, on the NWDAF's screen (`dispersion`), or those of the request. 95 and 40 percent are the examples of 6.10.1;
  50 and 10 percent for the rank are our own choice.
- What was sent between two usage reports is divided among the cells by the time the UE was in each.
- `classCriters` give the threshold and also select: only places of the classes named are told.
- Refused with 400: transactions (`TDA`, `DVDA_AND_TDA`), percentile rank and `TOP_HEAVY`, any UE and groups, applications, other granularities than
  the cell, time slots of a given size, and predictions.
- NEF: a place or slice that the operator hides from AFs is left out, together with its amount. Before, the exact cell (`ueLoc`) would have gone out;
  there were no such results yet.

**Verified** on 2026-12-27. `NwdafDispersion.*`; `NefAnalytics.DispersionTellsNoHiddenPlaceOrSlice`; with the real NWDAF
`NwdafUeCommunicationE2e.UpfUsageReportsBecomeUeCommunicationStatistics` (per slice).

**Not done (disclosed).**

- The division by time is an estimate: a phone that moved and sent all its data in one of the cells is shown with data in both. The reporting period
  (10 s as shipped) limits the error.
- Usage is collected only for UEs of a subscription to DISPERSION, DN_PERFORMANCE or UE_COMMUNICATION, from then on. A single request finds nothing for
  others.
- Locations need the collection of the AMF's reports through the DCCF (ADR-0652), and are of NR cells only. Data sent at an unknown place is in the
  whole, so the shares of the places can add up to less than 100 percent.
- The UPF's report per session (ADR-0661) lacks the flows with a URR of their own, such as calls, found on 2026-12-27. They are missing here as in
  UE_COMMUNICATION and DN_PERFORMANCE until the UPF reports them (it does since ADR-0942).
- One time slot, that of the reports found. Per cell not tried with real NFs, nor with a simulated phone.

**Rejected alternatives.** To count the notifications of AMF and SMF as transactions: they are a part of the messages, and the share would be wrong
without anybody seeing it. A percentile among the UEs collected: they are not "all UEs served at the location".
