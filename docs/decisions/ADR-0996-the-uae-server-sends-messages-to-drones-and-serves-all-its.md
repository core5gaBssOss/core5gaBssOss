## ADR-0996: The UAE server sends messages to drones and serves all its APIs

**Date:** 2026-12-30. **Status:** Accepted. Goes into v0.5.0.

**Context.** Five of the eight APIs of TS 29.257 were missing, because each ends at the drone and nothing could be sent
to one (ADR-0972, ADR-0973). The user approved the procedures below and two choices on 2026-12-30.

**Decision:** `nfs/uae` serves all APIs of TS 29.257 V19.5.0 and the messages of TS 24.257 V19.4.0 that they need.

| API | Procedures of TS 23.255 |
|---|---|
| C2OperationModeManagement | 7.4.2: modes and switching policy to the drone, its choice and each switch to the USS, which may refuse |
| ChangeUSSManagement | 7.6.2: policy, change by the USS, by the drone, and by the server when a drone leaves the area of its USS |
| DAASupport | 7.7.2: policy, warnings from the USS to the drone and from the drone to the USS |
| FlightPathMonitoring | 7.9.2: configuration, reports of the drone with its place |
| NTZManagement | 7.11.2: no-transmit zones to every drone, entry and exit seen by the drone or by the server |

- **How a message gets to a drone.** The drone listens as well. The server calls the address the drone registered from, on
  one port for all (`drone_messages.port`), with TLS 1.3 and the same SIM key as in the other direction
  (`app_keys::PhoneCaller`). A server that only has a certificate is not a drone. Each drone gets its messages in order;
  a slow one does not hold up the others.
- **Policies** are in Valkey with their owner and the drones that do not have them yet. A drone that registers later gets
  them then; the USS is told `SUCCESSFUL` when the last one has them.
- **C2.** The name of the element that no XML document can have is `policy-of-C2-switching` (the user's choice). One
  configuration for each drone: another USS gets `c2OpConfirmed: false`. The server decides by the mode in use and the
  order of the allowed switches; direct is no choice when drone and controller are not known to be near each other. No
  answer of the USS is a no.
- **Following drones** (`follow_registered_drones`, off): the server subscribes to the place of each registered drone.
  Then it tells a drone to stop transmitting in a zone, triggers the change of USS, and passes a drone's messages to those
  near it (TS 24.257 6.2 and 6.9).
- **Price.** Each request can be charged (`exposure_charging`, as at the NEF, ADR-0897). That code moved from `nfs/nef`
  to `libs/exposure-charging`.

**What the specifications leave open or have wrong.**

- Elements that TS 24.257 types as a string and TS 29.257 as an object carry the JSON of TS 29.257.
- Text and schema of TS 24.257 write some names differently (`acknowlegement`, upper and lower case). Names are read
  ignoring case, and both spellings are read. The zones are nested as in the text of 7.3.2.
- `List-of-USS-DNAI(s)` is no XML name, so the DNAIs are not sent. TS 29.257 has no authorization token for a
  change of USS; that element is empty.
- TS 29.257 names the callback of the zones both `monConfig` and `ntzConfig`; the server uses `ntzConfig`, the name in the
  data. Its PATCH of a flight path types `qosParams` differently from the resource: 400, use PUT. Its notification about
  a zone cannot say which drone it is about.
- TS 33.535 describes AKMA with the phone as the client only. Here the phone is also a TLS server with that key.
- TS 32.254 describes the SCEF, NEF and CCF only: the charging requests of this server say `NEF`, with its own name.

**Limits.** Zones are polygons with a time window; other shapes, `ldgsArea`, `c2ServiceArea` and `c2DirectAvailRepReqs`
are refused with 400. A C2 switch reaches the drone in the answer to its report only. A registered drone that did not take a
message gets it again at its next registration, not before. The server does not watch the validity times of
policies. Places are those of cells, so a zone smaller than a cell is not seen by the server. The report of flight route
information (TS 24.257 6.11) is not there: its coordinate type holds one number. SEAL is not used; places come from the
NEF. All drones need one port, which a carrier-grade NAT in between would block.

**Rejected alternatives.** *An own URI from each drone:* TS 24.257 has no element for it. *A connection that the drone
keeps open:* the specification makes both sides servers. *Retrying a silent drone:* its registration ends anyway, and
warnings are old after seconds.

**Verified:** `uae_tests` 26 (6 with two simulated drones that hold a SIM key, `UaeServer.EachRequestIsCharged` with a
stand-in for the CHF), `nef_charging_integration_tests` 8, `capif_integration_tests` 19, `ddnmf_tests` 14, `ees_tests`
11, `vae_tests` 3, `conformance_tests` 953: all passed on 2026-12-30.
Not verified: a real drone, a real USS, and a phone behind NAT.
