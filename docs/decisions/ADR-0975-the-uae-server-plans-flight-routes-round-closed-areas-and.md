## ADR-0975: The UAE server plans flight routes round closed areas and within good coverage

**Date:** 2026-12-29. **Status:** Accepted. Goes into v0.5.0.

**Context.** TS 23.255 V19.5.0 7.10 lets a drone system ask the UAE server for a flight route: start, end, their
times, the least radio quality, optionally an availability. The server plans with what it was given (closed areas,
coverage), then asks the NWDAF through the NEF for the QoS sustainability along the way. The API is
`UAE_FlightRouteSupport` (TS 29.257 V19.8.0 6.7). It needs no message to the drone.

**Decision:** `nfs/uae` serves `POST /uae-frs/v1/fr-request`.

- `flight_routes` in `config/uae.json`, also on the operator screen, holds the closed areas and, for each cell, its
  place, radius, RSRP, RSRQ, packet loss and availability from the operator's radio planning.
- The wanted least quality is read as: at least the lower RSRP and RSRQ thresholds, at most the upper packet loss.
  A cell without a value for something asked is not used.
- The way is the shortest that a grid search (A*) finds, then straightened. It keeps out of the closed areas exactly;
  the coverage is checked at a quarter of `step_metres`.
- The speed is even. A way that needs more than `top_speed_metres_per_second` is refused.
- The API defines no error for "there is no such route"; it is a 403 with the reason in `detail`, without a `cause`.
- Without `coverage`, which is the shipped setting, every request is refused: no route is given that nobody checked.

**Limits.** **The NWDAF is not asked (step 3 of 7.10.2.1).** Its QoS sustainability here knows the throughput of
simulated cells and only as subscriptions; the request is about RSRP, RSRQ and loss. The quality is therefore the
planned one, not the measured or predicted one. Other drones' routes, terrain, buildings, wind and heights are not
looked at, and closed areas are circles for all times and heights. `shortestRouteInd` changes nothing: the way is
always the shortest one found. The answer is a proposal, **not a clearance to fly and no protection from collisions**.
A drone cannot ask by itself over U1-AE yet.

**Rejected alternatives.** *Leaving the quality unchecked and answering 200:* the asker could not tell. *Asking the
NWDAF for throughput instead:* an answer to another question. *A path library:* the search is some 60 lines.

**Verified:** `uae_tests` 15 of 15. `UaeRoutes.GoAroundWhatIsClosed` checks each leg against the closed circle and the
length against the shortest possible (within 5 %); `UaeRoutes.NoneWhereNoneIsAllowed` has six flights that must be
refused; `UaeServer.PlansAFlightRoute` asks the running server. Not verified: how long the largest possible search takes.
