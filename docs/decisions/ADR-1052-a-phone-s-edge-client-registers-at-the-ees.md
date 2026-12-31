## ADR-1052: A phone's edge client registers at the EES

**Date:** 2026-12-31. **Status:** Accepted: first part of step 3 of ADR-1032, which the user approved on 2026-12-31.

**Context.** The EES could be asked for servers by any client, and did not know which applications a phone has. TS 23.558 8.4.2 lets the phone's Edge Enabler Client (EEC) register.

**Decision:** The EES serves `TS24558_Eees_EECRegistration.yaml` (register, replace, change, leave) as TS 24.558 V19.5.0 5.2.2 describes.

| Question | What the EES does |
|---|---|
| Is an application served | a registered server is open, is for this application client, is one of the servers it names, shares a way of moving with it and the EEC, and suffices its minimum needs |
| Needs that the server says nothing about, or that are no number | not fulfilled |
| Some applications are not served | registered; they are listed with `EAS_NOT_AVAILABLE` or `REQ_UNFULFILLED` |
| None is served | 404 `RESOURCE_NOT_FOUND` |
| `easSelReqInd` | one server for each application is in the answer |
| How long | as for servers: `registration_max_lifetime_seconds`; not renewed is gone |
| Must a client register before it looks for servers | when `ecs.profile.eecRegConf` is on, the same setting that the ECS tells the phones; else 403 `REGISTRATION_REQUIRED` |

Nothing is charged: TS 32.257 V19.0.0 names no event for it.

**Not done:**
- A context from another EES (`eecCntxId`) is not fetched; the client gets a new one. That is step 4 of ADR-1032.
- The phone is not followed. `ueMobilityReq` is left out of the answer, so that it is not promised.
- Bundles of servers, the geographical area of an application and `expectedSvcKPIs` are not looked at.
- The proof of the phone is the access token, as for a discovery.
- Subscriptions to changes of servers, and the information about what a phone wants to use, follow.

**Rejected alternatives.** *A setting of its own for the duty to register*: it could differ from what the ECS tells the phones. *404 when one of several applications has no server*: the first sentence of 5.2.2.2.2 can be read so, but then the list of unfulfilled applications in the same clause would never be used.

**Verified:** `EesClients.*` and `Ees.AClientRegistersBeforeItMayLookForServers` (`test_ees.cpp`), the latter with the real NRF, EES and CHF, 31 December 2026. Not tried: a phone's own client, containers.
