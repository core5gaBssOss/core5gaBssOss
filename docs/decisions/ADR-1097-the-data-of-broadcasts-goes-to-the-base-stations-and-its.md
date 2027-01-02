## ADR-1097: The data of broadcasts goes to the base stations, and its provider pays

**Date:** 2027-01-02. **Status:** Accepted (point 3 of ADR-1024, step D of five that the user approved).

**Context.** Base stations knew what to broadcast (ADR-1096), but got no data. Nobody paid for the data either.

**Decision.** The UPF takes the data of a broadcast once and sends it to each base station. The MB-SMF controls it over N4mb and charges the provider (TS 23.247 V19.3.0 7.1.1.2 and 7.3.1, TS 29.244 V19.6.0 5.34, TS 32.279 V19.0.0).

- **The application** asks for a tunnel when it makes the session (`ingressTunAddrReq`), and gets an address and a port of the UPF. It sends its IP packets there in UDP.
- **The MB-SMF compares** what the UPF should have with what it has, after each change and every `check_seconds`: the flows with their quality, and the base stations with their tunnels. It finds UPFs at the NRF, or uses `upf_address`.
- **The UPF** numbers the packets of each flow and sends them over GTP-U. It holds the limit of each flow and of the session, and counts what was sent once, however many base stations there are.
- **After a restart** of the MB-SMF the data goes on without a break. After one of the UPF, the MB-SMF gives it the session again with the same tunnel, so the application changes nothing.
- **Money.** The CHF is asked when a session starts. The account that pays is `afAppId` of the session, sent as `tenantIdentifier`, or `default_payer`. The MB-SMF asks for more when `ask_at_percent` of the grant is used, and at the end before it reports more than was granted: the CHF charges use only as far as it is granted. Without credit a new session is refused, and a running one ends with the report TERMINATED. Product "Broadcast data", rating group 31, off as shipped (`mbs_charging`).
- **In the CHF**, a request without `subscriberIdentifier` is paid by its `tenantIdentifier`; a used unit container with only `downlinkVolume` or `uplinkVolume` has their sum as its total; and the reports of an MBS session are added up, as those of IMS.

**Rejected alternatives.**

- *Count at each base station.* The provider would pay more when the operator has more base stations.
- *One event for each count* (PEC). TS 32.279 has one charging session per MBS session.
- *A volume quota in the UPF.* TS 32.279 has only a time quota for the MB-SMF.

**Limits.**

- IPv4 only, and only unicast tunnels to the base stations (N3mb). Multicast transport to them is not offered.
- The data is taken from everyone who reaches the port of the tunnel; its sender is not checked.
- One UPF for each session. Another one is taken only when it is lost.
- A session that takes its data from a multicast group needs CAP_NET_RAW in the UPF. This is not tested.
- What is sent between two counts (`count_seconds`) when the credit ends is not paid. What a UPF had not reported when it stopped is not counted.
- The volume grants are this project's own use of the standard, because TS 32.279 grants only time.
- Only these triggers of TS 32.279 table 5.2.1.2-1 are used: start, end and volume. A change of the base stations is not reported.
- Tested with scripted base stations; UERANSIM has no broadcast.

**Verified.** `UpfMbs.*`, `Broadcast.TheDataGoesToEachStation` (with a restart of the MB-SMF and of the UPF), `Broadcast.TheProviderPaysForWhatWasSent`, and `Broadcast.TheDataComesWithTheAnswerOfTheStations`. The last one found a fault on the same day: when all base stations answered at once, the data began only at the next round of the MB-SMF, up to a second later. It failed in one of three runs before the correction, and passes in eight of eight after it.
