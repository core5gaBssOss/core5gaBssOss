## ADR-0960: A phone can sign off without a connection, and a silent phone is deregistered

**Date:** 2026-12-28. **Status:** Accepted. Found on TESTMASTER while the v0.4.0 rate test ran, for v0.4.0.

**Context.** Two ways to leave the network, and one to come back, did nothing in the AMF:

1. A phone in idle that is switched off, or whose user turns 5G off, sends the DEREGISTRATION REQUEST as the first message of a new connection (TS
   24.501 V19.8.0 5.5.2.2.1). The AMF looked for a REGISTRATION REQUEST or a SERVICE REQUEST there and ignored it. The same request before the first
   PDU session was ignored too (disclosed in ADR-0393).
2. A phone that vanished stayed registered for ever: the AMF had neither the mobile reachable timer nor the implicit de-registration timer that
   5.3.7 asks for.
3. A phone that has signed off, or was switched off, keeps its 5G-GUTI and names itself with it in its next initial registration. The AMF ignored that
   and the phone waited 15 seconds (T3510) for nothing.

In the first two cases the PDU sessions, their reserved credit, their places in the slice and the registration at the UDM stayed.

**Decision.**

1. A DEREGISTRATION REQUEST as a first message is checked with the security context that its 5G-GUTI names, and then does what it does on a connection
   that is there: ACCEPT unless the phone is being switched off, end of the sessions, the policy, the SMS, the places in the slices and the
   registration at the UDM. One that fails the check, or whose 5G-GUTI is not known, is ignored (4.4.4.3 allows that) and its connection is released.
   Before the first PDU session a deregistration is taken as well.
2. The AMF knows since when a registered phone has had no connection. When that is longer than T3512 plus the two timers, it deregisters the phone
   without a message to it (5.3.7), with the procedure of ADR-0896, and purges it at the UDM. A phone that comes back later is refused with cause #9
   and registers anew. After a restart of the AMF each phone has its whole time again.
3. The phone is told T3512 in each REGISTRATION ACCEPT over 3GPP access (8.2.7.16). Without that it would keep the value it was told last (5.5.1.3.4).
4. An initial registration with a 5G-GUTI gets an IDENTITY REQUEST for the SUCI (TS 23.502 4.2.2.2.2 step 6, TS 24.501 5.4.3). With the SUCI of the
   IDENTITY RESPONSE it goes on like any initial registration, with authentication. The new keys get another ngKSI than the ones the phone still has,
   else it refuses them (5.4.1.3.7 e); and a request that was integrity protected is asked for again in the SECURITY MODE COMMAND (8.2.25.5). An
   update without protection is refused with cause #9.
5. The time a phone may be silent is the AMF's setting `reachability`. Shipped: T3512 1 hour, the mobile reachable timer 4 minutes longer (the
   default of 5.3.7), the implicit de-registration timer 4 minutes ("network dependent"): a phone in idle is gone after 68 minutes. Over non-3GPP access it is 58 minutes, 4
   more than the phone's own timer. T3512 must be a value that a GPRS timer 3 can carry (TS 24.008 V19.5.0 10.5.7.4a); 54 minutes, the phone's own
   default, is not one.

**Not done (disclosed).** The IDENTITY REQUEST is not sent again (T3570): the phone repeats its registration. The access type of
the DEREGISTRATION REQUEST is not read: a phone is registered over one access here. A request that fails the integrity check does not lead to an authentication of the phone (4.4.4.3: "should"). The phone goes on being paged after the mobile reachable timer. The phone's
own wish for a T3512 value, MICO mode and the value of the non-3GPP de-registration timer in the ACCEPT are not supported.

**Verified (2026-12-28).** `AmfIdlePhones.*`, eight tests with the real AMF, SMF and UDM over NGAP: sign-off and switch-off as a first message, sign-off
before the first session, a phone that stays silent, the same after a restart of the AMF, a phone that comes back with its 5G-GUTI after a sign-off and
after it was switched off without a word, and an update without protection. All eight fail with the AMF before. `AmfReachability.*` tests the timers and
their coding, `NasCodecRegistration.*` the message a simulated phone sent on TESTMASTER.

**Rejected alternatives.** Take the subscriber from the 5G-GUTI and skip the IDENTITY REQUEST: after a sign-off the AMF does not know it any more, and
an unprotected message proves nothing. End a session when its phone is silent, in the SMF: the SMF does not know whether the phone is there. One timer per phone:
100,000 of them for something that a list in order of time answers with a look at its first entry.
