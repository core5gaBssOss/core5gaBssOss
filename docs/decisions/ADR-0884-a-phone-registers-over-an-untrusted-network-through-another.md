## ADR-0884: A phone registers over an untrusted network through another vendor's N3IWF

**Date:** 2026-12-24. **Status:** Accepted. Closes gap NWA-01 of ADR-0860. Amends ADR-0031 (one access type).
**Amended by ADR-0887:** the project has its own N3IWF now.

**Context.** The AMF knew one access, 3GPP. A phone on a Wi-Fi that the operator does not trust reaches the core through an
N3IWF (TS 23.501 4.2.8.2): IPsec from the phone to the N3IWF, then N2 and N3 as from a gNB. This project has no N3IWF.

**Decision.** The core serves an N3IWF; the N3IWF itself comes from another vendor. How to connect one:
[`docs/operations/non-3gpp-access.md`](../operations/non-3gpp-access.md).

- **The AMF takes an N3IWF as RAN node** (NG Setup with globalN3IWF-ID). The access belongs to the association, and every UE
  on it has that access. An N3IWF is no handover target, and nobody is paged there.
- **Each NAS key carries the number of its NAS connection** (TS 33.501 6.4.2.2: 1 for 3GPP, 2 for non-3GPP access). So no
  message can be protected with the number of the other access.
- **The N3IWF gets KN3IWF alone, and the Registration Accept goes out after its answer** (TS 33.501 7.2.1 steps 12 to 17).
  Before that the phone has no IPsec to receive it on.
- **The access goes on to the others**: SMF, PCF, NSACF, SMSF, event exposure, lawful interception; RAT type `WLAN` and the
  address and port at the N3IWF as location in the session and its charging.
- **One registration at a time.** A SERVICE REQUEST or an update with the GUTI over the other access is rejected with cause #9;
  the phone then registers anew there.

Four defects that this phone found, and that a phone on a gNB had too:

- **A UE that registers anew leaves nothing behind** (TS 24.501 5.5.1.2.8 f)). Its sessions stayed open at SMF and UPF and got
  no final charging record. They are now ended once the UE has proved to be the genuine one, and so is a session that the
  SMF is still starting at that moment.
- **The old connection of a UE that comes back on a new one is released** (TS 23.501 5.3.3.3.2).
- **The UE CONTEXT RELEASE COMMAND carries both UE numbers** (TS 38.413 8.3.3.2). It had only the AMF's; free5GC's N3IWF did
  not find its UE by that and never released it.
- **A SUCI may have a routing indicator of one to three digits** (TS 24.501 table 9.11.3.4.1). It was ignored.

**Rejected alternatives.**

- An own N3IWF: IKEv2 and EAP-5G are a large work of their own, and a test of our N3IWF against our AMF proves less than one
  against another vendor's.
- Registration Accept inside the INITIAL CONTEXT SETUP REQUEST, as for a gNB: free5GC's N3IWF drops it, and the spec sends it
  later.
- Both accesses at once, each with its own NAS COUNTs: needs two connections per UE in every store of the AMF, and MA PDU
  sessions at the SMF to be of use. A later step.

**Not done (disclosed).**

- No registration over both accesses at the same time, no move of a session between them, no emergency services, no MA PDU.
- Trusted access (TNGF, TWIF) is gap NWA-02. Wireline access (W-AGF) is not planned.
- Lawful interception reports the access but no location for a UE on an N3IWF. The TAI that an N3IWF may add is not read.
- The phone of the test is free5GC's `n3iwue`, a program. It does not check AUTN, takes its keys from the SQN in its settings,
  offers only NEA0 (IPsec encrypts), does not answer this N3IWF's liveness probe, and does not come back by itself after a long
  break: the test starts it again. A commercial phone was not tried.
- After a long break the N3IWF gives the phone up because of that unanswered probe, not because it saw the break. To the core
  both are the same release.
- The test runs in containers on one machine, not in the Compose lab, not on Kubernetes. There is no NAT between phone and
  N3IWF in it.

**Verified.** `scripts/test/n3iwf-in-containers.sh`: free5GC's N3IWF (`3824bd82`) and phone (`b0c644c7`), built from
unchanged sources, with the real NFs. The phone registers, gets a session and has 1250 packets a second up, then down: 5000
UDP packets and 100 pings in each of three rounds, none lost. A capture between phone and N3IWF has ESP, and nothing of the
phone outside of IPsec. After 3 s without access the traffic goes on. After 31 s the N3IWF gives the phone up; it registers
again and has traffic. The charging records of both sessions equal the UPF's count: 15485316 octets. The first complete run
without the release of the old connection stopped at the third registration, as the N3IWF still had the phone.

New tests: `AmfNgapTestGnb.APhoneRegistersOverAnN3iwfAndLeavesTheGnb` (real AMF, AUSF, UDM, UDR, PCF; a test gNB and a test
N3IWF), `NasCodec.TakesARoutingIndicatorOfOneToFourDigits`, `NasCodec.AMessageOfTheOtherNasConnectionDoesNotVerify`,
`AmfLocation.TheAddressAtTheN3iwfIsTheUesLocation`, `AmfSlowSmf.ANewRegistrationEndsTheSessionThatIsStillStarting` (it failed
before the correction). `AmfRegistrationUpdate.AMobilityRegistrationUpdateAfterARadioLinkFailureIsAccepted` now also expects
the release of the lost connection. The 13 other phone tests pass (UERANSIM, among them handover, restarts, idle phone and
billing).
