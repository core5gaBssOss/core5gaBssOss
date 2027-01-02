## ADR-1096: Broadcasts start, change and end at the base stations

**Date:** 2027-01-02. **Status:** Accepted (point 3 of ADR-1024, step C of five that the user approved).

**Context.** A broadcast session (ADR-1095) was known in the MB-SMF and the PCF only. The AMF had the API for broadcasts (`Namf_MBSBroadcast`) and only kept what it got.

**Decision.** The MB-SMF starts a broadcast at the AMFs, and the AMF at the base stations of the area (TS 23.247 V19.3.0 7.3.1 to 7.3.3, 7.3.5, 7.3.6).

- **The MB-SMF compares** what should be broadcast with what each AMF has, after each change and every `broadcast_retry_seconds`. So it does not matter why something is missing: an AMF that refused, one that is new at the NRF, one that lost the session. The HTTP answer to the application does not wait for the radio.
- **One programme, several areas:** the sessions with one identity are one context at the AMF, with all areas and their numbers (TS 29.518 V19.8.0 5.6.2.2).
- **What a base station gets** is the quality that the PCF decided, one flow for each part of the service. A session without a quality gets `default_five_qi` and `default_priority`, one without a slice `default_snssai`.
- **The AMF** sends the request to each gNB that serves a tracking area or a cell of the area. It answers the MB-SMF when the first says yes, or when all say no, and after `broadcast_first_answer_ms` at the latest. Later answers are notifications. Who is silent after `broadcast_response_seconds` is named to the MB-SMF, which asks again.
- **A change of the area** starts the broadcast at new gNBs, ends it at those outside, and changes the others.
- **A gNB that comes later or starts again** gets the broadcasts of its area at its NG Setup. The AMF keeps its contexts in Valkey for this. A gNB that gives a broadcast up is told to release it and is asked again later.
- **The application hears** `BROADCAST_DELIVERY_STATUS`: STARTED when each AMF has reported completion or its time is over, TERMINATED when no AMF has the broadcast any longer or the session ends by itself. Who subscribes while it is on the air hears STARTED at once.
- **NGAP:** `libs/ngap-core` has the nine messages and both transfers. Ten definitions of the ASN.1 module got the concrete container of ADR-0031; this changes no octet on the wire (X.691 10.9).
- **Money.** The product is "Broadcast on the air": a price for each report that an application gets, rating group 30. For this `rating_groups` takes a name with `:NOTIFICATION` after it, so that the reports of an API can cost something else than its requests.

**Rejected alternatives.**

- *Answer the application only when it is on the air.* It would wait for the slowest base station, and the standard has the report for it.
- *Repair in the AMF alone* (TS 23.527 8.3.2.2). Then nobody starts the broadcast at an AMF that is new.
- *A context for each area.* The note of 5.6.2.2 asks for one, and a gNB would get two setups with the same identity.

**Limits.**

- No stream is sent: the user plane is step D. Multicast between the core and the base stations is not offered; each gives its own tunnel, and the MB-SMF keeps them.
- Tested with scripted base stations: UERANSIM has no broadcast.
- NGAP needs an area. A session without one uses `service_areas` of the MB-SMF; if that is empty, it is not broadcast and a warning says so.
- After an explicit release by its maker the subscriptions end without TERMINATED.
- Not told to a base station: NR RedCap information (`nrRedCapUeInfo`), the associated session of network sharing, satellite areas. Location dependent parts have all flows of the programme, also when the parts differ.
- Contexts are kept by one AMF; the members of an AMF set do not take them over (TS 23.527 8.3.2.4). gNBs with an N3IWF or ng-eNB identity are not asked.

**Verified.** `NgapBroadcast.*`, `AmfMbsBroadcastIntegration.WhatCannotBeBroadcastIsRefused`, `ExposureCharging.AnApiAndItsNotificationsHavePricesOfTheirOwn`, and in test_broadcast.cpp, with the real NRF, AMF, MB-SMF and UPF and scripted base stations: `Broadcast.StartsChangesAndEndsAtTheStationsOfItsArea`, `.TheAreasOfOneServiceAreTogether`, `.IsTriedAgainUntilAStationTakesIt`, `.ASilentStationDoesNotStopTheOthers`, `.OutlivesRestarts`. Settings from the console: `scripts/test/node-config-cluster.py`.
