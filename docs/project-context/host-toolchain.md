# Lab host toolchain: inventory and disaster-recovery runbook

Written 2026-10-11, after the lab laptop crashed mid-CI and the repository was restored from a
snapshot onto a fresh **Ubuntu 26.04.1 LTS** (kernel 7.0). The machine had been Ubuntu 24.04.
Nothing outside the repo survived: no compiler, no CMake, no vcpkg, no ccache, no asn1c, no
GitHub Actions runner, no Docker images. This file is the record that lets the next restore be
mechanical. The executable form is `scripts/host-setup/setup-lab-host.sh`; keep the two in sync.

## What the crash took down

- **CI run 38057786320** (PR, `chore/token-optimization` @ `116b8ee`): `lint` passed (4 h 18 min),
  `build` compiled and configured cleanly, then died in **Test** with *"The self-hosted runner lost
  communication with the server"*. That failure is the crash, not a code defect; the commit has not
  actually been tested yet.
- **CI run 38128541443** (weekly `schedule` full sweep on `main`): all four jobs **queued** waiting for
  a runner labelled `5gc-lab`. It and every later run will wait until a runner is re-registered.

## Inventory (where each item lived, how it is restored)

| Item | Pre-crash (24.04) | Restore on 26.04 | Source of truth |
|---|---|---|---|
| C/C++ compiler | GCC 13.3.0 (`/usr/bin/c++`, `build/CMakeCache.txt`) | **GCC 15.2**, the 26.04 default (user decision 2026-10-11), for all NF code, everywhere -- including asn1c's own compiler build (see the asn1c row below for why that needed a build-flag fix, not a different compiler, as of ADR-0483). `g++-13` stays installed but unused. | CMakeCompilerId of old build; ADR-0483 |
| clang | clang-18 (UPF XDP program; `find_program(clang clang-18)`) | apt `clang-18` (still in 26.04 archive, 18.1.8) | `nfs/upf/CMakeLists.txt` |
| clang-tidy / clang-format | `-18` pinned | apt `clang-tidy-18`, `clang-format-18` | `ci.yml` lint job |
| CMake | **4.4.0** in `~/.local/build-tools-venv` (not distro) | venv `pip install cmake==4.4.0` (distro is 4.2.3) | ADR-0452 |
| Ninja | apt `ninja-build` | apt (1.13.2) | `ci.yml` |
| ccache | 4.14 static in `~/.local/bin`, 20 GB, dir `~/.cache/5gc-ci/ccache` | apt `ccache` 4.12.3 is sufficient | ADR-0363 |
| vcpkg | `~/vcpkg` (dev) + `~/.cache/5gc-ci/vcpkg` (CI), both at `builtin-baseline` | script clones both at the baseline | `vcpkg.json`, `ci.yml` |
| vcpkg binary cache | `~/.cache/5gc-ci/vcpkg-cache` (~470 archives) | **lost** -- first configure rebuilds every port (hours) | ADR-0363 |
| asn1c 0.9.29 + APER patch | `build-tools/asn1c` (backup has it, 44 MB) | `scripts/setup-asn1c.sh` (needs autoconf/automake/libtool, bison, flex). **Built with `CFLAGS="-g -O2 -fno-strict-aliasing"`**, every GCC version -- vanilla asn1c 0.9.29's own `libasn1fix/asn1fix_constr.c` has a real strict-aliasing UB (three nominally-distinct-but-identical anonymous `TQ_HEAD()` struct types aliased through `(void*)`) that GCC 15.2's optimizer exploits into a segfault generating the NGAP codec from `specs/NGAP/ngap-17.9.asn`; GCC 13.3 happened not to exploit it (the pre-crash Aug-7 binary silently avoided this only because it predates the GCC-15 move and `setup-asn1c.sh` is idempotent, not because GCC 13 is specially safe). `-fno-strict-aliasing` fixes it on any compiler version, so no compiler pin is needed. Reproduced and root-caused (gdb backtrace) on this host 2026-10-12. | ADR-0030/0031/**0483** |
| libpq build deps | bison, flex | apt | ADR-0054 |
| NF system libs | libsctp-dev, libbpf-dev, libcap-dev | apt (+ libelf-dev, zlib1g-dev for libbpf) | `ci.yml` |
| sbi-codegen | jinja2, pyyaml | in build-tools venv (PEP 668 blocks bare `pip` on 26.04) | `tools/sbi-codegen/requirements.txt` |
| NWDAF training | `~/.local/nwdaf-training-venv` | script creates it | ADR-0369 |
| Docker | **Docker CE** 29.9.0 from download.docker.com (`/etc/apt/sources.list.d/docker.sources`), compose plugin 5.6.0, buildx plugin 0.38.0, user in `docker` group | `docker-ce docker-ce-cli containerd.io docker-buildx-plugin docker-compose-plugin`; re-login. **Never** add Ubuntu's `docker.io`/`docker-compose-v2`/`docker-buildx` on top: on 2026-10-11 the first version of the setup script did, and apt removed `docker-ce` + `containerd.io` (recovered with `apt-get remove docker.io containerd` then reinstalling Docker CE). The script now picks Docker CE whenever its repo is configured. | ADR-0452 |
| Docker images | 31 Dockerfiles `FROM ubuntu:24.04` (builder + runtime), compose `pki-init` on `ubuntu:24.04` | **moved to `ubuntu:26.04`** so host and images are the same OS and compiler (user decision 2026-10-11). Runtime packages renamed in 26.04: `libxml2` -> `libxml2-16`, `libelf1` -> `libelf1t64`. Upstream images unchanged: `postgres:16` (postgres-chf, Debian-based) and `node:22-alpine` (GUI web build stage only). All images rebuild. | `deploy/docker/*.Dockerfile`, `docker-compose.yml` |
| UPF diagnostics | tcpdump, ip, bpftool; setcap'd copies `build/ip-priv`, `build/tcpdump-priv` | apt; re-copy from 26.04's `/usr/sbin` and re-run setcap manually (verified 2026-10-11: the restored copies carry **no** `security.capability` xattr, and are 24.04 binaries) | ADR-0043 |
| Narrow sudoers | `NOPASSWD` for exactly `/usr/sbin/ip`, `/usr/sbin/bpftool`, `/usr/sbin/setcap` | **manual**, user decision (`visudo`) | ADR-0043 |
| GitHub runner | `~/actions-runner`, 2.337.0, labels `self-hosted,linux,x64,5gc-lab`, started with `nohup` | **manual** (needs a registration token) -- see below | ADR-0363 |
| gh CLI | (not recorded) | apt `gh` | -- |
| git push credentials | (not recorded pre-crash; likely a cached credential helper) | **lost** -- restored git has no credential helper at all, so even `gh`-authenticated pushes fail; see "git/gh credential restore" below | this session, 2026-10-12 |

## Restore order

1. `sudo scripts/host-setup/setup-lab-host.sh system`, then log out/in (docker group).
2. `scripts/host-setup/setup-lab-host.sh user` (no sudo; vcpkg clones + asn1c build).
3. Put `~/.local/build-tools-venv/bin:~/.local/bin` first on `PATH` (`~/.bashrc`).
4. `scripts/host-setup/setup-lab-host.sh verify` -- must print no `MISS`.
5. Reconfigure from scratch: the restored `build*/` trees hold GCC 13.3 objects, a vcpkg tree built on
   24.04, and binaries linked against 24.04's system libraries -- none of it is reusable. On
   2026-10-11 `build/` was moved to `build-u24/` (reference only; `build-asan`, `build-tsan`,
   `build-release`, `build-fuzz` are equally stale). Build detached (skill `5gc-build-and-verify`).
6. Runner: download `actions/runner` into `~/actions-runner`, then
   `./config.sh --url https://github.com/core5gaBssOss/core5gaBssOss --token <token> --labels 5gc-lab`
   (token: repo Settings -> Actions -> Runners -> New, or `gh api -X POST repos/<repo>/actions/runners/registration-token`).
   Remove the dead `5gc-lab` runner entry in the same page. Prefer `sudo ./svc.sh install && sudo ./svc.sh start`
   over `nohup` so it survives reboot (ADR-0363 disclosed this was never done).
