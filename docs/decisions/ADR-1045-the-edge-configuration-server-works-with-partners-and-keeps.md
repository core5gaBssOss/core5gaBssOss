## ADR-1045: The edge configuration server works with partners and keeps one common server per group

**Date:** 2026-12-31. **Status:** Accepted: step 2 of the procedures that the user approved in ADR-1032 on 2026-12-31.

**Context.** After step 1 the ECS knows only the edge sites that register with it. A phone in the network of another operator, or one whose application runs only at another provider, got no answer. Phones of one group could also end at different servers.

**Decision:** `nfs/ecs` gets three more APIs of TS 29.558 V19.8.0.

| Procedure (TS 23.558) | API | What the ECS does |
|---|---|---|
| A partner asks or subscribes (8.17.2.4) | `eecs-esp` | answers with the edge sites that the agreement shares, and tells a subscriber when they change |
| Our phone needs a partner's site (8.17.2.4) | `eecs-esp`, as client | asks each partner that can have one, only when no site here serves the phone |
| Which partner is there (8.17.2.3) | `eecs-ecsdiscovery` | names the partners of the setting that serve the network and have the application |
| One common server for a group (8.20.2.2 to 8.20.2.5) | `eecs-eim` | keeps the first server that an EES stores for a group and application; a second one is refused with the first (`EXISTING_COMMON_EAS`) |

- **The agreement is the setting `partners`**, typed on the operator screen: address, who calls, name of the federation, which providers it may see, its networks and applications. A caller without one is refused.
- **A partner's question is not passed on** to other partners, so that no question goes round in a circle.
- **A common server** goes when the EES that stored it takes it away or is no longer registered. Two are for different data networks only when both say theirs.
- **Nothing is charged at the ECS**, as in ADR-1032.

**Not done:**
- `TS29558_Eecs_ACREvents`, the last file of step 2: TS 23.558 8.8.3.11 has the ECS learn an overload from the edge load analytics of an ADAES (`TS29549_SS_ADAE_EdgeLoadAnalytics`), and there is no ADAES here. It comes with point 1 of ADR-1024. An overload is not guessed from other figures.
- The EES does not use the common server yet; that is step 3.
- An answer of a partner is not kept: the partner is asked each time, up to 2 s each and one after the other. A subscriber (phone) is told of the sites here only, not of a partner's.
- Notifications of `eecs-ecsdiscovery`: a request with `notifUri` is refused. Groups in a partner's request (`appGrpProf`, `appGrpId`) and bundles are refused with their name.
- A token of another operator's NRF is asked for when `nrf_base_url` is set; the way through two SEPPs was not tried.

**Rejected alternatives.** *Asking partners for every phone*: slower, and it tells a partner about phones it does not serve. *A directory of ECSs*: TS 23.558 8.17.2.2 has no API file (ADR-1032).

**Verified:** `Ecs.*` and `EcsPartners.*` in `ecs_tests` (real TLS servers, real Valkey), 31 December 2026. Not tried: two operators through their SEPPs, and a real edge enabler client.
