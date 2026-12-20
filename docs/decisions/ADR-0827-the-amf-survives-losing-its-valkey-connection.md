## ADR-0827: The AMF survives losing its Valkey connection

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** On the v0.3.3 main run (2026-12-20) the AMF ended with an uncaught
`sw::redis::ClosedError` when the UEs were stopped, after Valkey had been restarted. When a gNB
association closes, the AMF saves each UE's downlink NAS COUNT to Valkey (ADR-0754). That code is
outside the try block that protects message handling (ADR-0666), on a thread of its own, so the
exception ended the process and every other gNB's N2 with it.

redis++ opens a lost connection again, but only after one command has failed on it. With a pool,
each connection fails once.

**Decision:**

1. A failure to save one UE's COUNT is logged, and the association goes on closing.
2. `RedisRouter::with_idempotent` repeats a command after a lost connection, at most 16 times, not
   after a timeout. The AMF's security context store and UE ID index use it for everything that may
   safely run twice. The counter increments (`next_uplink_count`, `next_downlink_count`,
   `allocate_tmsi`) do not.

**Not covered (disclosed).**

- If Valkey is still away when the gNB leaves, the COUNT is lost. The UE's next message is then
  answered with a COUNT it has already seen, which it rejects, and it has to register afresh.
- An increment still fails once per lost connection; the message being handled is dropped and the UE
  sends it again.
- Other NFs keep their own handling: a failed command answers 500 for that request.

**Rejected alternatives.**

- Repeat every command: an increment whose answer was lost would count twice.
- A catch around the whole association thread only: it would leave the gNB and its UEs registered
  with a socket that no longer exists.

**Verified.** `AmfValkeyRestart.AGnbLeavingAfterValkeyDroppedItsClientsDoesNotEndTheAmf`: the
real AMF with a real Valkey that drops its clients, then the gNB leaves. The AMF goes on and the
UE's registration update is answered with the next COUNT. The AMF before this change ends with the
`ClosedError` of the main run. The other 11 tests of that file pass. Losing Valkey for longer was
not tested.