7. Re-run CI run 38057786320's failed jobs.

## git/gh credential restore (2026-10-12)

Discovered this session, not covered by `setup-lab-host.sh` (the device-code login step is
interactive and cannot be scripted with a secret baked in): after the restore, `git push` over
HTTPS failed with `fatal: could not read Username for 'https://github.com'` -- the previous
credential helper did not survive the crash, and the repo was never re-authenticated.

1. `gh auth login` -- device flow (prints a one-time code + `https://github.com/login/device`;
   a human must open that URL and enter the code). Logged in as `prajithparan`, default scopes
   `gist, read:org, repo`.
2. `gh auth setup-git` -- wires `gh` in as git's credential helper. Without this step `git push`
   still fails the same way even though `gh auth status` shows logged in; `gh` login alone does not
   configure git.
3. First push after that was still rejected: `refusing to allow an OAuth App to create or update
   workflow '.github/workflows/ci.yml' without 'workflow' scope` -- any push whose diff touches a
   file under `.github/workflows/` needs the `workflow` OAuth scope, which `gh auth login`'s default
   scope set does not include.
4. `gh auth refresh -h github.com -s workflow` -- second device-code flow, additive (keeps the
   existing scopes and adds `workflow`). After this, `git push` succeeded.

Net: on a freshly restored host, a push that touches `.github/workflows/*` needs steps 1+2+4, not
just 1+2; a push that doesn't touch workflow files only needs 1+2.

