## ADR-0658: PR labels runs on pull_request: GitHub now restricts pull_request_target on public repositories

**Date:** 2026-12-03. **Status:** Accepted.

**Context.** `.github/workflows/pr-labels.yml` (ADR-0509) labels every PR by area and size and
applies the one-area-per-PR rule of `.github/CONTRIBUTING.md` (ADR-0467). It ran on
`pull_request_target`. The last successful run was on 2026-12-02 at 19:27Z (#115). Every run
since 23:59Z that day, on #111, #112 and #114, ended in `startup_failure` with no job. Re-running
was refused ("cannot be rerun; its workflow file may be broken"). The run page's annotation reads:

> GitHub restricts `pull_request_target` on public repositories by default. To allow the event
> trigger, configure an Actions policy. Learn more:
> <https://gh.io/securely-using-pull_request_target#default-policy-for-pull_request_target>

The workflow file had not changed since ADR-0509 (#32). Nothing under `.github/` changed on `main`
in that window either. The cause is a GitHub default, not this repository. Without the
`labels` check, no PR gets area or size labels, and the one-area rule is not checked. #114 was merged
on 2026-12-03 with every other check green and `labels` absent; the user was told.

**Decision:**

- `pr-labels.yml` triggers on `pull_request` (same event types: opened, synchronize, reopened,
  labeled, unlabeled) instead of `pull_request_target`. Nothing else in the job changes: the same
  pinned `actions/labeler` and `actions/github-script` steps, permissions `contents: read` and
  `pull-requests: write`, a GitHub-hosted runner, and no checkout of PR code.
- The job runs only when the PR's head repository is this repository
  (`github.event.pull_request.head.repo.full_name == github.repository`). A `pull_request` run
  from a fork gets a read-only `GITHUB_TOKEN`, so the labeler could not write labels. Without the
  guard, every fork PR would show a failed check that says nothing about the PR.

**Simplification, disclosed.** Fork PRs get no area or size labels and no one-area check: the job
is skipped for them. That rule exists for authors without write access, who send PRs from forks.
Outside contributions are not open yet (`.github/CONTRIBUTING.md`, README "Outside
contributions"), so today the gap covers no real PR. Before contributions open, one of these must
be done:

- allow `pull_request_target` through the repository's Actions policy, as GitHub's message says,
  and move the workflow back; or
- split the job in two. A `pull_request` job (read-only) computes the labels and saves them as an
  artifact. A `workflow_run` job (write token, runs `main`'s file, never PR code) applies them.

A side effect, not a gap: on `pull_request` the workflow file and `.github/labeler.yml` are read
from the PR's own branch, not from `main`. Only same-repository branches run the job, and their
authors already have write access. So a PR that edits the labeler can change its own labels, but
it gains no access its author did not already have.

**Rejected alternatives.**

- *Enable `pull_request_target` in the Actions policy, keep the workflow as it is.* Rejected for
  now. It reverses a default GitHub set for public repositories, and today it buys nothing: no fork
  PRs are accepted yet. It remains the first option above for when contributions open.
- *Run on `pull_request` with no fork guard.* Rejected: fork PRs would fail with a permissions
  error unrelated to their content.
- *Drop the `labels` check.* Rejected: the area labels drive CODEOWNERS review routing and the
  one-area rule (ADR-0467, ADR-0509).

**Verified.** The change was tested only by this PR's own `PR labels` run. On `pull_request`, a PR
runs its own copy of the workflow, so a pass means the new trigger starts, labels a same-repository
PR, and computes the size label. No fork PR was tried: none exists, and the guard is a plain
`if:` on the job.
