## ADR-0839: The CHF answers Diameter Ro for IMS voice: CC-Time units, IMS-Information into the CDR, and a refusal the IMS node can act on

**Date:** 2026-12-21. **Status:** Proposed. Voice program step 4 ("Diameter Ro"), part 4a, user-approved 2026-12-20 ("Yes, 1 to 8 and complete"); the IMS node that sends Ro (an IMS-GWF on ISC, TS 32.260 4.3) is part 4b, a separate change.

**Context.** The CHF already terminates the Diameter Credit-Control application for Gy (ADR-0059, ADR-0060): CCR-I/U/T with octets (CC-Total-Octets) through the same rating engine as Nchf. Ro is the same application (Auth-Application-Id 4) used by IMS nodes (TS 32.299 V19.0.0, TS 32.260 V19.3.0 5.3, both in specs/). An IMS voice call is charged in seconds (Session Charging with Unit Reservation, SCUR, TS 32.260 5.3.2.2) and carries Service-Information/IMS-Information. Nothing in the CHF read CC-Time, the IMS Service-Context-Id or IMS-Information, and an empty balance gave a success with no grant, which an IMS node cannot act on.

**Decision.**
1. Dictionary (libs/diameter-core): CC-Time 420 (RFC 4006, freeDiameter dict_dcca.c:293), and a `Ro` namespace with the 3GPP AVPs from TS 32.299 V19.0.0 clause 7.2 (Vendor-Id 10415): Service-Information 873 (7.2.192), IMS-Information 876 (7.2.77), Role-Of-Node 829 (7.2.177), Node-Functionality 862 (7.2.113), Calling-Party-Address 831 (7.2.33), Called-Party-Address 832 (7.2.32), IMS-Charging-Identifier 841 (7.2.75); the IMS service context "32260@3gpp.org" (7.1.12).
2. A CCR whose Service-Context-Id ends in "32260@3gpp.org" is Ro. Its attributes are protocol "Ro" (so an offering can be scoped to Ro, ADR-0303), chargingInformationType "IMS", and the IMS-Information as TS 32.291's IMSChargingInformation (roleOfNode, iMSNodeFunctionality, callingPartyAddresses, calledPartyAddress, imsChargingIdentifier). The CDRs of the session carry that block, as an Nchf iMSChargingInformation request's do (ADR-0344). Node functionality "Diameter-Ro".
3. Units: Requested-Service-Unit/CC-Time becomes requestedUnit.time, Used-Service-Unit/CC-Time usedUnitContainer.time, and a time grant (a SEC/MIN/HOUR/DAY price, ADR-0304) is answered as Granted-Service-Unit/CC-Time.
4. Settlement: RFC 4006 has each request's Used-Service-Unit cover the time since the previous one. The CCR-T now settles on everything the session's CCR-Updates reported plus its own (octets and seconds), with the granted seconds in the proportional debit. Before, only the CCR-T's share was settled and every Update's usage went unpaid; this also corrects Gy.
5. Refusal: when the balance cannot cover a rating group, its MSCC carries Result-Code DIAMETER_CREDIT_LIMIT_REACHED 4012 (TS 32.299 7.1.9, 7.1.11), for Gy and Ro. The command-level Result-Code stays 2001 (other rating groups may be granted).
6. Fix found on the way: the rating engine's log line read serviceSpecificUnits for any grant that was not GB/MB. A time grant has neither field, so the CHF aborted (assertion build) or read garbage (release build) on every per-minute price, Nchf included. It now logs the field the grant has.

**Disclosed simplifications / non-conformance.**
- Only the five IMS-Information fields above are mapped; the rest of TS 32.299's IMS-Information (Event-Type, Time-Stamps, Inter-Operator-Identifier, SDP, ...) is not decoded into the CDR. It stays scopable through the generic AVP attributes.
- A Role-Of-Node or Node-Functionality value outside TS 32.299's lists is left out, not guessed. Diameter Node-Functionality has no IMS-GWF value (0 to 21); which value an IMS-GWF reports is decided with part 4b.
- Event charging (CCR-Event, IEC/ECUR, e.g. SMS over Ro, Service-Context-Id 32274) is not handled here; it is part of the SMS step.
- No Final-Unit-Indication, Validity-Time or Time-Quota-Threshold in the CCA; no Tariff-Change-Usage.
- The per-session reported usage is kept per Diameter connection, like the Session-Id map: a CTF that reconnects mid-call starts a new session, as before.
- The CDR of the CCR-T does not carry the used seconds as a column (CdrRecord has none); the seconds are in the debit and the log.

**Rejected alternatives.**
- A separate Ro server or port: Ro and Gy are the same application on the same peer; the Service-Context-Id tells them apart (TS 32.299 7.1.12).
- Converged charging (Nchf) instead of Ro for IMS: TS 32.260 4.3 allows both, the user asked for Diameter Ro; Nchf IMS charging already reaches the same engine.
- A Result-Code 4012 at command level: it would refuse every rating group of the request, not only the one without credit.

**Verified (2026-12-21, measured on mastermindAI, Debug build of feat/chf-ro-ims).** Targeted runs; full ctest and sanitizers in CI.
- `integration_tests --gtest_filter='ProtocolAttributes.*:ChfRoCharging.*:ChfDiameterRar.*:CapScopedCharging.*'`: 17 passed.
- ChfRoCharging.AVoiceCallIsGrantedMinutesAndSettledOnEverySecondItReported: real NRF, product catalog, balance and CHF; a 5-minute price scoped to Ro grants 300 s as CC-Time at CCR-I and CCR-U; the call (240 s + 90 s) is settled on 330 of 600 s, 1.1 of 2 EUR reserved.
- ChfRoCharging.ASubscriberWithoutBalanceGetsCreditLimitReached: MSCC Result-Code 4012, no grant.
- ProtocolAttributes.RoCarriesTheImsInformationAsImsChargingInformation, .OnlyTheImsServiceContextIsRo, .AnUnknownImsEnumeratedValueIsLeftOutNotGuessed.
- Mutations: settling only the CCR-T's share fails the first Ro test ("must count the 240 s"); dropping the 4012 fails the second. Without fix 6 the first Ro test's CHF aborted (core dump, `try_rate_against`, charging_engine.cpp:410).
