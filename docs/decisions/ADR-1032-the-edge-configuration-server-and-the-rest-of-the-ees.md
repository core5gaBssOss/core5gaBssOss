## ADR-1032: The Edge Configuration Server and the rest of the EES, procedures

**Date:** 2026-12-31. **Status:** Proposed. The list of procedures waits for the user's yes (guardrail 2); no code yet.
Point 1 of ADR-1024, first part. Builds on ADR-0927 (the EES).

**Context.** A phone has to know its Edge Enabler Server (EES) today, because there is no Edge Configuration Server (ECS), and the EES has 2
of its 19 APIs. The rules are in TS 23.558 V19.10.0, the APIs in TS 29.558 and TS 24.558.

**Proposed: a new function `nfs/ecs`.**

| Step | Procedure (TS 23.558) | API file |
|---|---|---|
| 1 | EES registers, renews, leaves; gone when it does not renew (8.4.4.2.2 to 8.4.4.2.4) | `TS29558_Eecs_EESRegistration` |
| 1 | A phone asks for its EES, by place, application, provider (8.3.3.2.2) | `TS24558_Eecs_ServiceProvisioning` |
| 1 | A phone subscribes and is told of changes (8.3.3.2.3) | `TS24558_Eecs_ServiceProvisioning` |
| 1 | An EES asks for the EES of another place (8.8.3.3) | `TS29558_Eecs_TargetEESDiscovery` |
| 2 | Another operator's ECS asks or subscribes (8.17.2.4) | `TS29558_Eecs_ECSServiceProvisioning` |
| 2 | An ECS looks for a partner ECS (8.17.2.3) | `TS29558_Eecs_ECSDiscovery` |
| 2 | One common server for a group of phones (8.20.2.2 to 8.20.2.5) | `TS29558_Eecs_EASInfoManagement` |
| 2 | An EES is told that an edge site is overloaded (8.8.3.11) | `TS29558_Eecs_ACREvents` |

**Proposed: the EES, after step 1.**

| Step | Procedure (TS 23.558) | API files |
|---|---|---|
| 3 | The phone's client registers (8.4.2); subscribes to servers (8.5.2.3); tells what it wants to use (8.15) | `TS24558_Eees_EECRegistration`, `_EASDiscovery`, `_EASInformationProvisioning` |
| 4 | An application moves to another edge site while in use (8.8), with the client's context (8.9) | `TS24558_Eees_AppContextRelocation`, `_ACREvents`; `TS29558_Eees_ACRManagementEvent`, `_ACRStatusUpdate`, `_ACRParameterInformation`, `_EELManagedACR`, `_EECContextRelocation`, `Ecas_SelectedEES` |
| 5 | A server asks for the phone's place, identifier, quality and route, and who uses which application (8.6) | `TS29558_Eees_UELocation`, `_UEIdentifier`, `_SessionWithQoS`, `_TrafficInfluenceEAS`, `_AppClientInformation`, `_CommonEASAnnouncement` |

**Rules for all steps.**

- Types come from the files, state is in Valkey and settings are on the operator screens.
- The EES gets place, quality and route from the NEF, not from other functions.
- Each step ends with tests of the real programs, a product and its test cases.
- What the ECS could be paid for is looked up in TS 32.257 before it is charged.

**Can't be built from the files.**

- An ECS that registers itself at a directory of ECSs (8.17.2.2): TS 23.558 has the procedure, but there is no API file for it. Partner ECSs
  are configured on the operator screen instead.
- The APIs between client and application inside the phone (EDGE-5, 8.14): no file, and nothing in the network.

**Rejected alternatives.**

- *The ECS inside the EES.* One ECS serves many EESs, also of other providers, and each function is a program of its own.
- *All 25 APIs in one step.* One function or subsystem at a time, so that each can be reviewed.