## Docker image rebuild strategy (2026-10-12, in progress -- see ADR-0482/commit `d8e7910` for the
## ubuntu:26.04 migration itself)

The 32 `docker compose build`-able services (31 project Dockerfiles; `nwdaf`/`nwdaf-mtlf` share one)
all moved `FROM ubuntu:26.04` but, per that commit's own disclosure, were **not** rebuilt as part of
the migration commit -- only the Dockerfiles were edited. Rebuilding them is what actually proves the
migration, and is the long step after a crash restore (cold vcpkg-bincache, same as the host build).

Observed approach, in two phases:
1. **Build the first image (`nrf`) alone, serially.** Every Dockerfile shares one `vcpkg.json`
   manifest and the same BuildKit cache-mount ids (`vcpkg-bincache`, `ccache`, both
   `sharing=locked`), so the first image's vcpkg port compiles (boost, openssl, protobuf, onnxruntime,
   ...) populate the cache the other 31 images will then reuse. Building it alone also avoids 8+
   concurrent cold vcpkg bootstraps competing for the same lock from an empty cache.
2. **Build the remaining images with bounded parallelism**, once the first is done:
   `COMPOSE_PARALLEL_LIMIT=3 docker compose build --parallel <remaining services>`. Limit chosen for
   an 8-core / ~14 GB host: the `apt-get`/`git clone`/asn1c-build setup stages in each Dockerfile are
   I/O/network-bound (near-0% CPU use observed during them, confirmed with `top` -- not a stall), so
   running several of those concurrently is close to free wall-clock time; the actual `cmake --build`
   step is the CPU/RAM-heavy part, and `sharing=locked` on the cache mounts naturally serializes that
   part across the parallel builds anyway, so parallelism here mainly overlaps the cheap setup
   stages, not the expensive compile ones. A higher limit risks OOM on the heavier linkers (`chf`,
   `nwdaf` link ONNX Runtime).
3. Per-image pass/fail is checked after the fact with `docker images -q 5gc-r19-<service>` for each
   service (`docker compose build --parallel`'s own exit code says *that something* failed, not
   which image).

Not yet done as of this writing: the GitHub Actions runner re-registration (restore-order step 6
above) and the actual CI re-run (step 7) -- both are blocked on the image rebuild finishing first,
since the CI run that matters for this branch is still queued on the self-hosted `5gc-lab` label with
no runner online.

## What changed between 24.04 and 26.04 that matters here

- Default `g++` is 15.2 (was 13.3) and is now the project compiler on host and in images. GCC 15 is
  stricter about transitive includes; expect missing-`#include` fixes on the first build.
