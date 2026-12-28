## ADR-0948: The NWDAF stops in seconds although a peer or a query does not answer

**Date:** 2026-12-28. **Status:** Accepted. Found by the set-up of the v0.4.0 run and by a CI test on the same day, for v0.4.0.

**Context.** Both NWDAFs of the run needed 10 to 38 s to stop, and `LiNwdafEndToEnd` failed in CI because its NWDAF was still there 10 s after
SIGTERM. The log of the run shows one of them stuck for the 30 s that a request may take, from the moment the other one was told to stop. No
stack was taken of either, and three local runs of the test were quick. The code has two places that can wait like this:

- **A peer that stops too.** Its socket still takes the connection, but nothing reads it. The request ends after 30 s, and most threads
  of the NWDAF share one lock around it.
- **A query of the feature store.** The NWDAF computes the features in Doris, on a busy machine for longer than 10 s. Nothing could end that.

**Decision.** With the signal to stop:

1. All requests of the NWDAF's HTTP clients together, those under way too, have 3 s (`sbi_core::http2::Client::stop_soon`). After that each
   one fails at once. The last messages to peers that answer take milliseconds.
2. The connections to the feature store are shut down. The query under way fails at once and no new one starts. The next start computes the
   features from where the last complete refresh ended, as before.
3. A collection that had not begun does not begin during the stop. Each of them had still sent a first request, one after the other.

The tests of the usage pipeline also use the Doris port that the NWDAF is told. They looked at 9030 only, which is not the port in CI, so CI had
skipped them. Their first run there failed: the Python environment of the CI machines is older than the `onnxruntime` line in
`nfs/nwdaf/training/requirements.txt`, and the step that renews it did not look for that module. It does now.

**Not done (disclosed).**

- Only the NWDAF sets the limit. Other NFs still wait up to 30 s for a peer that hangs while they stop. For the CHF and the SMF a last request can be
  worth the wait, so that needs its own decision.
- What was not ended at a peer after 3 s stays there, as after a crash, also at a healthy peer whose turn came after one that hangs.
- That one of the two is what stopped the CI test and the run is likely, not proven.

**Verified (2026-12-28).** `NwdafShutdown.SigtermDoesNotWaitForAPeerThatNeverAnswers` and
`NwdafUsagePipeline.AQueryWithoutAnEndDoesNotHoldUpTheStop` pass, with real programs and Doris. With a peer that never answers the NWDAF
stops in 4 s; before the change it needed 60 s in the same test. With a query that has no end it stops in less than 1 s. The other tests of the usage
pipeline and `LiNwdafEndToEnd` pass too.

**Rejected alternatives.** 2 s for each request: tried, and the stop took 11 s, because several requests in a row went to the same dead peer.
A longer wait in the test: the run has the same fault. `SIGKILL` after a while: it loses the messages that end subscriptions. A read timeout
for Doris: a refresh of a large table may take minutes.
