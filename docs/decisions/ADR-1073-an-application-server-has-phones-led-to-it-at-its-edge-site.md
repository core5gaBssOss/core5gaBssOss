## ADR-1073: An application server has phones led to it at its edge site

**Date:** 2027-01-01. **Status:** Accepted. Fourth part of step 5 of ADR-1032.

**Context.** A phone can find the nearest application server (ADR-0927), but its traffic still leaves the core where the session was set up. The core can lead it to an edge site (ADR-0883); an application server asks its EES for that: `Eees_TrafficInfluenceEAS`, TS 29.558 V19.8.0 5.15, TS 23.558 8.6.7.

**Decision:**

- The EES serves `/instances` in `nfs/ees/src/influences.cpp`: start, read, change and end, for phones, groups or all phones. It makes one subscription at the NEF (`TrafficInfluence`, TS 29.522 4.4.7) for each phone or group.
- **The server does not say where the traffic goes; its registration does:** its IP address, and the way to it (`appLocs`). When it registers another address, the core follows within about ten seconds.
- **All or nothing.** If the core refuses one of the phones, nothing changes.
- **Nobody may ask until the operator says so**: `influence_providers` names the providers on the operator screen. It is empty at first. `max_influenced_phones` limits one request. The PCF has its own list of allowed sites for each data network.
- The influence ends at the core when the server ends it, is not registered any more, or its provider is not allowed any more. If the NEF does not answer, that is tried again.
- The access to the NEF is one class now (`nef_api.cpp`), used by the quality sessions (ADR-1062) too. Since then, an answer of the NEF with 500 and a cause, such as "no session has this address", is a refusal (403) there and not "the core does not answer" (503).

**Charging.** TS 32.257 V19.0.0 names no charging for this service, so the EES reports nothing. The NEF can charge its calls (ADR-0897); the one who pays there is the EES, not the provider.

**Not done.**

- A server that is registered by name (`fqdn`, `uri`) only is refused: the core knows traffic by address.
- Groups by their internal name (`intGrpId`): the NEF's interface has no field for it.
- An influence for the address of a phone ends at the core with the phone's session, and the EES does not hear of it. One for a number (`gpsi`) or a group stays.
- The EES believes the address and the site that an allowed provider registers.
- If the EES stops between the NEF's answer and its own storing, a subscription stays at the NEF.

**Rejected alternatives.** *To allow every registered server*: a provider could lead the traffic of all phones to an address of its choice. *To let the server send the way with each request*: the standard has no field for it.

**Verified** (2027-01-01): `EesInfluences.*`; with the real EES, a real CHF and Valkey and a scripted NEF `Ees.AnApplicationServerHasPhonesLedToIt`: who may ask, all or nothing, adding and taking away phones, a new address of the server, a NEF that does not answer, a restart, and a provider that is not allowed any more. All 35 tests of `ees_tests` pass. Not tried with the real NEF and PCF behind the EES, nor with a phone.
