## ADR-1059: An application moves to another edge site while it is used

**Date:** 2026-12-31. **Status:** Accepted. Second part of step 4 of ADR-1032.

**Context.** A phone that moved found its next edge site (ADR-1032 step 1, ADR-1056), but nobody told the application server to hand over its data, and the phone did not hear when that was done.

**Decision.** The EES serves four more APIs, in `nfs/ees/src/moves.cpp`.

| API | Who calls | What happens |
|---|---|---|
| `Eees_AppContextRelocation_Initiate` (TS 24.558 5.5.2.3) | the phone | the server where the application is gets "start" with the address of the next one, or "stop" when the phone cancels. The context of the phone goes to the next EES (ADR-1058) |
| `Eees_AppContextRelocation_Determine` (TS 24.558 5.5.2.2) | the phone | the EES finds the next site itself (TS 23.558 8.8.2.5): the ECS names the sites where the phone is (`Eecs_TargetEESDiscovery`), the first one with such a server gives it. The phone gets the address, the server gets "start", the context goes along. Without a next server the phone hears that the move failed |
| `Eees_AppContextRelocation_SelectedTargetEAS_Declare` (TS 29.558 5.9.2.2) | the server | the phone gets the address of the next server |
| `Eees_ACRStatusUpdate` (TS 29.558 5.12) | the server | the phone hears how the move ended, with its registration at the next EES. A server also gives its subscriptions a new address |
| `Eees_ACREvents` (TS 24.558 5.4) and `Eees_ACRManagementEvent` (TS 29.558 5.8) | the phone; the server | they subscribe to these news |

- **A server is told only of itself**: its subscription and its registration have the same owner. `ACR_SELECTION` tells it the ways of moving that a phone chose (ADR-1057).
- **An event that this EES can't tell** (route changes, leaving the area) is named in `failEventReports`, as the file defines.
- **Charging** by TS 32.257 table 5.2.4.1.2-1: a move, the report of its end and the subscription of a server, each with a rating group on the operator screen. The provider of the application pays.
- **With `mode` IEC, a service without a rating group is not asked for first**; it is reported after it. So existing settings stay valid.

**Not done.**

- `Eees_EELManagedACR` and `Eees_ACRParameterInformation`. The EES moves an application only when it is asked; it does not see by itself that a phone leaves.
- For the next server the EES looks at other sites, not at a second server of its own. It asks only sites that are in its setting `peer_ees`.
- No route is changed in the network (`routeReq`); the text says "may". That is step 5.
- Bundles of servers, several phones in one request, changes of a running move and predicted places are refused (features EdgeApp_2 and EdgeApp_3).
- A notification that is not taken is lost. The server's data goes from server to server; the network does not see it.
- A server in the cloud (CAS) and its enabler (CES) as targets were not tried.

**Rejected alternative.** *To wait for the next EES before the phone gets its answer*: TS 23.558 answers first, and the move would wait for a peer that is away.

**Verified:** `EesMoves.WhoIsTold`; with the real program, a real CHF and Valkey `Ees.AnApplicationMovesToAnotherSiteWhileItIsUsed` (five charges, to the cent) and `Ees.TheServerFindsTheNextSiteForAPhone`. The phone, the ECS and the second EES are scripted. Two real EES were not tried against each other.
