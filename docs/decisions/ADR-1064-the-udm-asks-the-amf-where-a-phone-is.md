## ADR-1064: The UDM asks the AMF where a phone is

**Date:** 2026-12-31. **Status:** Accepted. Corrects ADR-0316.

**Context.** An application that asked the NEF for the place of a phone (`LOCATION_REPORTING`, TS 29.122) got 201 and then heard nothing. The UDM kept the subscription but never asked an AMF, and only the AMF knows the place. This was so in v0.4.0 and in the builds of v0.5.0 up to this fix. The servers for drones (UAE) and vehicles (VAE) and the product "Proof of place" depend on these reports. Their tests used reports of a simulated core, so nothing failed.

**Decision:**

- **UDM** (`nfs/udm/src/session_events.cpp`, `main.cpp`): for `LOCATION_REPORTING` it subscribes with `Namf_EventExposure` at each AMF of the setting `amf_base_urls`, as it already does at the SMFs (ADR-0901). The AMF reports to the NEF itself. All AMFs are asked, because a phone can change its AMF. What the AMF knows at once is in the answer. Deleting the subscription ends it at the AMFs too.
- **AMF** (`nfs/amf/src/event_exposure.cpp`): with `immediateFlag` it answers with the last place it knows of the phone.
- **NEF:** the reports of the AMF become `MonitoringEventReport`s of the AF. A request for exactly one report is answered 200 with it (TS 29.122 5.3.3.2.3.4).
- **A request that cannot work is refused.** Number not known: 404. No AMF took it: 502. Before, the AF got 201.
- When the UDR does not answer, the UDM says so instead of "no such customer". This also holds for the events of sessions and connectivity.

**Not done.**

- The AMF reports at registration and handover. A phone that moves while it is idle is reported when it registers again.
- With `immediateRep` and `maximumNumberOfReports` above 1, the AF can get one report more than it asked for.
- An AMF that restarts forgets the subscription; the UDM does not renew it.
- `accuracy` and `minimumReportInterval` are not passed on. The place is always the cell.
- With `amf_base_urls` empty nobody reports. The UDM writes a warning and still answers 201.

**Rejected alternatives.** *Only the AMF where the phone is registered*: the subscription would have to move with the phone. *The NEF asks the AMF itself*: TS 23.502 4.15.3.2.3 goes over the UDM, which knows the customer.

**Verified:** `NefLocation.AnApplicationLearnsWhereAPhoneIs` with the real NRF, UDR, UDM, AUSF, PCF, AMF and NEF: a phone registers, the application is told its place once and gets it as the answer to a single request, the SUPI stays in the core, a number that nobody has is refused; `UdmSessionEvents.TheAmfGetsTheAddressOfTheConsumerForTheLocation`. The gNB and the phone are the test's own. In a complete installation of v0.5.0 (Docker Compose, 2026-12-31) with a UERANSIM phone: an application got the cell of the phone as the answer to a single request, and the drone server (UAE) told a drone system the cell when the phone registered. Not tried there: the vehicle server and "Proof of place", which use the same way, and a handover.
