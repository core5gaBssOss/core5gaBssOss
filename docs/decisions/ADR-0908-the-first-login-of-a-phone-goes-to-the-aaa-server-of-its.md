## ADR-0908: The first login of a phone goes to the AAA server of its company (N83), and EAP over the air

**Date:** 2026-12-26. **Status:** Accepted. Reference point N83, step 8 of the N1 to N100 program. Replaces how ADR-0027 makes KAUSF for
EAP-AKA'.

**Context.** A company can own the credentials of its phones: the phone then logs in with a name such as `user17@example.com` at the
company's AAA server, not with a SIM at our UDM. The AMF knew only 5G AKA and SIM identities, and the NSSAAF had no service for this.

**The procedures**, TS 33.501 clause I.2.2.2 (primary authentication with an AAA server) and 6.1.3.1 (EAP-AKA'); TS 23.501 clause
5.30.2.9.2; TS 24.501 clauses 5.4.1.2 and 9.11.3.4; TS 23.003 clause 28.7; TS 29.526 (`TS29526_Nnssaaf_AIW.yaml`); TS 29.509; TS 29.503;
RFC 2548 (the two MS-MPPE keys).

**Decision.**

- The AMF reads an identity that is a name (SUPI type network specific identifier, null scheme) and carries EAP messages: AUTHENTICATION
  REQUEST, RESPONSE and REJECT with an EAP message, and the EAP success with the ABBA in the SECURITY MODE COMMAND.
- The UDM tells the AUSF that an AAA server decides (`authAaa`) when the realm of the name is in `aaa_realms` and the phone has a
  subscription. An anonymous name of such a realm is let through: only the AAA server can say who it is.
- The AUSF (`external_logins`) sends the EAP messages to the NSSAAF. KAUSF is the first 256 bits of the MSK that comes back. A phone that
  was anonymous must have a subscription under the name that the AAA server gave; the UDM is asked before the phone hears of a success.
- The NSSAAF finds the AAA servers of the realm in `realms`. It takes a success only with both keys, at least 256 bits each, and for the user
  who asked, or for a user of the same realm when the phone was anonymous.
- Nothing is on in the shipped configuration: `aaa_realms` and `realms` are empty. All settings are in the operator screens.
- The CHF writes such a phone into the charging records as END_USER_NAI, and the UDR's operator service takes such subscribers.

**Corrected: EAP-AKA'.** ADR-0027 made KAUSF with the function of 5G AKA, as TS 33.501 was not in hand. Clause 6.1.3.1 step 10 says the first
256 bits of the EMSK, and annex F.3 says that the identity in the key derivation is the SUPI without a prefix. A phone would have refused
the network's messages. The AMF did not offer EAP-AKA' before, so no phone was affected. AT_AUTS is read now: a phone whose counter is
ahead is asked again, once.

**Corrected: a packet that nobody paid for.** When a session at an uplink classifier ended, the UPF forgot the way to the anchor UPF before
it had finished the packet under way. That packet then left at the classifier, in nobody's Usage Report. In 400 session ends under full
traffic about 100 packets of 88,000 did so. The UPF now finishes the packet first. Found by `influence-in-containers.sh`, where the bill was
one packet short.

**Corrected: an AMF that stops.** It ended its SBI server at once. An SMF that has to give the AMF a message for the phone before it can
answer the AMF then got no answer, and each waited for the other. The SBI server now goes on until the work for the gNBs is done.

**Verified** on 2026-12-26.

- `NssaafPrimary.*`, `NasCodec.*` and `EapAkaPrime.*`.
- `ExternalLogin.*`, 6 tests with the real NRF, UDR, UDM, AUSF, NSSAAF, AMF, PCF and SMF, a scripted phone and a scripted AAA server: login
  and session, an anonymous phone, a wrong answer, no subscription, and EAP-AKA'.
- `eap-aka-prime-in-containers.sh`: a UERANSIM phone registers with EAP-AKA', after one resynchronisation, and has traffic. Its keys are made
  by code that is not ours.
- `UpfIdleDatapath.NoPacketForTheAnchorLeavesHereWhenTheSessionEnds`: fails without the correction, passes with it.
- `AmfSlowSmf.AnAmfThatStopsStillAnswersTheSmfItWaitsFor`: fails without the correction, passes with it.

**Not done (disclosed).**

- No EAP-TLS or EAP-TTLS phone and no AAA server on the market was tried: UERANSIM has neither method, and the test's own method stands for
  them.
- Identities that are concealed by a public key are not read, only the null scheme.
- The private-network side of it is missing: no NID in the broadcast or in the serving network name, no onboarding, no
  `ttlsInnerMethodContainer`, no `pvsInfo`.
- The AAA server is reached by RADIUS only, from the NSSAAF's configuration. Names with `/ ? # %` are refused.
- The UDM hears AuthType NONE for EAP methods other than TLS and TTLS. The authentication status is not removed there.
- AUTHENTICATION REQUEST is not repeated when the phone is silent (T3560).
- KAUSF_P of ProSe is still made as before: TS 33.503 is not in hand.
- Not run in Compose or in Helm. Logins under way are in the memory of one NSSAAF.

**Rejected alternatives.** The AUSF speaking RADIUS itself: the specification gives this to the NSSAAF, and the AUSF would hold every
company's secret. A login that the AAA server accepts without keys: the phone and the network could not protect their messages.
