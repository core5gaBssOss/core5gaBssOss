## ADR-0746: CI jobs run their tests in a container on the job's own network, so one machine can run several jobs

**Date:** 2026-12-05. **Status:** Accepted (user-directed: "do it now before voice").

**Context.** The integration tests spawn NFs on fixed 127.0.0.x ports from `config/*.json` (the
AMF's N2 SCTP 127.0.0.5:38412, the SBI ports, PFCP 8805), and the job's service containers were
published on fixed host ports (15434, 16379, 19030, ...; ADR-0363). Two jobs on one machine would
collide on both, so every runner machine could take exactly one job. Measured on 2026-12-05
(runs 47538391964 and 47539327512): the Test step is 42-44 min of the build job, while Build is
2-11 min with ccache. The tests run serially and leave the CPU mostly idle (mastermindAI showed a
load average of 0.4 on 24 cores while it held a sanitizer job), yet a queued job waited for a
whole machine to free up. The release train's TSan job sat queued behind another PR's jobs.

**Decision.**
1. The Test steps (build, sanitize) run ctest through `scripts/ci/run-in-job-network.sh`: a
   throwaway container on the job's own Docker network (the network GitHub creates for the job's
   service containers, read from the redis service container). Its loopback is private, so the
   spawned NFs' fixed ports cannot collide with another job's. The host's userland is
   bind-mounted read-only (`/usr`, the dynamic-linker cache, `/etc/ssl`, `/etc/passwd`,
   `/etc/group`, `/etc/alternatives`, `/opt`), and `$HOME` and the workspace are mounted
   read-write at the same paths. The tests therefore run the same binaries, libraries, venvs and
   caches as before; only the network, `/tmp` and the process tree are the container's own. The
   container runs as the runner's uid with seccomp unconfined, because `setarch -R` (personality
   ADDR_NO_RANDOMIZE, the TSan step, ADR-0364) is outside Docker's default seccomp profile.
2. `scripts/ci/loopback_forward.py` runs inside that container. It relays 127.0.0.1:<old host
   port> to <service>:<container port> on the job network (`CI_SERVICE_FORWARDS` in ci.yml), so
   every test URL (`localhost:15434`, `127.0.0.1:16379`, Kafka's advertised `127.0.0.1:19092`)
   is unchanged. No test or NF changes.
3. The service containers publish no host ports.
4. Steps that write the machine-wide caches under `~/.cache/5gc-ci` take `CI_SETUP_LOCK`
   (`flock`): the vcpkg clone (Bootstrap), the two asn1c builds, Configure (the vcpkg manifest
   install extracts into the shared clone's `packages/`), and the NWDAF training venv. Measured
   cost when the caches are warm: Configure takes 0.6 min.
5. When the command ends, the container ends, and every NF process the tests left behind ends
   with it. A cancelled job (the runner signals the script) removes the container the same way.
6. After this merges, a second `5gc-lab` runner instance on mastermindAI (24 cores, 30 GB) takes
   a second job there. 5gc-lab-host (14 GB) and mastermind-073 (6 GB) stay at one job each,
   because of their RAM (ADR-0582).

**Rejected alternatives.**
- *pasta (passt) user+network namespaces for the Test step.* It needs no image, and its `-T`
  option forwards namespace ports to the host. Rejected: Ubuntu 26.04 sets
  `kernel.apparmor_restrict_unprivileged_userns = 1`, and the passt package's AppArmor profile
  (`/etc/apparmor.d/usr.bin.pasta`, checked in the 0.0~git20260120 .deb) grants no `userns` rule.
  An unprivileged `unshare --user --map-root-user --net` fails here with "write failed
  /proc/self/uid_map: Operation not permitted". It would also need `apt install` (sudo) on every
  runner.
- *Run the whole job in a container (`container:` in the workflow).* Rejected for now: it needs a
  maintained CI image with the full toolchain, plus a registry to pull it from, and every
  service URL would move to service hostnames. Some tests probe 127.0.0.1 directly (for example,
  test_li_amf_e2e's `postgres_up()` parses only the port), and a test whose probe misses silently
  skips. The forwarders keep 127.0.0.1 working without touching tests.
- *Serialise only the Test step with a machine-wide lock.* Rejected: Test is about 80% of a job,
  so this would save little.
- *`ctest -j` inside one job.* Rejected: tests in one job share fixed ports and the same database
  rows. Per-test namespaces could allow it later and are not part of this change.

**Disclosed limits.**
- Tested here: the mechanism only. Two containers bound the same SCTP 127.0.0.5:38412 and TCP
  127.0.0.1:8000 at the same time; each reached a Valkey service through its forwarder at
  127.0.0.1:16379; `setarch -R` works inside; the command's exit status (7) propagates; an INT
  removes the container. The full integration suite through the wrapper is verified only by this
  PR's own CI run. A local run of NRF suites failed identically on the host and in the
  container, because of the local build's certificates, so that run says nothing either way.
- The forwarders are a Python asyncio relay. They add a hop to every database, Valkey, Kafka and
  Doris connection the tests make. The effect on Test duration is not measured until CI runs.
- Two concurrent jobs on mastermindAI each run their own Doris all-in-one (about 3.1 GB measured)
  next to the build. The headroom of 30 GB for two jobs is an estimate until the second runner
  instance has run beside the first.
- A job hard-killed with SIGKILL (no signal the script can trap) leaves its container running
  until someone removes it (`docker ps --filter name=ci-isolated`).

**Verified.** The commands above (two-job rehearsal, setarch, exit status, cancel cleanup) were
run on mastermindAI on 2026-12-05. `python3 -c "import yaml; yaml.safe_load(...)"` passes on
ci.yml.
