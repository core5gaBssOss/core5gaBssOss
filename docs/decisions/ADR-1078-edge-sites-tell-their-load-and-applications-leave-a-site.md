## ADR-1078: Edge sites tell their load, and applications leave a site that has too many

**Date:** 2027-01-01. **Status:** Accepted. Step 1 of the ADAES, approved by the user on 2027-01-01 with steps 2 and 3. Ends what ADR-1045 left open.

**Context.** When too many phones use the applications of one edge site, some have to move. TS 23.558 V19.10.0 8.8.3.11 has the ECS warn the edge servers (`Eecs_ACREvents`, TS 29.558 V19.8.0 6.7), and the ECS hears of the load from an application data analytics enablement server (ADAES, TS 23.436 V19.5.0). This project had no ADAES, and a load was not guessed (ADR-1045).

**Decision:**

- **A new function, `nfs/adaes`** (port 7860), with edge load analytics: TS 23.436 8.8, `SS_ADAE_EdgeLoadAnalytics`, TS 29.549 V19.9.0 7.10.7. An application server, an edge server or the ECS asks for a data network, an access point (DNAI), an edge server or an application. It hears how many phones and applications are there, or what share of the time the server or application was not available. It hears that once, in a period, or when it changes.
- **The edge servers are the source of the data.** Each EES reports its phones, and for each application how many use it and whether it works. TS 23.436 8.8.2.1 names the EES as a data producer.
- **The operator says how many applications are too many** for a data network: `max_connections` in `edge_data_networks` of the ECS. No standard has such a figure.
- **The ECS warns the edge servers of that network** with the percentage that has to move, so that the limit is met again. It then waits (`pause_seconds`, 15 minutes), so that the moves show in the load. It does not name a full network as the next site.
- **The EES moves that share** to the next site, as in ADR-1059, if `overload` is switched on. Only applications move for which phone, EES and server all have `SOURCE_EES_EXECUTED`.

**Own choices, because the standard is silent:**

- **How the EES sends its data.** The only API of the standard for such data is `SS_ADCCF_DataCollection` (TS 29.549 7.10.13), which an A-DCCF offers. Here the EES offers it. The data itself is a text in that API, without a format, and event IDs are "preconfigured by OAM" (TS 23.436 8.8.2.1). Here the event is `EDGE_PLATFORM`, and the text is JSON with the names of `EdgePlatformAnalytics`. An EES or ADAES of another maker does not understand it without an agreement.
- **Typed or as text.** The typed result belongs to the feature `ADAE_Ext1`, for which table 7.10.7.6-1 has no number. TS 29.549 says that a request with this feature has `analyticsId`, so a request with it gets the typed result, others get a text.
- **Which applications move** is by chance: in the order of their random client IDs.

**Charging.** No charging specification names an ADAES. The moves of an overload are the operator's wish and no service to a provider: they are not charged.

**Not done.**

- No prediction, only statistics. `PREDICTIVE` is refused.
- Computing load, load on N6 and the performance of the data network (NWDAF) are not used. They need figures from the edge platform or the management system, and the only such source here is simulated (`simulators/oam-pm`).
- No area, no criteria for the data producer, no A-ADRF, no A-DCCF, no ADAE client on phones.
- The load is counted for a DNN as a whole, so a DNN has one limit.
- The mean of a window follows a change slowly. The window of the ADAES (10 minutes) has to be shorter than the pause of the ECS.

**Rejected alternatives.** *The ECS counts for itself from registrations*: it does not know how many phones use a server, and the standard has the ADAES for it. *Figures from Prometheus*: no standard path, and a second way to the same numbers.

**Verified** (2027-01-01): with the real NRF, ADAES, ECS and EES, and a scripted next site: `Adaes.ApplicationsLeaveASiteThatHasTooMany` (below the limit nothing moves, above it a share goes, and no more during the pause), `Adaes.AnApplicationServerHearsHowLoadedASiteIs`, `Adaes.AnEdgeServerReportsItsLoadToWhoAsks`; also `AdaesEdgeLoad.*`, `AdaesReporting.*`, `EcsOverload.*` and `EesOverload.*`. All of `adaes_tests` (6), `ecs_tests` (15), `ees_tests` (43) and `conformance_tests` (1006) pass. Not tried with two real EESs, a real application or a phone.

The test helper `wait_registered` did not wait for a function of type AF, because the test itself is an AF. That made `Ecs.APartnerIsAskedWhenNoServerHereServesThePhone` fail now and then. It now looks for the service at the NRF.
