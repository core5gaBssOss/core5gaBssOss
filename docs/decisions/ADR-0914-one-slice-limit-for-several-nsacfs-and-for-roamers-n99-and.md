## ADR-0914: One slice limit for several NSACFs, and for roamers: N99 and N97

**Date:** 2026-12-26. **Status:** Accepted. Reference points N99 and N97, step 8 of the N1 to N100 program.

**Context.** The NSACF admits UEs and PDU sessions up to a slice's maximum. We had one NSACF for the whole network. A large network has
several, one per service area, and the maximum counts for all of them together. A roamer uses a slice of the home network, and that
network says how many of its customers may use it elsewhere.

**The procedures**, TS 23.501 clauses 5.15.11.1.2, 5.15.11.2.2 and 5.15.11.3, TS 23.502 clauses 4.2.11.2a, 4.2.11.4a, 4.2.11.5 and
4.2.11.6, TS 29.536 clauses 5.2.2.2.5, 5.2.2.4.5, 5.2.2.5 and 5.2.2.6 (`TS29536_Nnsacf_NSAC.yaml`,
`TS29536_Nnsacf_SliceEventExposure.yaml`).

**Decision.**

- One NSACF is the primary. It has the slice's maximum and hands out shares of it. Each other NSACF starts with a share of 0 and admits by
  itself within its share, without a question to the primary. When the share is used up, it asks, and gets a larger one or a refusal.
- The sum of all shares and of the primary's own entries never exceeds the maximum. If the primary does not answer, an NSACF admits only
  what its share still allows.
- The primary keeps a part of the UEs (`reserved_percent`) back for those that move between areas. It keeps the entry of such a UE itself.
- When a slice gets full, the primary asks the NSACFs for their counts and takes unused parts back (`LocalNumberUpdate`). It counts again
  after that, because the NSACF may have admitted others in between.
- A primary that starts again does not know its shares. It asks every NSACF of its areas first, and gives nothing before. The shares of an
  NSACF that is not at the NRF for three rounds are free again.
- For roamers, the visited network's NSACF counts per home network and slice, apart from its own customers. The limit comes from the home
  network's NSACF: once (`QuotaUpdate`), or again each time it is used up when the mode is VPLMN with HPLMN assistance. The home network
  gives each partner at most what its agreement in `roaming_partners` says.
- The NSACF registers its services, its capabilities and its service area at the NRF. Before, its profile had only an address.
- Corrected: the list of refusals (`acuFailureList`) is a map with the SUPI as its key. Our NSACF sent an array, and our AMF and SMF read
  only an array. Between our own functions it worked; a refusal by another vendor's NSACF had no effect, and the slice's limit neither.

**Verified** on 2026-12-26.

- `NsacfHierarchy.*` (7) and `NsacfRoaming.*` (3): shares, reserve, restart of the primary, an NSACF that is gone, agreements, settings.
- `NsacfHierarchyEndToEnd.*` (2), with a real NRF and two or three real NSACFs, also with the thread checker: two areas never admit more
  than the 10 UEs and 20 sessions of the slice, also after a restart of the primary; roamers stop at the quota and at the agreement.
- `AmfSliceAdmission.APhoneWhoseSliceIsFullIsRejected` and `SmfInvalidParams.ASessionOnASliceThatIsFullIsRefused`: the AMF and the SMF
  obey a refusal in the form of the specification.

**Not done (disclosed).**

- Control by thresholds (the other method of clause 5.15.11.1.2) and the counting of EPS sessions.
- Our AMF and SMF do not send `ueRegInd`, `plmnId`, `servingPlmnId` or `nsacMode` yet, because we have no roaming with a visited SMF
  (N16). In the tests the test program sends them. A UE that moves between areas therefore counts in both until it leaves the first.
- Counts and shares are in memory. A visited NSACF that starts again gets its old quota, and counts from 0.
- A home NSACF that starts again does not know what it gave its partners. It gives again up to the agreement, and never more to one
  partner than that. `LocalNumberUpdate` to a partner is not sent: a partner's quota is never lowered.
- Reports about a slice (NEF, NWDAF) and early admission control see the counts of one NSACF only, not the network's.
- An NSACF asks the primary for one UE at a time, and other requests for a full slice wait for that answer (at most 3 seconds each).
- The primary is found by its address in the settings, not at the NRF.
- With a partner, the messages go to the address in `nsacf_base_url`. The way through the SEPPs (N32) was not tried.

**Rejected alternatives.**

- Every NSACF asks the primary for every UE: simple and exact, but each registration waits for a second function, and none succeeds
  without it.
- Fixed shares per area in the settings: one area refuses while another has room.
- A common store of all NSACFs: not the interface of the specification, and no way to work with another vendor's NSACF.
