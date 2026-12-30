## ADR-1009: The UAE server tells whether a drone arrived or may not fly

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** "Pay on arrival" and "No flight, no fee" (16 and 17 of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md)) got their facts only from the test.
The UAE server plans routes (TS 29.257 5.8, ADR-0975) and hears from the NEF where drones are (ADR-0972).

**Decision:** With `charging_facts` enabled, a route request tells the CHF two facts about the drone, by its GPSI (ADR-1004):

- `flight-refused`: true when no route is allowed (the API answers 403), false when there is one.
- `arrived`: false when a route was given. The server follows the drone, and tells true when it is within `arrival_range_metres` of the end of its route.

The end of each route is kept in Valkey, for `max_subscriptions` drones at most (above that a warning is logged and the arrival is not looked for), so a restart in the middle of a flight does not lose the arrival. A day after the planned time the server stops
to follow the drone. A new route for the same drone takes the place of the one before.

**Limits.**

- `flight-refused` covers the route planning of the operator. A refusal by the drone system in the UUAA (TS 23.256) is not told yet.
- A route request is taken for the flight: TS 23.255 has no message that says "it takes off now".
- The place is that of the cell when the NEF gives no coordinates, so `arrival_range_metres` (500) should not be smaller than a cell.
- A drone that is at the end already when the route is asked for counts as arrived when its next position is reported. So a round trip that ends where it starts
  counts as arrived at once: the product fits deliveries, not round trips.
- 17 products still get their fact only from the test (16 since ADR-1010).

**Rejected alternative.** `FlightPathMonitoring` as the source: it tells that a drone left its path, and only with a subscription of the drone system.

**Verified.** `UaeServer.PlansAFlightRoute`: a drone 2 km from the end, a restart of the server, then 100 m from the end; and a route that is refused. The CHF
is played by the test there.
