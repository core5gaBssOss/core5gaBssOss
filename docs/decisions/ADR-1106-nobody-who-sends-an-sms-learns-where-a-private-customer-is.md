## ADR-1106: Nobody who sends an SMS learns where a private customer is, and an SMS reaches a phone in the IMS

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024, step G of four that the user approved).

**Context.** To send an SMS, an SMS centre asks the UDM where the recipient is, and gets the SUPI and the SMSF (ADR-0842, ADR-0844). Anyone who may ask can follow a person that way, without sending anything. And a phone that is only in the IMS, as with calls over Wi-Fi, gets no SMS. TS 23.540 5.1.3 and 5.1.4 have a node in between for each: the SMS router and the IP-SM-GW, with the services of TS 29.577.

**Decision.** Two new functions and what the others need for them:

- **`nfs/smsrouter`, `Nrouter_SMService`:** the UDM gives it the SUPI and the SMSF of the user and tells the asker the router's address and nothing else. The SMS goes to the router, from there to the SMSF, and the phone's report comes back the same way. Each SMS that the phone took is reported to the CHF with a rating group of its own (36), beside the SMSF's charge for the SMS.
- **`nfs/ipsmgw`, `Nipsmgw_SMService`:** it hears from the S-CSCF which users are in the IMS, learns their SUPI and number from the HSS, and registers at the UDM. An SMS goes to the phone in a SIP MESSAGE (TS 24.341 5.3.3.4.2) and the phone's report comes in another one. If the IMS or the phone refuses the MESSAGE, the SMS goes through the SMSF. If the MESSAGE was sent and only the report is missing, it does not: the phone could show the SMS twice. The operator chooses which way goes first.
- **The UDM** has the setting `sms_routing`: nobody, a list of number ranges, or everybody gets SMS through the router. The gateway goes before the router, because its answer names neither the SUPI nor the SMSF either.
- **The SMS centre** sends to the node that the UDM names. The SMSF tells the NRF where its service is, so that both can find it.

**When the router fails, the UDM answers 500** for a private number, and the SMS centre tries again later. It never names the SMSF instead: a customer who pays for privacy would lose it exactly when nobody looks.

**The UDM now answers 404 `ABSENT_SUBSCRIBER_SM`** when no node has the user, as TS 29.503 5.3.2.13.2 says. It was `CONTEXT_NOT_FOUND`.

**Rejected alternatives.**

- *Hide the SUPI in the UDM's answer and keep the rest.* The asker needs the SUPI for the SMSF, and the SMSF alone already says roughly where somebody is.
- *One program for both functions*, which TS 23.204 allows. They scale and fail separately, and most networks need one of them first.
- *Keep the routing information in Valkey.* The UDM sends it again before every SMS.

**Limits.**

- SBI only, no MAP and no Diameter. So another network's SMS centre can use the router only over SBI.
- The gateway brings SMS to phones only. An SMS that a phone sends over the IMS gets 501, and so does "memory available".
- The gateway tells the UDM itself which users it serves. In TS 29.503 the HSS does that.
- It does not subscribe to the registration event. That a phone cannot take SMS over IP is seen when the IMS refuses the MESSAGE.
- Its users are in memory. After a restart a user is back with the next registration; until then the UDM names the SMSF. A user without an SMSF gets SMS only from then on.
- An SMS in the IMS is not charged by the gateway.
- No MPS priority, no guidance times (`ipSmGwGuidance`), no correlation ID, and no report of the delivery to the UDM.
- TS 32.291 has no `NodeFunctionality` for an SMS router; the CHF gets `SMSF`, with the router's own instance as the name.

**The S-CSCF** has two changes for it. Its REGISTER to an application server carries its address in place of a name that the server cannot resolve. And a filter criterion sends a phone's report (a MESSAGE with the content type `application/vnd.3gpp.sms`) to the gateway.

**Verified.** 2027-01-02: `SmscEndToEnd.*` (6, one with a private customer) and `PcscfCall.AnSmsReachesAPhoneInTheIms` with the real programs and phones of the test, `sms_routing_tests` (8), `scscf_registrar_tests` (54), `smsc_conformance_tests` (14), and the 13 tests of `integration_tests` for SMS and UDM registrations. Not tried with a real phone.
