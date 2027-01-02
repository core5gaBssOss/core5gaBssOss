## ADR-1099: The MBSF plans the broadcasts of content providers and announces them

**Date:** 2027-01-02. **Status:** Accepted (point 3 of ADR-1024, the last part of step E of five that the user approved).

**Context.** A provider that wants a programme each evening had to ask for a group identity, make a session at the MB-SMF, take its tunnel to the MBSTF, start both at the right second and take all of it back. TS 26.502 gives this work to the MBSF.

**Decision.** A new function, `nfs/mbsf`, with both services of TS 29.580 V19: `Nmbsf_MBSUserService` (what the programme is) and `Nmbsf_MBSUserDataIngestSession` (when and how its data is sent, with subscriptions to what happens).

- **Time.** A broadcast has periods (`actPeriods`), a rule that repeats (`actPeriodsRepRule`), or neither: then it starts at once and lasts until it is deleted. `establish_before_seconds` before a period begins, the MBSF makes the session of the MB-SMF and that of the MBSTF. It starts them at the start and removes them at the end. After its last period the broadcast removes itself.
- **One identity** (TMGI) stays with a broadcast through all its periods. The MBSF gets it from the MB-SMF, makes it last longer in time, and gives it back at the end. A provider can bring its own. So phones can use the same description each evening.
- **Group addresses** come from a range of the operator (`first_group_address`, `group_addresses`), unless the provider brings one.
- **Failures.** What cannot start at once is refused with the cause of each part (`causes`). What fails later is told to the subscribers once and tried again each `retry_seconds`. A function that does not answer when a session must be removed is asked until it does. All of this is kept in Valkey, so a restart in the middle of a broadcast changes nothing.
- **A broadcast on the air** can change its quality and its area. Other changes of a part that is on the air are refused; they are free before its period.
- **Announcement.** The provider gets it in the answer (`PASSED_BACK`) and gives it to its phones itself. It names a session description (SDP, TS 26.517 6.2.2 and 7.2) that the MBSF serves.
- **Price.** The provider pays for each broadcast that goes on the air, in each period (rating group 32, `broadcast_charging`). With IEC a broadcast without credit does not start. TS 32.254 has no event for this, so the MBSF reports it as a notification of an API. The payer is the `afAppId` of the broadcast, or the one who asked for it. The data is charged as before by the MB-SMF (ADR-1097).

**Rejected alternatives.**

- *Make all sessions when the broadcast is planned.* A plan for a year would hold its quality at the PCF and its ports for a year.
- *A new identity for each period.* Phones would need a new announcement each time.
- *Charge the request and not the broadcast.* A daily programme for a year would cost the same as one evening.

**Limits.**

- Broadcast only. Multicast needs phones that join (left out of the approved list).
- No MBS AF and no announcement channel, so phones cannot ask the network for the announcement.
- Refused with a reason: the STREAMING mode, error correction, several sessions in one multiplex, services that only some may hear, areas of geographic kind, network sharing, RedCap settings and traffic marking.
- The NEF has no API for this yet (`3gpp-mbs-ud-ingest` and `3gpp-mbs-us` of TS 29.522), so a provider has to be inside the trusted domain, with a token of the NRF.
- Tested with scripted base stations, not with real phones.

**Verified.** `MbsfSchedule.*`, `MbsfAnnouncement.*` (the number of TS 26.517 6.2.2.2), `Mbsf.*` with a clock and other functions of the test (periods, restarts, failures, changes), and `Broadcast.AProviderPlansIt` with the real NRF, AMF, MB-SMF, UPF, MBSTF and MBSF: a provider plans a broadcast, pushes a file, and it comes out at two base stations. That test also found that an AF got no token for the two services, because their YAML names the scope only in its text; `gen_api_catalog.py` reads it there now (`SbiApiCatalog.*`).