- Default `clang`/`clang-tidy` (unversioned) is 21; this repo always names `-18` explicitly, so
  nothing silently switches -- **except** clang-18 picks the *newest* installed GCC's libstdc++.
  With `g++` 15 installed, clang-tidy-18 parses libstdc++ 15, not 13. Measured effect below.
- Python 3.14 (was 3.12): checked 2026-10-11 that onnx (abi3), scikit-learn, numpy, skl2onnx and
  mlflow all publish 3.14-compatible wheels. mlflow's dependency tree is large; the first install is slow.
- PEP 668: a bare `pip install` is refused, so the build-tools venv on `PATH` is now load-bearing for
  `ci.yml`'s self-hosted "Install sbi-codegen Python deps" step.
- Distro CMake 4.2.3 would be found if the venv is not first on `PATH` (ADR-0452 version sensitivity).

## Lint (clang-tidy) cost on 26.04

Measured 2026-10-11, full table and options in ADR-0482. In short: clang-tidy-18 spends 67-88% of its
time in `google-runtime-int` (3 findings); clang-tidy-22 (26.04 archive) is ~7-14x faster per file
with the same 3 findings. The extracted 21/22 binaries used for the measurement live in
`build-tools/lint-cmp/` (gitignored).

## Runners today (2026-11-20, updated 2026-11-23 and 2026-11-27)

Added 2026-11-20; the single-runner text above is kept as the record of the 2026-10-11 restore.
Three machines are registered (ADR-0580, ADR-0581, ADR-0582, ADR-0596):

| Machine | Runner name | Labels | Role |
|---|---|---|---|
| MASTERMIND-007 (the lab host this file was written for) | `5gc-lab-host` | `self-hosted, Linux, X64, 5gc-lab, 5gc-lab-small` | Carries self-hosted CI (lint, build, sanitizers, fuzz). Since 2026-11-23 the only runner with `5gc-lab`, so it runs every build, sanitize and fuzz job, and lint too. Since `5gc-lab` was re-added to mastermind-073 (seen 2026-11-27) it shares those jobs again |
| mastermind-073 (laptop) | `mastermind-073-small` | `self-hosted, Linux, X64, 5gc-lab, 5gc-lab-small` until 2026-11-23; then `self-hosted, Linux, X64, 5gc-lab-small`; `5gc-lab` re-added later (seen 2026-11-27) | Carries self-hosted CI, shared with the lab host; CI_JOBS from RAM (ADR-0582). 2026-11-23 to the re-add: lint only (the `5gc-lab-small` jobs); since the re-add build, sanitize and lint again, see below |
| mastermindAI (new laptop, master machine) | `5gc-lab-mastermindAI` | `self-hosted, Linux, X64, 5gc-master` | Development machine; CI fallback only. No workflow targets `5gc-master`; a job moves there only by a `runs-on` PR that cites a recorded failure (ADR-0596). CI labels were put on it on 2026-11-21 and removed on 2026-11-22 (port contention with local tests); it carries only `5gc-master` again |

