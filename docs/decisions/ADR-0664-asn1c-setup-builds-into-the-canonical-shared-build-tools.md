## ADR-0664: asn1c setup builds into the canonical shared build-tools path under a lock, so two runners on one machine stop rebuilding each other's asn1c

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** On a self-hosted runner, `build-tools` in the workspace is a symlink to
`$HOME/.cache/5gc-ci/build-tools` (ADR-0363), so all runners on one machine share one asn1c build.
mastermindAI runs two runners (ADR-0644): `actions-runner` and `actions-runner-small`.

Before this ADR, `scripts/setup-asn1c.sh` and `scripts/setup-asn1c-aper.sh` built into
`<workspace>/build-tools/...`, the path through the symlink. asn1c compiles that path into its
binary as its skeleton directory. The reuse rule (ADR-0598) accepts a cached build only if that
path is the current one.

On 2026-12-04 both cached binaries carried
`/home/mastermindai/actions-runner/_work/.../build-tools/asn1c{,-aper}/share/asn1c`. A job on
`actions-runner-small` therefore saw a foreign build. It ran `rm -rf` on the shared prefix and
work directory and rebuilt them. The next job on `actions-runner` did the same in the other
direction.

When two such jobs overlapped, one deleted the other's sources mid-build. #118's lint job then
failed with `opening dependency file .deps/asn1c_C.Tpo: No such file or directory` (run
47255746972). This is the "asn1c cache race" that had recurred since the shared runners started.

**Decision.** Both scripts change in two ways.

1. **Canonical path.** `BUILD_TOOLS_DIR` is the resolved path, `cd -P build-tools && pwd`. Every
   runner on a machine then computes the same prefix, and a build made by one is reused by the
   others.
2. **Lock.** Each script takes `flock` on `build-tools/.asn1c.lock` or `.asn1c-aper.lock` before
   the reuse check. A second caller waits for the build in progress, then finds it reusable.

Where `build-tools` is a plain directory (GitHub-hosted runners, the Docker builder, a dev
checkout) the resolved path is the same as before. Only the lock is new there.

Disclosed limits:

- **One more rebuild.** The cached builds on mastermindAI carry the old per-runner path, so the
  first run after this merges rebuilds each asn1c once, now under the lock.
- **Deletion while in use.** The lock covers the setup scripts only. A rebuild could still remove
  asn1c while another job's code generation is running it. With one canonical path no rebuild is
  triggered by the runner identity any more; only a commit bump or missing skeletons trigger one.
- **Local filesystem only.** `flock` needs the build-tools cache on a local filesystem, which it
  is on every runner here.

**Rejected alternatives.**

- *Per-runner build-tools directories.* This doubles the asn1c builds per machine, and keeps the
  shared cache's purpose (ADR-0363) only in name.
- *A lock without the canonical path.* The builds would no longer collide, but each runner would
  still rebuild on every switch, one after the other.
- *Retrying the failed job.* It hides the race and costs a run each time.

**Verified** (2026-12-04):

- The per-runner path in the cached binaries is checked on mastermindAI (`grep -ao` on both).
- Both workspaces' `build-tools` are symlinks to the same cache directory.
- Both scripts pass `bash -n`.
- The scripts were not run locally; running `setup-asn1c-aper.sh` outside CI was denied in this
  session. CI on this PR is their first run.
