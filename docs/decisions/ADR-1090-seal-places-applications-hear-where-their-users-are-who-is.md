## ADR-1090: SEAL places: applications hear where their users are, who is near and where they were

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024, step C of SEAL).

**Context.** A dispatcher wants to see the buses, hear when one leaves its line, and ask later where it was. TS 29.549 V19.9.0 7.1 has five APIs of the location management server for this, and three events.

**Decision.** `nfs/seal` serves four of the five APIs, and the three events.

- **Names for areas** (`SS_VALServiceAreaConfiguration`): an application server names areas of polygons and circles, and other SEAL servers hear when one changes. An area belongs to who named it.
- **Reports** (`SS_LocationReporting`): at each new place, cell, tracking area or coordinate, each so many seconds, or when a user enters or leaves an area; not more often than `repPeriod`.
- **Who is near** (`SS_LocationAreaInfoRetrieval`): the users within so many metres of a place or an area.
- **The past** (`SS_LocationHistoryInfoEvent`): the places of a user are kept while an application server asks for it, at most `history_max_places` and `history_keep_days`. In a question, a time and a duration are from then on, a duration alone is until now, and a time alone asks where the user was at that moment; the standard does not say this.
- **Events**: a new place (`LM_LOCATION_INFO_CHANGE`), a user in or out of an area (`LM_LOCATION_DEVIATION_MONITOR`), and who comes into an area and who leaves it, also an area around another user (`LM_LOCATION_AREA_MONITOR`).

**Where the places come from.** From the NEF, which asks for the customer's consent (ADR-1065). Only phones that somebody wants to hear of are followed. "Who is near" needs all users of a service beforehand, so the operator allows it for each service (`follow_places`). When a customer takes the consent back, the place is forgotten and the history of this phone is deleted.

**Rejected alternatives.**

- *Ask the NEF for each user when "who is near" is called.* A service with a thousand users would be a thousand questions to the core for one answer.
- *Follow all users always.* It loads the core, and it is more about customers than anybody asked for.

**Limits.**

- **`SS_ConfirmLocation` (7.1.5) is not there.** Its subscription (`LocConfirmSubsc`) has no attribute for where the notifications go, neither in the text nor in the YAML, and the question itself comes from a SEAL client on the phone, which this core does not have. Nothing is invented for it. `LM_LOCATION_DEVIATION_MONITOR` tells an application whether a user is in an area.
- Places are cells. Distances and areas need the coordinates of the cells in the setting `cells`, and a change of `cells` needs a restart. Another accuracy, a position method, a schedule, street addresses and ellipses are refused with 400.
- There is no place from a client or from a third party to compare with, so `NOTIFY_MISMATCH_LOCATION` is never told.
- The report that waits for an application that is away is in memory: after a restart the next new place is told. Area events begin again with the present state.
- The adaptive reporting of 7.1.1 is refused.

**Verified.** 2027-01-02: all 33 tests of `seal_tests` pass: nine of them are `SealPlaces.*`, and `Seal.TheDispatcherKnowsWhereTheBusesAre` runs with the real `nrf`, `nef` and `seal` and a scripted UDM. Not run with real phones: this is in `docs/RELEASE_TEST_PLAN.md` for the test machine.