- Self-hosted `build-tools` is a symlink to `~/.cache/5gc-ci/build-tools` on each runner. asn1c 0.9.29
  compiles its skeleton directory in as an absolute path, so a cache copied from another checkout
  breaks every asn1c-generated file (`asn_application.h` not found). `scripts/setup-asn1c.sh`
  detects that and rebuilds (ADR-0598, merged in #48 as 62f87da1); before that the manual fix was
  `rm -rf ~/.cache/5gc-ci/build-tools/asn1c` on the affected runner.
- The 2026-11-20 relabel incident (a label PUT on one runner coincided with two runners losing
  `5gc-lab`; re-added by POST and verified) is recorded in ADR-0596.

### Update 2026-11-23 (user decisions 2026-11-22 and 2026-11-23)

- `5gc-lab-host` (MASTERMIND-007) carries `5gc-lab` + `5gc-lab-small` and runs build, sanitize and
  lint (`ci.yml` jobs on `5gc-lab`, the lint job and `docs-lint.yml` on `5gc-lab-small`; the nightly
  `fuzz-nightly.yml` is on `5gc-lab` too).
- `mastermind-073-small` (mastermind-073) carries only `5gc-lab-small` since 2026-11-23 and runs
  lint only. The user removed its `5gc-lab` label after ASan jobs there (6.9 GB RAM, Doris running
  beside the tests) repeatedly failed when spawned NFs took ~30 s to start (PRs #56, #58, #61, #60).
- `5gc-lab-mastermindAI` (the master machine, runner 23) carries only `5gc-master` and is fallback
  only. CI labels were put on it briefly on 2026-11-21 and removed on 2026-11-22 after port
  contention with local tests run on the same machine. Local tests there run only when this runner
  is idle; NF processes are never killed by name.
- Related: ADR-0617 (#68, db66244e). Integration tests now wait for spawned NFs against a
  `steady_clock` deadline that is scaled 3x under ASan and 5x under TSan
  (`TEST_READINESS_TIMEOUT_SCALE` overrides), instead of a fixed attempt count. That change is in
  the test harness; the label change above is the infrastructure side of the same failures.
- Effect: every build and sanitize job now queues on one machine (007), so B10 in ADR-0572 (CI on
  the developer's own machines, serial) is unchanged in substance.

### Update 2026-11-27

- `mastermind-073-small` carries `5gc-lab` + `5gc-lab-small` again; `5gc-lab` was re-added at the
  user's request after the 2026-11-23 removal (labels as read from the runner list on 2026-11-27).
  It runs build, sanitize and lint jobs beside `5gc-lab-host` again, so two PRs can run their
  build and sanitizer jobs at the same time. The ADR-0617 readiness waits stay in place for its
  slower ASan runs.
- `5gc-lab-host` and `5gc-lab-mastermindAI` are unchanged.
- Later on 2026-11-27 (user: "make use of" all laptops): `5gc-lab-mastermindAI` (runner 23) got
  `5gc-lab` + `5gc-lab-small` again beside `5gc-master`, so all three machines take build, sanitize
  and lint jobs. It is the largest of the three (24 cores, 30 GiB RAM). CI's service containers
  use offset host ports (15434-15439, 16379, 19092, 18030/19030/18040), so they do not collide
  with the machine's own containers. Spawned NFs use fixed ports, though, so local integration
  tests on this machine run only while runner 23 is idle (the 2026-11-21/22 port contention).

### Update 2026-11-28 (ADR-0644)

- ADR-0644 records the 2026-11-27 change and supersedes ADR-0596's *Decision* and *Fallback rule*. The
  user's reason: the queue was too long for two runners. There is no standing guard for local
  development on the master (user's choice).
- Fourth runner: `5gc-lab-mastermindAI-small` (runner 24, on mastermindAI beside runner 23) carries
  `self-hosted, Linux, X64, 5gc-lab-small` only, so lint and docs jobs do not wait behind a sanitize
  job on runner 23. It never takes `5gc-lab` jobs.
- Labels as read from the runner list on 2026-11-28: 2 `5gc-lab-host` `5gc-lab, 5gc-lab-small`;
  22 `mastermind-073-small` `5gc-lab, 5gc-lab-small`; 23 `5gc-lab-mastermindAI`
  `5gc-lab, 5gc-lab-small, 5gc-master`; 24 `5gc-lab-mastermindAI-small` `5gc-lab-small`.

### Update 2026-12-04: mastermind-007 is a test machine, not a CI runner

- **Not to be confused with the lab host.** `mastermind-007` (lowercase; user `mastermind`, 8 cores,
  30 GiB) registered as runner `5gc-lab-mastermind-007` (id 25) on 2026-11-30. It is not the lab
  host `MASTERMIND-007` (runner `5gc-lab-host`).
- **Labels removed.** For the v0.3.0 UERANSIM E2E/CDR load run, its `5gc-lab` label was removed
  first. On 2026-12-04 its last CI label, `5gc-lab-small`, was removed too, so no workflow routes to
  it.
- **Permanent decision.** The user then made it a permanent testing machine: E2E, UERANSIM and load
  runs, not CI. Its labels stay off.
- **Service still registered.** The runner service is still registered there and idle. Removing it
  needs `./config.sh remove` run on that machine.
- **CI capacity is four runners:**
  - `5gc-lab-host`;
  - `mastermind-073-small`;
  - `5gc-lab-mastermindAI` (23);
  - `5gc-lab-mastermindAI-small` (24, lint only).

### Update 2026-12-05 (ADR-0746): several jobs per machine

- The Test steps of `build` and `sanitize` run ctest through `scripts/ci/run-in-job-network.sh`, a
  container on the job's own Docker network. It has a private loopback and the host's `/usr` and
  `$HOME` bind-mounted, and `scripts/ci/loopback_forward.py` relays the old host ports (15434,
  16379, 19030, ...) to the service containers. The services publish no host ports, so two jobs on
  one machine no longer collide on anything.
- Shared caches under `~/.cache/5gc-ci` (vcpkg clone and install, asn1c, the NWDAF venv) are written
  under `flock ~/.cache/5gc-ci/setup.lock`.
- Runner `TESTMASTER-007` (id 26, mastermind-007; was `5gc-lab-mastermind-007`, id 25) is the
  permanent test machine and carries no 5gc label (user, 2026-12-04 and 2026-12-05).
- Planned after merge: a second `5gc-lab` runner instance on mastermindAI. Its registration token
  comes from `gh api -X POST repos/core5gaBssOss/core5gaBssOss/actions/runners/registration-token`;
  the service install (`sudo ./svc.sh install && sudo ./svc.sh start`) needs the user's sudo.
- A job killed with SIGKILL can leave its test container running. Find it with
  `docker ps --filter name=ci-isolated` and remove it by name, never by killing NF processes by name.

### Update 2026-12-06 (ADR-0748): 8 jobs on 28 GiB runners, `fast` label

- The `build` and `lint` preflights set `CI_JOBS=8` (and `VCPKG_MAX_CONCURRENCY=8`) when `MemTotal`
  is 28 GiB or more; under that ADR-0582 holds (2 under 12 GiB, else 4). `sanitize` keeps 4.
- mastermindAI (24 cores, 30 GiB) runs runners `5gc-lab-mastermindAI` (id 23),
  `5gc-lab-mastermindAI-2` (id 27) and `5gc-lab-mastermindAI-small` (id 24). Ids 23 and 27 carry the
  extra label `fast` (2026-12-06); no workflow routes on it yet.

## Runners today (2026-12-19)

Added 2026-12-19 from the GitHub runner list; the 2026-11-20 section above is kept as the record
of how the runners got here.

| Runner (id) | Machine | Labels | Role |
|---|---|---|---|
| `5gc-lab-host` (2) | MASTERMIND-007, the lab host | `self-hosted, Linux, X64, 5gc-lab, 5gc-lab-small` | Build, sanitize and lint jobs |
| `mastermind-073-small` (22) | mastermind-073 | `self-hosted, Linux, X64, 5gc-lab, 5gc-lab-small` | Build, sanitize and lint jobs (`5gc-lab` re-added 2026-11-27) |
| `5gc-lab-mastermindAI` (23) | mastermindAI, the master machine | `self-hosted, Linux, X64, 5gc-lab, 5gc-lab-small, 5gc-master, fast` | Build, sanitize and lint jobs since 2026-11-27 (user: "make use of them"); systemd service |
| `5gc-lab-mastermindAI-2` (27) | mastermindAI | `self-hosted, Linux, X64, 5gc-lab, 5gc-lab-small, fast` | Second build runner on the master; systemd service |
| `5gc-lab-mastermindAI-small` (24) | mastermindAI | `self-hosted, Linux, X64, 5gc-lab-small` | Lint and docs jobs only (starts no NFs); systemd service since 2026-12-18 |
| `TESTMASTER-007` (26) | mastermind-007 (hostname lowercase; not the lab host) | `self-hosted, Linux, X64` | No CI labels by design: the permanent test machine for release qualification runs (user, 2026-12-04). Replaced runner 25 under the same rule |

- Because runners 23 and 27 take CI jobs, local integration tests on mastermindAI run only while
  both are idle, and NF processes are never killed by name (they may be CI's).
- No workflow targets `5gc-master` or `fast` today; they are labels only.
- mastermindAI's three runners share 30 GiB of RAM; two sanitizer jobs at once plus a local build
  have pushed it into swap (2026-12-19), so a heavy local job waits for a quiet moment.
