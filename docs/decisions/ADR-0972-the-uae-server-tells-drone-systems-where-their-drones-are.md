## ADR-0972: The UAE server tells drone systems where their drones are and which are near

**Date:** 2026-12-29. **Status:** Accepted. Goes into v0.5.0.

**Context.** ADR-0541 has the UAE server (TS 23.255, TS 29.257) as the step after the drone authentication
(ADR-0971). TS 29.257 V19.8.0 has eight APIs. Two of them only need to know where drones are and whether they
are connected, which our NEF can tell: `UAE_RealtimeUAVStatus` (TS 23.255 V19.5.0 7.5, TS 29.257 5.3) and
`UAE_UAVDynamicInfo` (7.8, 5.6). TS 23.255 takes both facts from the SEAL servers of TS 23.434, which this
project does not have.

**Decision:** A new NF, `nfs/uae`, serves these two APIs, with types generated from the YAMLs.

- For each drone in a subscription it subscribes at the NEF (`3gpp-monitoring-event`, TS 29.122) for its
  location, the loss of its connection and its reachability. One set of three, however many ask for the drone;
  it ends with the last who asks.
- A report of the NEF becomes a notification to `{notificationUri}/uav-status`, with the last known place and
  connection event.
- For the drones near a host it takes all drones it follows, within the range the drone system gives, the
  nearest first. The YAML gives no unit of `range` and `nearbyUavDist`; they are read as metres. The
  same drones at the same places are told once.
- The NEF names the cell of a drone, without coordinates. The operator gives the coordinates of the cells
  (`cells`); an area in the report is used where there is one.
- A drone named by its CAA-level ID alone needs its GPSI in the setting `uav_ids`; else the request gets 400.
- Subscriptions and the last known state are in Valkey, so a restart loses neither. Every 5 s it asks the NEF for
  what is missing.
- A new status subscription is answered with 200, as the YAML has it; the text of TS 29.257 5.3.2.2.2 says 201.
- It registers as an AF: TS 29.510 has no NF type for it.

**Limits.** Six of the eight APIs are missing: C2 operation mode, change of USS, detect and avoid, flight path
monitoring, no-transmit zones, flight routes. There is no link to the UAE client on the drone (TS 24.257).

- Two drones in one cell are at distance 0, and a distance is as exact as the cells are small. This is **not** a
  means of collision avoidance.
- Only drones that this server follows can be near; one that nobody asks for is not seen. Drones of other UAE
  servers are not asked for.
- That all drones have left the range cannot be told: `uavsInfo` needs at least one.
- `rangeInfo` alone, words in place of a number, is refused with 400.
- The NEF answers 201 even when the UDM did not take its subscription; the drone is then not reported. After a
  loss of the NEF's own state, too, nothing is asked for again until the subscription expires.
- `max_uavs_per_subscription` and the settings above are the operator's, not of the specification.
- One instance only: the subscriptions are read from Valkey at the start.

**Rejected alternatives.** *Coordinates from our GMLC:* its position request answers 501 without a source of
positions; coordinates would have to be made up. *Asking the AMF or the UDM:* only
application functions the operator trusts may do that (TS 23.501 6.2.10), and this server can be a third party's. *A SEAL location server first:* a
subsystem of its own (ADR-0544); it can take the NEF's place in `tracker.cpp` later.

**Verified:** `uae_tests` 8 of 8, through the real NRF, NEF and UAE server with OAuth2 over mTLS, a scripted UDM and
a scripted drone system: places and a lost connection are told, only near drones are told and only once, the
subscriptions and places outlast a restart, wrong requests and callers are refused. The first run found a crash
at shutdown (a worker used the tracker after its end), which is corrected. Not verified: real drones, the whole
way from a phone or gNB to the notice, Helm and Compose beyond their syntax, the operator screens in a browser.

**Update 2026-12-30:** ADR-0996 brings the five APIs that were missing.
