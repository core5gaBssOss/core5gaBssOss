## ADR-1056: A phone hears of changes of the edge servers it can use

**Date:** 2026-12-31. **Status:** Accepted. Second part of step 3 of ADR-1032.

**Context.** A phone's edge client could ask the EES which application servers it can use (ADR-0927) and register (ADR-1052), but had to ask again to learn of a change.

**Decision.** The EES serves the subscriptions of `Eees_EASDiscovery` (TS 24.558 5.3.2.3 to 5.3.2.6, `TS24558_Eees_EASDiscovery.yaml`), in `nfs/ees/src/watches.cpp`.

| Event | The phone is told |
|---|---|
| `EAS_AVAILABILITY_CHANGE` | of all servers it can use now, when a server comes, goes, is disabled or has a new address, or when the phone enters or leaves a server's service area |
| `EAS_DYNAMIC_INFO_CHANGE` | of a server whose status, features, address, schedule, area, KPIs, applications or service continuity changed; `easDynInfoFilter` names servers and parts |

- **Its place** comes from the NEF, as at the ECS: once when it subscribes, then the NEF reports each change. The question to the NEF moved from the ECS into `libs/ue-tracking` (`Locator`).
- **A place that is not known:** a server with a service area is not told, one without is.
- **A subscription ends** at the time that the answer has, after a day at most (`subscription_max_lifetime_seconds`). It outlives a restart.
- **A notification that is not taken** is sent again within a minute, with the servers of then.
- **Charging:** none. TS 32.257 5.2.4.2.3 charges the discovery request. What the phone is told can be a parameter of a price like any other (ADR-1044).

**Not done.**

- All servers gone: the YAML has no notification without a server, so it is only remembered.
- `eecTriggerRequest` (feature EdgeApp_2) and `easEndPoint` of a filter, which the YAML does not explain, are refused. `easIntTrigSup` starts no server, which the text allows.
- `easDesc`: an EASProfile has no description that could change.
- The test notification and WebSocket delivery: their features are not negotiated.
- Edge load analytics need an ADAES, which is not part of this core.
- A phone without `ueId` is not located, and geographical service areas are not looked at.

**Rejected alternatives.** *Asking the NEF for the place at each change of a server*: a request for each phone and change. *Telling a phone whose place is not known of every server*: 5.3.2.4.2 forbids a server outside its area.

**Verified:** `EesWatches.*` and `Ees.ASubscriberIsToldWhenServersComeAndGoAndWhenItMoves` with the real program, a real CHF and Valkey, and a scripted NEF and phone. The ECS and the enablers that use the same code pass their tests as before (`Ecs.*`, `Uae*`, `Vae*`).

**Correction (ADR-1064):** until then the place of a real phone never came from the NEF, because the UDM did not ask the AMF. The tests here use a scripted NEF.
