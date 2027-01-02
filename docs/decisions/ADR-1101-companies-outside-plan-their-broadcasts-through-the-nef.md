## ADR-1101: Companies outside plan their broadcasts through the NEF

**Date:** 2027-01-02. **Status:** Accepted (point 3 of ADR-1024; it closes a limit of ADR-1099).

**Context.** Only a provider inside the network could plan broadcasts at the MBSF (ADR-1099). Television companies and newspapers are outside, and may talk only to the NEF.

**Decision.** The NEF offers `3gpp-mbs-us` and `3gpp-mbs-ud-ingest` (TS 29.522 V19.8.0 4.4.29.5, 4.4.29.6, 5.26, 5.27), with all their operations, and an MBSF does the work (`nfs/nef/src/mbs_broadcasts.cpp`).

- **Each company sees only its own** services, sessions and subscriptions. For the MBSF all of them come from the NEF, so the NEF keeps what belongs to whom.
- **Nobody pays for another.** The `afAppId` of a part says who pays. The NEF takes it only when the caller may act as it (`application_functions`), and puts it in when the company did not name it. As everywhere in the NEF, nothing is checked while that list is empty.
- **News** go to an address of the NEF, which passes them on to the company.
- **A restart** of the NEF changes nothing: with `redis_url` it keeps these records, and its own ID at the NRF, because the MBSF gives a broadcast only to the function that made it. Compose and Helm set it. Without it (as shipped in `config/nef.json`) a company loses its planned broadcasts at a restart, and the NEF says so when it starts.

**Rejected alternative.** *Keep them in memory as the other APIs of the NEF do.* A broadcast can be planned for a year; nobody could stop it after a restart.

**Limits.**

- Several NEFs with one `state_name` are not possible; each needs its own.
- The feature MBSPatchEnh is not offered, and an area as a map shape is refused, as by the MBSF.
- The address for files (`objIngUri`) and that of the session description are those of the MBSTF and the MBSF: the operator has to make them reachable for the company and its phones.
- MBS group message delivery (4.4.29.7) is not part of this decision; it came with ADR-1103.

**Verified.** `NefBroadcasts.*` with an MBSF of the test, and `Broadcast.ACompanyOutsidePlansIt` with the real NRF, MB-SMF, MBSF and NEF: a broadcast is planned for an hour later, the NEF starts again, and the company still finds, and then removes, it. That test found that the NEF had a new ID after each start.
