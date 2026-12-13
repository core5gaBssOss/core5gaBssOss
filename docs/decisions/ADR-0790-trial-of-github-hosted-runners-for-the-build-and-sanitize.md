## ADR-0790: Trial of GitHub-hosted runners for the build and sanitize jobs

**Date:** 2026-12-13. **Status:** Accepted for a trial (user: "go ahead", 2026-12-13). Push and PR runs are unchanged.

**Context.** CI capacity limits the project. Each code PR needs a build and two sanitizer legs,
about 2.5 runner-hours. On 2026-12-13, 16 PRs were queued behind 3 self-hosted runners that take
`5gc-lab` jobs, all on the developer's own machines (ADR-0572 B10). ADR-0363 (2026-09-14) moved CI off
GitHub-hosted runners: the free tier then gave 2 vCPU / 7 GB, which needed the `-j2`/`-j1` caps
(ADR-0222/0225/0229), took 1.5-2 h per run and had runners die mid-job. The repository is public, so
standard GitHub-hosted runners carry no minute charge and run jobs in parallel. Their current size for
public repositories has not been checked here; the trial logs it.

**Decision.**
- `ci.yml` gains a `workflow_dispatch` input `hosted` (default false). When it is true, `build` and
  `sanitize` run on `ubuntu-latest`. Otherwise they keep
  `[self-hosted, linux, x64, 5gc-lab]`, so push, pull_request and schedule runs are unchanged.
- In that mode, a hosted runner with 14 GiB or more builds with `CI_JOBS=4` in `build` and
  `CI_JOBS=2` in the sanitizer legs (and the same `VCPKG_MAX_CONCURRENCY`). The step logs the runner's RAM and CPU count.
- The trial is one dispatch of this branch (`gh workflow run CI --ref ci/hosted-runner-trial -f hosted=true -f full_lint=false`).
  Its wall time, its pass/fail and the logged runner size decide the next step: hosted runners for
  PRs, a hybrid, or no change. That step gets its own ADR.

**Disclosed.**
- Hosted runners start cold: no ccache and no persistent vcpkg binary cache, beyond what the existing
  `runner.environment == 'github-hosted'` steps restore through `actions/cache`. The first run may
  approach the 240-minute job timeout (ADR-0468).
- `lint` stays on the self-hosted `5gc-lab-small` runners.
- Nothing has been measured yet. This ADR records the switch, not a result.

**Rejected alternatives.**
- *Flip `runs-on` for every run now.* That's untested at today's build size, and it would risk every
  PR's CI on one guess.
- *A second workflow file for the trial.* It would duplicate about 1,300 lines that would drift from `ci.yml`.

**Trial 1 (run 49101819729, 2026-12-13, all legs at -j4).** The hosted runner reported 15 GiB RAM and
4 CPUs. `build` (full build plus the whole ctest suite with its service containers) passed in 140 min
(11:21-13:41Z); the same job takes about 80 min on the self-hosted runners. The `asan-ubsan` leg lost its
runner 6 minutes in ("The runner has received a shutdown signal", exit 143) while compiling
`sbi_generated` at -j4: most likely memory, not measured. The sanitizer legs now build at -j2.
