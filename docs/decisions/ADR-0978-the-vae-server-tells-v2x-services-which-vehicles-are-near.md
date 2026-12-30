## ADR-0978: The VAE server tells V2X services which vehicles are near and where a service is offered

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** ADR-0542 has the VAE server (TS 23.286, TS 29.486) as the step after V2X in the core (ADR-0976).
TS 29.486 V19.5.0 has twelve APIs. Most of them only pass something on to the vehicles, over V1-AE
(TS 24.486), which we do not have. Two can be answered with what the core and the operator know:
`VAE_HDMapDynamicInfo` (TS 23.286 V19.1.0 9.16, TS 29.486 5.7) and `VAE_ServiceContinuity` (9.10.3, 5.6).

**Decision:** A new NF, `nfs/vae`, serves these two APIs, with types generated from the YAMLs. This changes the
order of ADR-0542, which begins with the application requirements: their result goes to the vehicles.

- A V2X service subscribes for the V2X UEs within a range of one of its own. It is told their IDs, places and
  distances in metres, the nearest first. The same UEs at the same places are told once.
- The places are those of the NEF's monitoring events (TS 29.122), as for drones (ADR-0972). TS 23.286 takes them
  from the SEAL location server and from other VAE servers. The code for this moved from `nfs/uae` to a library,
  `libs/ue-tracking`, that both servers link.
- The NEF is asked for UEs, not for areas. So while there is a subscription, all V2X UEs of the setting `v2x_ues`
  are followed (V2X UE ID and GPSI). A UE that is not in it gets 403.
- The setting `service_areas` says which V2X services are offered in which area (GEO ID). A service that is not
  offered there, and an area that is not known, are answered with 404.
- Subscriptions and last known places are in Valkey. It registers as an AF: TS 29.510 has no NF type for it.

**Limits.** Ten of the twelve APIs are missing, and so is every link to a vehicle.

- Two vehicles in one cell are at distance 0; a distance is as exact as the cells are small. This is **not** a means
  of collision avoidance.
- That all vehicles have left the range cannot be told: `nearbyUeInfo` needs at least one.
- Following all configured UEs costs three subscriptions at the NEF for each; no load test was made.
- One instance only: the subscriptions are read from Valkey at the start.
- `VAE_VRUZoneManagement` could be built from the same places, but its notification `EnterLeaveNotif` does not say
  whether a UE entered the zone or left it. It protects people on the road, so we do not guess: an open question.

**Rejected alternatives.** *A copy of the UAE server's tracker:* the same errors would need to be corrected twice.
*One server for drones and vehicles:* two specifications with their own consumers and settings.
*The areas from the AMF's or the MBS service areas:* TS 29.486 does not say what a GEO ID is, only that it is one.

**Verified:** `vae_tests` 3 of 3, through the real NRF, NEF and VAE server with OAuth2 over mTLS, a scripted UDM and a
scripted V2X service: a near vehicle is told with its distance, a far one is not, subscriptions and places outlast a
restart, wrong requests and callers are refused. `uae_tests` 15 of 15 after the move to `libs/ue-tracking`. Not
verified: real vehicles, Helm and Compose beyond their syntax, the operator screens in a browser.

**Update 2026-12-30:** ADR-0997 brings eight more APIs. The distribution of files and the zones for vulnerable road users stay out.
