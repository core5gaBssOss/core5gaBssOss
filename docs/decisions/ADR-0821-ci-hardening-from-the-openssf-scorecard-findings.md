## ADR-0821: CI hardening from the OpenSSF Scorecard findings

**Date:** 2026-12-19. **Status:** Accepted (user-approved 2026-12-19, "1. yes go ahead"). Amends ADR-0509 "Code scanning".

**Context.** The README shows our OpenSSF Scorecard result: 4.4 out of 10 on 2026-12-19. Three of the
checks at 0 can be fixed in the workflows: Token-Permissions, Pinned-Dependencies and SAST. CodeQL's
default setup, enabled by ADR-0509, is `not-configured` in the repository settings today. Why it is
off is not recorded.

**Decision.**

| Check | Change |
|---|---|
| Token-Permissions | Every workflow's token is read-only at the top. Only the job that writes gets the write permission it needs (`ci-auto-retry`, `coverage-nightly`, `pr-labels`). `ci.yml` had no setting and now has `contents: read`. |
| Pinned-Dependencies | `actions/checkout` and `actions/cache` are pinned by commit SHA, as the other actions already were. CI's service images are pinned by digest. |
| SAST | `.github/workflows/codeql.yml` runs CodeQL on pull requests, on `main` and weekly, for C/C++, Python, JavaScript/TypeScript and the workflows. GitHub-hosted runners, so the lab machines get no extra load. |

**Disclosed.**

- C/C++ is analysed without building it, and the generated sources are not in the repository. Code
  that depends on them is analysed less precisely.
- A pinned action or image gets no updates until a maintainer changes the pin. Dependabot's update
  PRs stay off (ADR-0566).
- Still not pinned, so that check will not reach 10: the base images of the Dockerfiles, and the
  `pip` and `apt` installs. A pinned base image would also stop receiving its security updates on
  a rebuild.
- Scorecard looks at the last 30 commits for SAST, so that score rises over time.
- The new score is not known until Scorecard runs on `main` after the merge.

**Unchanged.** Dependency-Update-Tool stays at 0 by decision (ADR-0566). Maintained, Code-Review and
CII-Best-Practices need time, a second reviewer and a registration by the maintainer.

**Rejected alternatives.**

- *Turn Dependabot update PRs back on.* The user ruled this out in ADR-0566.
- *CodeQL default setup again.* It is a repository setting: it was lost once in a transfer (ADR-0510)
  and is off again now. A workflow file is versioned and reviewed.
- *CodeQL with a full C++ build.* It takes hours on the lab runners.
