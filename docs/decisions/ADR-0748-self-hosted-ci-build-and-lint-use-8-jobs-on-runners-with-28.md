## ADR-0748: Self-hosted CI build and lint use 8 jobs on runners with 28 GiB or more

**Date:** 2026-12-06. **Status:** Accepted (user-directed, 2026-12-06: "yes open the PR").

**Context.** ADR-0582 sets the self-hosted CI parallelism from the runner's RAM: `CI_JOBS` 2 under
12 GiB, else 4. The 4 was chosen for the 15 GB lab host. The mastermindAI laptop (runners 23 and
27) has 24 cores and 30 GiB (`MemTotal` reads 30 in the preflight's own awk). On 2026-12-06, with
a CI build running on runner 27 at 4 jobs, the 1-minute load average was about 5 of 24. A
release-critical build was also queued onto the smaller mastermind-073 laptop while two runners
here sat idle. The user asked why this laptop's resources are not used.

**Decision:** A third tier in the self-hosted preflight of the `build` and `lint` jobs in
`.github/workflows/ci.yml`: `CI_JOBS=8` (and `VCPKG_MAX_CONCURRENCY=8`) when `MemTotal` is 28 GiB
or more. Below that, ADR-0582 is unchanged (2 under 12 GiB, else 4). Runners 23 and 27 also carry
a new self-hosted label `fast` (added through the REST API, 2026-12-06). No workflow targets it
yet: pinning release jobs to it would make them wait whenever this laptop is busy.

Disclosed, not measured:
- 8 is a sizing estimate, not a measured optimum. Three jobs can run at once on this laptop
  (ADR-0746): 3 x 8 = 24 compile processes for 24 cores. Peak memory per compile unit of the
  generated SBI sources has not been measured here, so the memory headroom of three concurrent
  8-job builds is an assumption. If a run swaps or is OOM-killed, lower the tier, do not remove it.
- No before/after CI timing exists yet. The first runs on runners 23/27 after merge are the
  measurement; the preflight logs `runner RAM 30 GiB -> CI_JOBS=8`.

**Rejected alternatives.**
- 8 jobs for `sanitize` too: ASan/TSan compile units need about twice the memory, and three
  sanitizer legs can land on this laptop together. It keeps 4 (ADR-0582).
- `nproc`-based parallelism (24 here): ignores memory, the failure ADR-0582 was written for.
- Raising `fuzz-nightly.yml` too: nightly, not on the release path; left at ADR-0582's tiers.
- Routing jobs to `fast` with `runs-on`: queues work behind this one laptop; the label is only
  added for a later, explicit routing decision.
