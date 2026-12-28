## ADR-0962: A PDU session that the AMF gives up is released, however long the SMF does not answer

**Date:** 2026-12-28. **Status:** Accepted. For v0.4.0.

**Context.** On TESTMASTER 250 phones with two PDU sessions each signed off at the same time. For 16 of the 500 sessions the AMF's
Nsmf_PDUSession_ReleaseSMContext timed out before it reached the SMF. The AMF logged that, went on, and forgot the session: its registration ended
as complete. At the SMF, the UPF and the CHF the 16 sessions stayed, with EUR 95 of their customers' money held. A phone that registered again and set
up a session with the same ID did not help: the SMF made a second one beside the first.

**Decision.**
1. The AMF notes each release before it sends it, in Valkey too, and strikes it off when the SMF has answered with success or 404 (it is gone).
   Otherwise it sends it again after 1 second, then after twice the time, at most every minute, also after a restart. While an SMF does not answer,
   all that wait for it wait together, so that one dead SMF does not hold up the releases at the others. After 24 hours it gives up and logs an error.
   This covers every place where the AMF releases a session: sign-off, a silent phone, a session the phone no longer has, a session replaced by a new
   one, a session that comes too late, and the old I-SMF (N38). The caller waits for the first try only, as before.
   When a phone has several sessions, all are noted before the first is sent, and before the UE's context forgets them. (TESTMASTER killed an AMF while
   it waited for the SMF: with the first version, the second session of each of the 20 phones was not noted and stayed open.)
2. The SMF treats a new session with the SUPI and the PDU session ID of one it still has as TS 29.502 5.2.2.2.1 says (TS 24.501 6.4.1.7 c for the
   UE's side): it first releases the old one, at the UPF, the CHF and the PCF, and then sets up the new one. It does so when `requestType` is absent
   or asks for a new session. When the old session's `smContextStatusUri` is another one, that AMF is told.
3. One release of an SM context at a time: when the AMF repeats a release that is still running, the second waits and then gets 404. Two set-ups of
   the same session also wait for each other.

**Not done, disclosed.** An AMF that is stopped while an SMF does not answer finishes the sign-offs under way first; on TESTMASTER that took 48 seconds
for 20 phones, so Docker (10 s) and Kubernetes (30 s) would kill it before. The noted releases survive that. When it replaces a session, the SMF does not ask the gNB to release its resources: the AMF of this project does that itself
(ADR-0872). Only the release of sessions is repeated. The other messages of a sign-off (to the PCF, the SMSF, the NSACF and the UDM) are still sent
once; they hold no money. Why new connections to the SMF timed out in the burst was not examined further: the AMF and the SMF shared 8 threads with
250 simulated phones and the call generator there.

**Verified (2026-12-28).** `AmfSessionRelease.AKilledAmfStillReleasesEverySessionOfThePhone`: two sessions, a frozen SMF, an AMF that is killed. `AmfSessionReleases.*`: the list alone, with an SMF that answers late or never, and after a restart.
`AmfSessionRelease.ASessionWhoseSmfWasAwayIsReleasedLater`: a phone signs off while the SMF is down; the restarted SMF gets the release.
`SmfSlicePlaces.ASessionThatEndsAndASetUpThatFailsGiveTheirPlaceBack`: a session set up a second time; the first one is gone. The burst of 250 phones is
repeated on TESTMASTER with this version.

**Rejected alternatives.** A longer timeout: it makes the case rarer, not impossible. End the sign-off only when all SMFs have answered: the phone is
gone and cannot wait. Only the SMF's side (decision 2): a phone that does not come back would keep its session.
