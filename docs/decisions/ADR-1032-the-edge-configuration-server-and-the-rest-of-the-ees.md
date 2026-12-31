## ADR-1032: The Edge Configuration Server and the rest of the EES, procedures

**Date:** 2026-12-31. **Status:** Accepted: the user approved the five steps on 2026-12-31. Step 1 is built; step 2 but for one API (ADR-1045).
Point 1 of ADR-1024, first part. Builds on ADR-0927 (the EES).

**Step 1, built.** `nfs/ecs` serves the three APIs of step 1, and `nfs/ees` registers itself there when `ecs.enabled` is set.

| Question | What the ECS does |
|---|---|
| Which EES fits | its area has the phone, it has a server one of the applications needs, its provider, satellite and ways of moving an application fit, and the server is open to the phone's network |
| Where the phone is | what the request says, else what the ECS follows already, else one report of the NEF (`3gpp-monitoring-event`); unknown: servers of every area are named |
| How the phone gets there | the data network (DNN, slice) in the setting `edge_data_networks`, found by the DNN or the access point (DNAI) of the EES |
| Who is told | a subscriber, when the answer for it is another one: a server came, changed or went, or the phone moved. That all servers are gone cannot be told, the file asks for at least one |
| An EES that comes again without its old registration | the new one takes the place of the old one; an `eesId` of another caller is refused |

- **Nothing is charged at the ECS.** TS 32.257 V19.0.0 names services of the EES only. The product "Edge near you" is paid at the EES, which
  the phone finds through the ECS.
- **As shipped** `ecs.enabled` of the EES is off, as its charging is.
- **`eec-srv-cont-supp` and `serving-mno-info`** are objects in the query of `TS29558_Eecs_TargetEESDiscovery.yaml` without a style.
  OpenAPI then makes each member a parameter (`srvContSupp`, `acrScenarios`, `mcc`, `mnc`), and the ECS reads them so.

**Not in step 1:** the key of the SIM as the phone's proof (a token of the NRF or of CAPIF is needed), a token of the ECS for the EES
(TS 33.558 6.2), groups, bundles, tunnels, load, the trigger to a phone without an address, and test notifications. A request with one of the first
that the ECS reads is refused with its name. Areas in coordinates or addresses are passed on, not compared. A notification that is not taken is
tried again each minute. One copy of the ECS runs: it reads its state at the start.

**Verified** (2026-12-31): the 9 tests of `tests/integration/test_ecs.cpp`, 5 of them with the real NRF, ECS and EES and a simulated NEF and phone,
and the 11 of `test_ees.cpp`. Not tried: the real NEF behind the ECS, containers, Kubernetes.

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
