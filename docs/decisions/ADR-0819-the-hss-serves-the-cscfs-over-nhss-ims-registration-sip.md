## ADR-0819: The HSS serves the CSCFs over Nhss_ims: registration, SIP authentication and subscriber data

**Date:** 2026-12-19. **Status:** Proposed.

**Context.** Voice over IMS needs an HSS the CSCFs can ask who a subscriber is, how to authenticate
them and which S-CSCF serves them. TS 23.228 V19.8.0 annex AA lets the CSCFs do this over SBI, with
the Nhss_ims services of TS 29.562 V19.6.0, instead of Diameter Cx. The HSS of ADR-0796 had none of
them. The user approved the eight HSS procedures for IMS, and asked to go ahead without the limits of
the first draft (one private identity and one registration set per subscription).

**Decision.** `nfs/hss` serves three more services, generated from
`TS29562_Nhss_{imsUECM,imsSDM,imsUEAU}.yaml` (REL-19). The routes are in `nfs/hss/src/ims_api.cpp`,
the registration state in `nfs/hss/src/ims_store.cpp`. TS 29.562 does not repeat the HSS's decision
rules, so they are taken from the same procedures over Cx, TS 29.228 V19.2.0 6.1, 6.3 and 6.5.

| Service | Operation | Clause (TS 29.562) | Behaviour |
|---|---|---|---|
| imsUECM | Authorize | 5.2.2.5 | FIRST_REGISTRATION with the S-CSCF selection information, or SUBSEQUENT_REGISTRATION with the assigned S-CSCF of the subscription. Checks identities, barring (a barred identity may register when another one of its set is not barred) and roaming (not for emergency) |
| imsUECM | Registration, Update, Deregistration | 5.2.2.2, 5.2.2.4 | one PUT, by `imsRegistrationType`: 201, 200 or 204. The whole implicit registration set changes state. A set stays registered until its last private identity leaves. Another S-CSCF gets 403 IDENTITY_ALREADY_REGISTERED with the assigned name, unless `scscfReselectionIndicator` is true |
| imsUECM | DeregistrationNotification | 5.2.2.3 | POST to the old S-CSCF's `deregCallbackUri`, reason NEW_SERVER_ASSIGNED, when a reselected S-CSCF takes over |
| imsUECM | S-CSCF restoration information | 5.2.2.6 to 5.2.2.8 | PUT, GET, DELETE; one entry per private identity |
| imsUEAU | generate-sip-auth-data | 5.4.2.2 | IMS AKA (DIGEST-AKAV1-MD5) vectors, 1 to 5 per request, with resynchronisation from the serving S-CSCF only. Sets the authentication pending state |
| imsSDM | Get | 5.3.2.2 | registration status, server name, S-CSCF capabilities and selection information, the profile (with `dataset-names`), filter criteria, charging information, priority levels, trace information, associated and private identities |
| imsSDM | Subscribe, Modify, Unsubscribe, Notification | 5.3.2.3 to 5.3.2.6 | a change of the registration status or the server name is notified |

A subscription holds any number of private identities and implicit registration sets, and a set can be
limited to some of the private identities. Subscriptions are configured in `config/hss.json`
(`ims_subscriptions`); the HSS refuses to start on an identity that occurs twice, an IMSI without key
material, or a profile that is not an `ImsProfileData`. The HSS registers the three services and its
IMS identity ranges in `hssInfo` with the NRF (TS 23.228 AA.3.2). Notifications leave from one thread
with a bounded queue, so a dead S-CSCF cannot hold a request.

**Disclosed stubs and simplifications.**

- Registration state is in memory, like the rest of this HSS (ADR-0796): a restart forgets who is
  registered, and only one replica is correct.
- Not built: wildcarded identities, Public Service Identities, SIP Digest, NBA and GIBA authentication
  (501), emergency registration state, the P-CSCF restoration indication toward the AMF and SMF,
  `imsas-registrations`, and the other imsSDM resources (repository data, MSISDN, IMEI(SV), access
  data, SRVCC, PSI and DSAI data, SMS registration, shared data). Nhss_imsEE is not served.
- Entering the authentication pending state is not notified to subscribers of the registration
  status; every later change is.
- Profiles are configuration, so a subscription to one is accepted but never notified, and the HSS
  never ends a registration itself (PERMANENT_TERMINATION, SERVER_CHANGE, REMOVE_S-CSCF).
- A notification is sent once; a failure is logged.
- A missing restoration entry is 404 without a `cause`, and an Authorize refusal for barring or
  roaming is 403 without one: TS 29.562 defines no cause for these.
- No CSCF exists yet, so only the tests call these services.
- Generating these files renames `AccessType` to `AccessType_CommonData` in seven source files.

**Verified.** `ctest -R Hss`: 34 of 34 pass (Debug build, 2026-12-19), of which 10 cover the store's
rules and 6 (`HssIms.*`) run real NRF and HSS processes over TLS. Those play the CSCFs, check each
vector as a UE would, resynchronise, and receive the deregistration and status notifications.

**Rejected alternatives.**

- Diameter Cx/Dx: the project's rule is SBI between NFs, and TS 23.228 annex AA specifies it.
- A separate IMS HSS process: the key material and SQN of a subscriber would live in two places.
- Keeping one private identity per subscription: a second device of the same subscriber could not
  register.
