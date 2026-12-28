## ADR-0954: Background work goes on after a store restarted

**Date:** 2026-12-28. **Status:** Accepted. Found in the v0.4.0 pilot, for v0.4.0.

**Context.** In the pilot Valkey was restarted while the core was working. The next command on each open connection throws
`sw::redis::ClosedError`. In a request handler that is a 5xx answer; in a background thread that does not catch it, the C++ runtime ends the process. The
ADRF ended 4 seconds after the restart, and the NWDAFs had no data store until it was started again by hand. Its two sweep threads take a lease in Valkey, and neither had
that call in its `try`.

**Decision.**

1. `sbi_core::keep_running` (`libs/sbi-core/include/sbi_core/background.hpp`) runs the whole loop of a background thread. When it throws, it logs a
   warning and starts the loop again after a second; it ends when the loop ends or the process stops.
2. The ADRF's lifetime reaper and retrieval-window sweeper run in it. The thread that sends the records of a new retrieval subscription reads the
   store inside its `try` now.
3. In the NWDAF these run in it: the notifications, the QOS_MON subscription, the UE_COMMUNICATION collection and the set-up of the OAM collection. What they
   have to keep, such as the claim of a collection and the address of a subscription at the SMF, lives outside of the loop.

**Read, not changed.** The background threads of all NFs were read for the same fault. Those of the CHF, AMF, MFAF, UDSF, UDR and MMSC that use a
store catch it. The others keep their data in memory. The worker of the PCF for traffic influence and the area reports of the NEF have no `catch`; they use
no store that can restart, but an answer of a peer that they cannot read could still end them (by reading; not seen).

**Not done (disclosed).** Nothing starts an NF again that has ended; that is the task of Compose, Kubernetes or systemd, and the load run uses none of them. After
an error the work of that round is lost, for example the notifications that were due.

**Verified (2026-12-28).** `KeepRunning.*` for the helper. `StoreRestart.TheAdrfSurvivesARestartOfValkey` with real NRF and ADRF processes and a relay
before Valkey that closes all connections six times: both threads fail and go on, and the ADRF answers after it. The ADRF from before this change ends
at the second one with `sw::redis::ClosedError`. The loops of the NWDAF are not tested with a store that restarts.

**Rejected alternatives.** Catch around each call: the same omission can come back with the next call. Ignore the error in the Valkey client: a lease
that was not taken would look like one that was.
