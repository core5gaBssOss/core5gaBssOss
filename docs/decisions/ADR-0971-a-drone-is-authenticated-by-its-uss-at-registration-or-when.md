## ADR-0971: a drone is authenticated by its USS at registration or when it sets up a session

**Date:** 2026-12-29. **Status:** Accepted (user-directed: drones first in v0.5.0).

**Context.** ADR-0798 gave the NEF the way to a USS (TS 29.255, TS 29.256), but no NF asked it. TS 23.256 V19.5.0 has two ways to authenticate a UAV: UUAA-MM by the AMF at registration (5.2.2.2) and UUAA-SM by the SMF at PDU session establishment (5.2.3.2).

**Decision:** The AMF and the SMF authenticate drones over the NEF, each with its own `uas` setting, off by default. The operator chooses one of them; the setting names the DNNs, and slices, for drone services.

- `libs/uas-core` has what both need: the Service-level-AA container (TS 24.501 V19.8.0 9.11.2.10) and the client of `Nnef_Authentication` with its notices.
- **AMF.** A UE that names a UAV at registration needs an aerial subscription (`aerialUeSubInfo` of the UDM), else REGISTRATION REJECT #79. It is registered with "pending", then its USS is asked, in as many rounds as the USS wants. Until the USS agrees, a session for drone services is refused with 5GMM cause #79. `on_failure` decides whether a refused drone stays registered without these services or is deregistered.
- **SMF.** A session for drone services without a UAV identity is refused with 5GSM cause #86. Otherwise the AMF gets its answer at once, the USS is asked, and the session is set up, or refused with #29, when the USS has answered. Nothing is reserved at the UPF, the PCF or the CHF before that.
- **Later.** The USS can have the drone authenticated again (5.2.4.1), send it something, or take the authorization back (5.2.7), which ends its sessions for drone services.
- Both settings are on the operator screens, listed under N51 and N29 in `docs/REFERENCE_POINTS.md`.

Found on the way and corrected: the SMF answered an AMF's `release` in UpdateSMContext with success but did nothing, unless the cause was a slice that is not authorized. It now ends the session for every cause (TS 29.502 5.2.2.3.17).

**Rejected alternatives.**

- *Holding the AMF's CreateSMContext request until the USS has answered.* The drone's answers to the USS pass through the AMF, which needs the SM context for them.
- *Setting the session up first, with a closed gate at the UPF.* It would hold a UPF session, an address and credit at the CHF for a drone nobody has authorized.

**Limits.**

- The first two bits of the Service-level-AA response are read as 1 = successful, 2 = not successful; the table of the TS prints their order differently from the rest of the TS.
- Use only one of the two for the same drone: the NEF keeps one notification address for each GPSI and UAV ID, so with both the USS reaches only the NF that asked last.
- Not sent to the NEF: the location of the UE and its IP address. Not used: the DN authorization profile and session AMBR a USS may give for the PCF.
- The type of a USS message is taken as UUAA, because `authMsgType` has no defined values.
- An idle drone is not paged by the AMF for a notice: it hears of it when it comes back. For a session, a drone that is not reachable is refused, or keeps the session it has until the USS revokes it.
- When the USS does not answer a second authentication of a session, the session stays; TS 24.501 6.3.1A.1 note 2 counts that as a failure.
- PDU SESSION MODIFICATION COMMAND with the result is sent once (no T3591). No back-off timer goes with #29.
- A registration update of a UE without an aerial subscription is accepted without drone services in place of rejected. `uuaaMmStatus` is not handed over when the AMF changes.
- The NEF is not told when a drone deregisters: TS 29.256 has no operation for it. The USS does not subscribe to the PDU session status by itself (5.2.3.2 step 6).
- C2 authorization (5.2.5.2) comes next. No EPS part. No real USS or drone was used: both are simulated.

**Verified.** On the build machine, 2026-12-29:

- `uas_core_tests`: 7 tests of the container, the decisions at registration and the notices.
- `drone_authentication_tests`: 16 tests with the real AMF, SMF, NEF, UDM, UDR, AUSF, PCF and NRF, a scripted drone and a scripted USS: success after a question, refusal, no subscription, no identity, a second authentication with and without a message, revocation, an idle drone, a USS that is away, a drone that does not answer.
@@NEIGHBOURS@@
