## ADR-0799: Integration tests wait for NF readiness on the scaled deadline everywhere

**Date:** 2026-12-14. **Status:** accepted (maintainer approved the start-up-flake fixes, 2026-12-13).

**Context.** CI's build and sanitizer jobs keep failing one or two integration tests with "udr never
became reachable" (train #201 build attempt 1: `UdmSdmGapClosure228Integration` and
`UdmSdmGapClosure236Integration`; #174 asan attempt 1: two UDR waits and one NEF wait). An automatic
retry passes each time. ADR-0617 already added `nf_test::wait_until_ready` in
`tests/integration/spawn_guard.hpp`: a deadline, not an attempt count, multiplied by
`readiness_timeout_scale()` (ASan 3x, TSan 5x, or `TEST_READINESS_TIMEOUT_SCALE`). Only 3 test files
used it. 57 others still had their own `wait_reachable` that tried `max_attempts` times with a 100 ms
sleep: an unscaled bound (5 s for 50 attempts) whose wall-clock length also depends on how long each
failed connect takes.

**Decision.** In those 57 files, `wait_reachable` keeps its signature and its request, and now
returns `nf_test::wait_until_ready(probe, 100 ms x max_attempts)`, the same as the 3 files already
converted. Test behaviour is unchanged in a plain build (the same 100 ms poll and base bound); in
sanitizer builds the bound grows with the ADR-0617 scale.

**Disclosed.**
- This removes the unscaled bound as a cause; it does not prove it was the only cause. The UDR opens
  83 PostgreSQL connections at start (one per store class), which lengthens its start-up under load;
  a connection pool for the UDR is the second, separate fix (its own PR and ADR).
- Verified so far: clang-format-18 on all 57 files, and `-fsyntax-only` of
  `test_udm_sdm_gap_closure_228.cpp` and `test_udm_sdm_gap_closure_236.cpp` against the main build's
  compile database. The full compile and test run is CI's (train).

**Rejected alternatives.**
- *Raise the attempt counts.* Rejected: still unscaled, and it slows the failure path of plain
  builds too.
- *Retry the whole test in CI.* Rejected: hides real start-up regressions.
