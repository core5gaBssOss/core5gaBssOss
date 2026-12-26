## ADR-0899: The NEF asks the AMFs how many UEs are in an area

**Date:** 2026-12-25. **Status:** Accepted. Reference point N51, step 8 of the N1 to N100 program.

**Context.** The AMF accepted subscriptions to the event "UEs in an area" and never reported anything. The NEF did not talk to the AMF
at all, and refused an application function (AF) that asked for this number.

**The procedures**, TS 29.522 clause 4.4.2 with TS 29.122 clause 4.4.2.2.3, and TS 29.518 clause 5.3.1 (UEs-In-Area-Report): one-time
report, periodic report, change, unsubscribe.

**Decision.**

- The AMF keeps the last known NR location of each registered UE. A new subscription to `UES_IN_AREA_REPORT` with `immediateFlag`
  gets the number of UEs in its tracking areas and NR cells in the answer. A one-time subscription ends with that.
- The AF uses the MonitoringEvent API (TS 29.122) with `NUMBER_OF_UES_IN_AN_AREA`. The NEF asks each AMF and adds the numbers up. An AMF
  that does not answer is missing in the sum, with a warning in the log; if none answers the AF gets 502 (TS 29.122 4.4.2.2.3).
- `maximumNumberOfReports` 1 gives one report in the answer (200). With `repPeriod` the NEF asks the AMFs again each period and
  notifies the AF. So it works with any AMF, and after a restart of an AMF it goes on.
- The NEF refuses what would give a wrong number: a filter it cannot apply, or an area it can only count in part.
- NEF setting `amf_base_urls`: the AMFs; empty means not offered.

**Verified** on 2026-12-25: 5 new unit tests, and one new integration test with the real NRF, UDR, UDM, AUSF, AMF and NEF, a test gNB
and a scripted AF: the number before and after a UE registers, another area, periodic reports that end with the last one, and one
of two AMFs missing.

**Not done (disclosed).**

- Only the last known location. The AMF does not page UEs to find the current one, so an idle UE counts where it was last seen.
- The AMF learns a location at registration, handover and path switch only. UEs in E-UTRA or non-3GPP access are not counted.
- A UE that disappears without deregistration is counted until the AMF deregisters it.
- Areas are lists of `tais` and `ncgis`. Geographic areas, civic addresses, E-UTRA cells and gNB identifiers are refused, and so are
  the filters for drones and for groups.
- The AMF does not report this event later or periodically by itself, and the UE identities are not in the answer.
- The AMFs are a setting. The NEF does not look them up at the NRF by tracking area.

**Rejected alternatives.** A periodic subscription at each AMF: the NEF would have to match reports of several AMFs in time. Through the
UDM: TS 29.522 names the AMF, and the UDM does not know areas.
