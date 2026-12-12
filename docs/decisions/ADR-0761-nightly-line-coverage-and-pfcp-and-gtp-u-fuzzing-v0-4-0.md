## ADR-0761: Nightly line coverage and PFCP and GTP-U fuzzing (v0.4.0 track B9)

**Date:** 2026-12-12. **Status:** Accepted (maintainer-approved 2026-12-12: "B9 as described", the
first v0.4.0 tracks).

**Context.** ADR-0572 item B9 ("Test evidence") lists no coverage measurement and libFuzzer
targets never run in CI. Half of that has since changed: ADR-0579 runs seven harnesses nightly
(Diameter, TCAP, MAP, CAP, SS7 transport, LI X2/X3). None of them reaches a 5G user-plane codec,
and `tests/fuzz/CMakeLists.txt` named PFCP as a deferred item. Line coverage has never been
measured, so no coverage figure can be quoted.

**Decision:**
- *Coverage.* `ci.yml` gets a `coverage` dispatch input. With it, the sanitize matrix gains a third
  leg, `coverage`: gcc `--coverage`, Debug, no sanitizer, the same service containers and the same
  ctest step as the sanitizer legs (`--timeout 300`). A "Coverage report" step then runs gcovr
  8.x over `nfs/`, `libs/` and `bss/`, excluding `libs/*-generated` (asn1c and OpenAPI output) and
  `tests/`. It runs even when a test failed and says so in the step summary. The artifact holds a
  text summary, JSON summary, Cobertura XML and an HTML report, kept 30 days.
  `.github/workflows/coverage-nightly.yml` dispatches it on main at 22:00 UTC. A coverage run has
  its own concurrency group, so it neither cancels nor is cancelled by a push run on main.
- *Fuzzing.* Two harnesses join the nightly:
  - `fuzz_pfcp`: the PFCP header, the IE region, one level of grouped IEs, every pfcp-core IE value
    decoder, and the IPFilterRule parser.
  - `fuzz_gtpu`: the UPF's N3 parser `upf::uplink::parse` and `SessionTable::route`. It aborts if a
    parse returns Ok with `payload_offset > end` or `end` past the datagram, the bounds the datapath
    slices the T-PDU with.

**Rejected alternatives.**
- *A separate coverage workflow with its own copy of ci.yml's service containers and schema steps.*
  That is several hundred duplicated lines that would drift; dispatching ci.yml reuses them.
- *Coverage in every PR run.* It would add a fourth heavy leg (about the size of a sanitizer leg)
  to every PR, and the runners are already the bottleneck.
- *A daily cron in ci.yml itself.* `ci.yml`'s schedule also turns on the full clang-tidy sweep
  (`FULL_LINT`), a 6-hour job.
- *Clang source-based coverage (llvm-cov).* It is more precise, but needs a clang build of all
  dependencies through vcpkg. gcc and gcov reuse the toolchain and vcpkg cache the CI already has.

**Disclosed.**
- No CI coverage number exists yet; the first nightly produces it. A one-off local baseline was
  measured on MASTERMIND-007 on 2026-12-12. It measures less than CI would, because services were
  missing.
  - Setup: main `a3ccd79c` (same tree as `00c85bad`), Debug, gcc 15.2 `--coverage`, without
    `-fprofile-update=atomic`.
  - Services: Postgres ×3 (the charging database built as CI does) and Valkey. No Doris, Kafka, LI
    Postgres or NWDAF training sidecar.
  - Tests: `ctest -j1` with the 21 Doris-backed tests excluded by name. 1,603 of 1,696 passed and 39
    were skipped.
    - The 54 that did not pass all trace to missing services: the CHF (16), NWDAF (21) and ADRF (14)
      exit at start-up without Doris; one needs pyyaml; one needs Valkey on CI's port.
    - One more was a load flake that passed when re-run alone.
  - gcovr 8.9, same filters as this ADR:
    - lines 58.0% (59,900 of 103,296), functions 57.9% (6,081 of 10,500), branches 28.9%;
    - `nfs/` 59.8% of lines, `libs/` 52.8%, `bss/` 89.3%;
    - lowest: `nfs/li-admf` 25% (no LI Postgres), `libs/sbi-core` 32%, `nfs/chf` and `nfs/nwdaf`
      34% (no Doris).
  - gcov reported negative hit counts in 4 files: counter races in multithreaded code. The CI leg
    therefore adds `-fprofile-update=atomic`.
- Coverage counts only what ctest exercises. Tests skipped for a missing datastore or numpy (e.g.
  `nwdaf_fl_python_tests`) lower it.
- A push to main does not cancel a nightly coverage run, but the coverage leg still needs the
  `build` job of its own run to pass first (`needs: build`).
- Still not fuzzed: the NGAP (asn1c APER) and NAS decoders, and the SMF/UPF message-level PFCP
  handling above pfcp-core's decoders.

**Verified.**
- Both harnesses built locally with clang++-22 (`-fsanitize=fuzzer,address,undefined -O1`) and ran
  120 s each from an empty corpus, on 2026-12-12, with no crash, leak or timeout:
  - `fuzz_pfcp`: 2,267,696 runs, cov 565, ft 3,641, 433 corpus entries.
  - `fuzz_gtpu`: 77,360,118 runs, cov 70, ft 114, 29 corpus entries.
- Both workflow files parse as YAML.
- The coverage leg has not run yet: it runs on the first dispatch after merge, and its result goes
  in the PR.
