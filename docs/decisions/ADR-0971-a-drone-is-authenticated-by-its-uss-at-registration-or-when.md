## ADR-0971: a drone is authenticated by its USS at registration or when it sets up a session

**Date:** 2026-12-29. **Status:** Accepted (user-directed: drones first in v0.5.0).

**Context.** ADR-0798 gave the NEF the way to a USS (TS 29.255, TS 29.256), but no NF asked it. TS 23.256 V19.5.0 has two ways to authenticate a UAV: UUAA-MM by the AMF at registration (5.2.2.2) and UUAA-SM by the SMF at PDU session establishment (5.2.3.2).

**Decision:** The AMF and the SMF authenticate drones over the NEF, each with its own `uas` setting, off by default. The operator chooses one of them; the setting names the DNNs, and slices, for drone services.

- `libs/uas-core` has what both need: the Service-level-AA container (TS 24.501 V19.8.0 9.11.2.10) and the client of `Nnef_Authentication` with its notices.
- **AMF.** A UE that names a UAV at registration needs an aerial subscription (`aerialUeSubInfo` of the UDM), else REGISTRATION REJECT #79. It is registered with "pending", then its USS is asked, in as many rounds as the USS wants. Until the USS agrees, a session for drone services is refused with 5GMM cause #79. `on_failure` decides whether a refused drone stays registered without these services or is deregistered.
- **SMF.** A session for drone services without a UAV identity is refused with 5GSM cause #86. Otherwise the AMF gets its answer at once, the USS is asked, and the session is set up, or refused with #29, when the USS has answered. Nothing is reserved at the UPF, the PCF or the CHF before that.
- **Later.** The USS can have the drone authenticated again (5.2.4.1), send it something, or take the authorization back (5.2.7), which ends its sessions for drone services.
- **C2 communication** (5.2.5.2). At a session for drone services the drone can ask, with its authentication or alone, to be paired with its controller; or later, on the session it has, with PDU SESSION MODIFICATION REQUEST. The USS decides, and the drone hears of it in C2AR, apart from the result of its authentication. A refused C2 authorization leaves the authentication as it is. For C2 alone the NEF first checks that the drone is authenticated (5.2.5.2.3 step 3).
- **NEF.** It keeps one context for each consumer that asked, so the AMF and each session have their own authorization and hear their own notices. It knows the drone by the identity the USS gave it last. It carries `authMsgType` between the octet of TS 29.256 and the name of TS 29.255; ADR-0798 had left it out as not defined, but TS 29.256 table 6.1.6.2.6-1 refers to TS 24.501 9.11.2.15.
- Both settings are on the operator screens, listed under N51 and N29 in `docs/REFERENCE_POINTS.md`.

Found on the way and corrected: the SMF answered an AMF's `release` in UpdateSMContext with success but did nothing, unless the cause was a slice that is not authorized. It now ends the session for every cause (TS 29.502 5.2.2.3.17).

**Rejected alternatives.**

- *Holding the AMF's CreateSMContext request until the USS has answered.* The drone's answers to the USS pass through the AMF, which needs the SM context for them.
- *Setting the session up first, with a closed gate at the UPF.* It would hold a UPF session, an address and credit at the CHF for a drone nobody has authorized.

**Limits.**

- The first two bits of the Service-level-AA response are read as 1 = successful, 2 = not successful; the table of the TS prints their order differently from the rest of the TS.
- Not sent to the NEF: the location of the UE; its IP address goes with C2 authorization and a second authentication only. Not used: the DN authorization profile and session AMBR a USS may give for the PCF.
- A USS message without `authMsgType`, which is optional, is taken as what was asked for. The AMF handles UUAA only: no direct C2 communication at registration (TS 24.501 5.5.1.2), and it keeps the first message only.
- An idle drone is not paged by the AMF for a notice: it hears of it when it comes back. For a session, a drone that is not reachable is refused, or keeps the session it has until the USS revokes it.
- When the USS does not answer a second authentication of a session, the session stays; TS 24.501 6.3.1A.1 note 2 counts that as a failure.
- PDU SESSION MODIFICATION COMMAND with the result is sent once (no T3591). No back-off timer goes with #29.
- A registration update of a UE without an aerial subscription is accepted without drone services in place of rejected. `uuaaMmStatus` is not handed over when the AMF changes.
- The NEF is not told when a drone deregisters: TS 29.256 has no operation for it. The USS does not subscribe to the PDU session status by itself (5.2.3.2 step 6).
- C2 authorization opens nothing at the UPF by itself: the USS allows the traffic to the controller with `Nnef_AFSessionWithQoS` (5.2.5.4), which was not run together with it. A USS takes back C2 alone only for a session that is for C2 alone. The result of a C2 authorization on an existing session comes in the answer of the USS, not in a later notice (5.2.5.2.2 step 6). No EPS part. No real USS or drone was used: both are simulated.

**Verified.** On the build machine, 2026-12-29:

- `uas_core_tests`: 10 tests of the container, the decisions at registration, the notices and the session messages. `nef_uav_auth_tests`: the contexts for each consumer and the message types.
- `drone_authentication_tests`: 21 tests with the real AMF, SMF, NEF, UDM, UDR, AUSF, PCF and NRF, a scripted drone and a scripted USS: success after a question, refusal, no subscription, no identity, a second authentication with and without a message, revocation, an idle drone, a USS that is away, a drone that does not answer, C2 with the authentication, on the same session and on its own, refused C2.
- The neighbouring tests pass: `i_smf_tests` (16), `smf_no_grant_tests` (16) and the SMF, slice authentication and external login tests of `integration_tests` (55).
- 2026-12-30: 3 tests of what a drone's session costs, with a scripted UPF and CHF: nothing is held at the CHF or set up at the UPF before the USS agrees, a refused drone costs nothing, and a revoked one pays for what it used, once.
