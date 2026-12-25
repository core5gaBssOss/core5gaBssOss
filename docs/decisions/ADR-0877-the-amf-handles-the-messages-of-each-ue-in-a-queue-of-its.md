## ADR-0877: The AMF handles the messages of each UE in a queue of its own

**Date:** 2026-12-24. **Status:** Accepted. Amends ADR-0095 and ADR-0666.

**Context.** One thread did all the work of a gNB association, and it waited for each answer of the AUSF, PCF, SMF and SMSF. The
SMF's answer for a new PDU session needs the PCF, the CHF and the UPF. While it was missing, no other UE of that gNB was
served. With one UE, a second session kept back the gNB's answer for the first one, so its downlink started late: 13 of 100
ping replies were lost in one run (ADR-0876).

**Decision.**

- The association's thread only receives, decodes and sorts. NG SETUP and the handover answers of a target gNB stay there.
- Each UE has a queue. Its messages are handled one after the other, those of different UEs at the same time, by
  `ngap_workers` threads (setting, 64) for the whole AMF.
- The request to the SMF for a new session runs beside the queue, on as many threads of its own. The gNB's answer for a session,
  and a NAS message for it, wait for that session. Everything else, such as a deregistration, waits for all sessions of the UE
  that are starting. Requests have their own threads so that a queue never waits for one that finds none.
- A UE that comes back keeps its queue while there is work in it, also on another gNB: it is found by the 5G-TMSI, or by the
  AMF-UE-NGAP-ID in a handover or path switch. So the end of the old connection is handled before the new one, as before.
- At 8192 unfinished messages of one gNB the AMF stops reading from it. SCTP's flow control does the rest.
- The UE context is changed in one step, because two sessions of a UE can now change it at the same time.

**Rejected alternatives.**

- Asynchronous SBI calls: every NGAP procedure would have to be cut into steps, which is much more change for the same effect.
- A thread per UE: 100,000 threads.
- Only the session requests beside the thread: authentication and policy calls would still hold up all UEs of a gNB.

**Not done (disclosed).**

- A UE that registers again with its SUCI gets a new queue. Work of its old connection can then run beside it.
- With `ngap_workers` calls waiting for slow NFs, further UEs wait. There is no limit per NF.
- The rate of registrations and sessions was not measured, before or after.

**Verified.** `AmfSlowSmf` in `tests/integration/test_amf_deregistration.cpp` (2), with an SMF that keeps back the answer for one
session: the UE's second session, the gNB's answer for it and the registration of another UE go on, and a deregistration ends
the session that is still starting. With the AMF of before, the second session waits and the test fails. 158 AMF, SMF, paging
and handover tests pass. With a UERANSIM phone: `lifecycle`, `idle-phone`, `slices`, `upfs`, `restarts` and `credentials`
`-in-containers.sh` pass, `credentials` with 287 of 287 pings.

**Update 2026-12-25.** A new 5G-TMSI led to the UE's queue only after the handler had returned, so after the REGISTRATION
ACCEPT had gone out. A UE that used it at once on another connection got a second queue: its messages were handled out of order,
and the AMF could release the new connection as the old one. The 5G-TMSI is now known before anything is sent. Found by
`AmfSmsRegistration.SmsStaysAllowedUntilAnUpdateDoesNotAskForIt`: it failed within 3 and within 25 runs before, and in none of
92 runs after.
