## ADR-0959: A PDU session gives its place in the slice back when it ends

**Date:** 2026-12-28. **Status:** Accepted. Found on TESTMASTER after the v0.4.0 pilot, for v0.4.0.

**Context.** The SMF asks the NSACF for a place in the network slice before it sets a PDU session up (TS 23.501 5.15.11.2, `NumOfPDUsUpdate` with
`INCREASE`, ADR-0279). It never sent `DECREASE`. So each customer who once had a session kept a place, the slice filled up, and the NSACF then refused
new sessions with `EXCEED_MAX_PDU_NUM` although few were there. What the NWDAF and the NEF learn of a slice's sessions was too high as well. The AMF
does give the places of its phones back.

**Decision.**

1. The SMF gives the place back when a session's SM context goes, whichever way it ends: released by the phone, the network, the AMF or another SMF,
   or lost with its UPF. A set-up that fails after the NSACF admitted it gives the place back too.
2. The NSACF knows a place by SUPI, PDU session ID and slice. A new session with the ID of an old one that is still here (TS 29.502 5.2.2.7.1) has the
   same place, so the SMF counts who has it and gives it back with the last one. A new session waits for the answer to a `DECREASE` for its own place
   that is on its way, so the NSACF does not get the two in the wrong order.
3. The release does not wait for the NSACF: a thread of its own sends what is to be given back, up to 50 places in one request. An NSACF that does not
   answer, or answers 401, 429 or 5xx, is asked again every 5 seconds. With `state` on, what is still to be given back survives a restart of the SMF.
4. The second `INCREASE` after the set-up (ADR-0277) is gone: the place was taken before it. One request less for each session.

Only the anchor SMF of a session has its place, as before. A V-SMF or I-SMF does not ask the NSACF.

**Not done (disclosed).** An SMF that is killed in the middle of a set-up leaves that one place taken until the same phone sets the session up and ends
it. An NSACF that restarts has forgotten its places and admits too many until those sessions have ended; it keeps none of its counts over a restart
(ADR-0276). The 5 seconds and the 50 places are not settings.

**Verified (2026-12-28).** `SmfSlicePlaces.*`: with the real SMF, a session that ends gives its place back, again after a 503, and so does a set-up
that the PCF refuses; the SMF before sends no `DECREASE`. The place that two sessions share, the order of the two requests and the restart are tested
on `SlicePlaces` alone.

**Rejected alternatives.** Send `DECREASE` in the release itself: an NSACF that does not answer would hold every release up, and the place would still
be lost. Let the NSACF drop places after some time: TS 29.536 has no lifetime for them, and a long session would lose its place.
