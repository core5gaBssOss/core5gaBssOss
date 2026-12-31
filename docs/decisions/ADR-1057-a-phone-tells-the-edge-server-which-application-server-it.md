## ADR-1057: A phone tells the edge server which application server it uses

**Date:** 2026-12-31. **Status:** Accepted. Last part of step 3 of ADR-1032.

**Context.** The EES did not know which server a phone chose. So it could not agree with the phone how an application moves later, and nobody used the common servers of groups that the ECS keeps (ADR-1045).

**Decision.** The EES serves `Eees_EASInformationProvisioning_Declare` (TS 24.558 5.7, `TS24558_Eees_EASInformationProvisioning.yaml`), in `nfs/ees/src/declarations.cpp`.

| `reqType` | The EES |
|---|---|
| none | remembers the server; without `selEasEndPoints` it answers with the server's profile |
| `ACR_SCENARIO_SELECTION_ANNOUNCEMENT` | remembers the ways of moving that the phone chose |
| `ACR_SCENARIO_SELECTION_REQUEST` | chooses those that the phone, the application, the EES (`svcContSupp` of its profile) and the server support |
| `EAS_SELECTION` with `appGrpId` | makes the server the common one of the group at the ECS. When the group has one already, the phone gets its address, and that of its EES when it is another one |

- What a registered client uses is kept with its registration, for the move of an application (step 4).
- Two phones of a group that are first at the same time get the same server: the ECS decides in one step.
- When the common server ends its registration, the EES takes the binding back within about ten seconds.
- **Charging:** none; TS 32.257 names no event for it.

**Not done.**

- An EES without an ECS answers 503 for a group. The announcements between EESs (`Eees_CommonEASAnnouncement`) are step 5.
- Bundles of servers are refused. A server that is not running is not started: 404.
- No notification of the chosen ways to the server, and no traffic influence. The text says "may" for both; they are steps 4 and 5.
- `casInfo`, `dnais`, `svcArea`, `assEesEndPoints`, `eesId` and `eesEndPnts` are taken and not used.

**Rejected alternative.** *To look for the common server first and then store one*: two requests, and two phones could each become first.

**Verified:** `EesDeclarations.*`; with the real programs `Ees.AClientTellsWhichServerItUses` and `Ecs.AGroupHasOneServerWhoeverChoosesFirst`.
