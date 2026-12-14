## ADR-0779: A spawned NF that ignores SIGTERM fails the test instead of hanging it

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved 2026-12-13, test infrastructure, one subsystem).

**Context.** Integration tests start real NF processes through `nf_test::SpawnedProcess`
(`tests/integration/spawn_guard.hpp`, ADR-0242). Its teardown was `kill(SIGTERM)` followed by an
unbounded `waitpid()`. A child that does not exit after SIGTERM therefore hangs the test binary
until something else kills it. In CI that is ctest's `--timeout` (120 s in the build leg, 300 s in
the sanitizer legs, `.github/workflows/ci.yml`), which reports a bare "Timeout" without naming the
process; locally, 11 of the 41 `gtest_discover_tests` suites in `tests/integration/CMakeLists.txt`
(`integration_tests` among them) set no `TIMEOUT`, so the run hangs indefinitely. ADR-0778 measured
the local case: a TSCTSF whose heartbeats ignored the stop request made one test run
take 540.93 s, until the process was killed by hand. As the NRF lifecycle threads move to joined
`std::jthread`s (ADR-0757 and its follow-ups), "does not exit after SIGTERM" becomes the failure mode
of a shutdown regression, and it should fail CI quickly, naming the cause, not hang it.
`SpawnedProcess` is defined once (no copies elsewhere in `tests/`); 145 test sources include it.

**Decision:**
- `SpawnedProcess::reap()` sends SIGTERM, then polls `waitpid(WNOHANG)` every 20 ms until
  `nf_test::teardown_timeout()`. If the child has not exited by then it is SIGKILLed and reaped, and
  the test fails through `ADD_FAILURE()` with the pid and the bound ("did not exit within N ms of
  SIGTERM; it was SIGKILLed").
- `teardown_timeout()` is a 10 s base (`kTeardownTimeoutBase`) scaled like the readiness waits
  (ADR-0617: `TEST_READINESS_TIMEOUT_SCALE`, else 3x under ASan and 5x under TSan). NFs here exit
  about 1.1 s after SIGTERM in a Debug `--coverage` build (ADR-0778), so a healthy but slow shutdown
  is not mistaken for a hang.
- The failure is non-fatal (`ADD_FAILURE`, not `FAIL`), because it is raised from a destructor; the
  test is still reported as failed.
- `spawn_guard.hpp` now includes `<gtest/gtest.h>`; every one of its users is a GoogleTest test.
- New test binary `spawn_guard_tests` (`tests/integration/test_spawn_guard.cpp`) with a helper child
  `spawn_guard_test_child` that ignores SIGTERM when `SPAWN_GUARD_TEST_IGNORE_SIGTERM=1`. It spawns no
  NF.

**Disclosed.**
- *`wait_for_exit()` is still unbounded.* It is for children expected to finish on their own
  (`test_hello_nf_registration.cpp`, `test_nf_profile_address.cpp`, which bound their own wait
  first), not for teardown, and is unchanged.
- *A teardown that hits the bound adds `teardown_timeout()` to the test's time* before it fails:
  10 s in a plain build, 30 s under ASan, 50 s under TSan, per hung NF, one after another. A test
  with several hung NFs could still reach CI's ctest `--timeout` (120 s plain, 300 s sanitizers)
  first; with one hung NF it fails well inside it.
- *SIGKILL skips the NF's own exit path*, so a killed NF leaves no coverage data and flushes nothing.
  That is the point at which the test has already failed.
- *The child's exit status is not checked* by the teardown, as before.

**Rejected alternatives.**
- *Rely on ctest's timeout.* It kills the whole test binary and reports "Timeout" without saying
  which process hung; it takes 120-300 s in CI; and 11 suites set no per-test `TIMEOUT`, so a local
  run without `--timeout` hangs (ADR-0778's 540 s run).
- *SIGKILL immediately instead of SIGTERM.* It would stop exercising every NF's SIGTERM shutdown
  (ADR-0353), which is what the ADR-0757 series tests.
- *A `FAIL()` / exception from the destructor.* Fatal assertions return from the current function
  only and cannot be used in a destructor; throwing from a destructor terminates the process.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch:
- `ctest -R SpawnGuard`: 2 of 2 passed. A child that ignores SIGTERM was SIGKILLed at the bound and
  the teardown reported exactly one non-fatal failure (test 10.03 s); a child that honours SIGTERM
  was reaped with no failure (0.04 s).
- The same test with `reap()` put back to main's unbounded `waitpid()` (and `teardown_timeout()` kept
  so the test compiles): the first test hung until ctest's 120 s `TIMEOUT` (`Timeout 120.11 sec`);
  its child was then removed by the parent-death signal (ADR-0242's `PR_SET_PDEATHSIG`), none left.
- Every target that includes the header was rebuilt (no errors, no warnings from `spawn_guard.hpp`),
  and 86 tests over 11 suites (NSSF, BSF, EIR, GMLC, LMF, TSCTSF, hello-nf, NF profile address, NRF
  gap closure, NRF heartbeat, SpawnGuard) passed with the bounded teardown, none reporting it; one,
  `TsctsfEndToEnd.GpsiOnlyQosRequestReachesThePcfOfThePduSessionThroughTheTsctsf`, first failed
  because the UDR's test PostgreSQL was not running and passed once it was.
