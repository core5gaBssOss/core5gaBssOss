[← README](../../README.md)

<h2 align="center">Building</h2>

Requires CMake 3.28+, Ninja, a C++20/23 compiler (built and CI-tested with GCC 15.2; Clang 18 is used only for the UPF XDP
program and `clang-format-18`/`clang-tidy-18`), and
[vcpkg](https://github.com/microsoft/vcpkg) in manifest mode.

```sh
git clone https://github.com/microsoft/vcpkg.git ~/vcpkg
~/vcpkg/bootstrap-vcpkg.sh -disableMetrics
scripts/setup-asn1c.sh   # patched asn1c for the NGAP/LI ASN.1 targets; idempotent; rebuilds a cached asn1c built for another path (ADR-0598)
scripts/setup-asn1c-aper.sh   # mouse07410 asn1c fork (pinned) for libs/ngap-generated, standard Aligned PER (ADR-0659); idempotent

cmake -S . -B build -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$HOME/vcpkg/scripts/buildsystems/vcpkg.cmake \
  -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Sanitizer builds: add `-D5GC_ENABLE_ASAN=ON` or `-D5GC_ENABLE_TSAN=ON` at configure time (mutually
exclusive). CI runs both, plus `clang-format`/`clang-tidy`, on every push that changes code (a
pull request whose whole diff against `main` is docs, or a docs-only push to `main`, runs lint only, ADR-0469) — see
[`.github/workflows/ci.yml`](../../.github/workflows/ci.yml). Self-hosted CI runs on two machines, MASTERMIND-007 and mastermind-073, which share every
`5gc-lab` job; the master machine (mastermindAI) carries only the `5gc-master` label and is a
fallback (ADR-0580, ADR-0581, ADR-0582, ADR-0596; inventory: `docs/project-context/host-toolchain.md`).
Update 2026-11-23: mastermind-073 now carries only `5gc-lab-small` and runs lint only, because its
ASan jobs failed while spawned NFs took ~30 s to start; every `5gc-lab` build and sanitize job runs
on MASTERMIND-007. The master machine's CI labels, briefly added on 2026-11-21, were removed on
2026-11-22. Integration tests wait for spawned NFs against a deadline scaled 3x under ASan and 5x
under TSan (ADR-0617, #68).
Update 2026-11-27: mastermind-073 carries `5gc-lab` again (re-added at the user's request), so
MASTERMIND-007 and mastermind-073 share the build and sanitize jobs again; the master machine is
unchanged (`5gc-master` only, fallback).
Update 2026-11-28 (ADR-0644, supersedes ADR-0596's fallback rule): the master machine rejoined the CI
pool on 2026-11-27 because two runners could not keep up with the queue. Its runner
`5gc-lab-mastermindAI` carries `5gc-lab` + `5gc-lab-small` beside `5gc-master`. A second runner on
the same machine, `5gc-lab-mastermindAI-small`, carries only `5gc-lab-small` (lint and docs jobs), so
four self-hosted runners now take CI jobs.
Update 2026-12-04 (ADR-0663): the onnxruntime source repository on GitHub answers 404, so a machine
with a cold vcpkg cache cannot build it. mastermindAI serves its vcpkg binary cache read-only over
the tailnet (`scripts/ci/vcpkg_cache_server.py`, `http://<mastermindAI-tailnet-ip>:8088`). Self-hosted CI
reads it after its own cache when the repository variable `VCPKG_SHARED_CACHE` is set; the Docker
lab reads it with `make lab-build-fast VCPKG_SHARED_CACHE=http://<mastermindAI-tailnet-ip>:8088`.
Update 2026-12-04 (ADR-0664): the runners of one machine now share one asn1c build in the canonical
`build-tools` cache path, built under a lock, instead of rebuilding each other's.
Update 2026-12-05 (ADR-0746): one machine can run several CI jobs at once. The Test steps run
ctest in a container on the job's own Docker network, so the NFs the tests spawn on fixed 127.0.0.x
ports no longer collide with another job's. Loopback forwarders keep the tests' service URLs
unchanged, and the service containers publish no host ports. A second `5gc-lab` runner instance on
mastermindAI follows once this is merged.

Update 2026-12-06 (ADR-0748): the self-hosted `build` and `lint` jobs compile with 8 jobs on a runner
with 28 GiB of RAM or more (the 24-core mastermindAI laptop); smaller runners keep ADR-0582's 2 or 4,
and `sanitize` keeps 4. mastermindAI's runners 23 and 27 carry a `fast` label, not yet used by any
workflow. The speed-up is not measured yet.

Lab: `docker compose -f deploy/docker/docker-compose.yml up --build`. For the whole lab use `make lab-up`, which adds the generated `deploy/docker/docker-compose.lab.yml`: since ADR-0514 the Valkey NFs log in with their own ACL users, and only the overlay's configs carry them (ADR-0571). Installation, a check with a simulated phone, upgrade and rollback, step by step: [`docs/operations/lab-installation.md`](../operations/lab-installation.md) (ADR-0874).

<h2 align="center">Repository layout</h2>

```text
libs/sbi-core/     Shared SBI infrastructure: HTTP/2 server+client, OAuth2 client-credentials,
                   ProblemDetails, 3gpp-Sbi-* headers, structured logging, OpenTelemetry tracing.
                   Every NF links this; no NF includes another NF's private headers.
nfs/<nf>/          One independent binary + library per Network Function: nrf, amf, smf, udm, udr,
                   ausf, pcf, upf, chf, nssf, bsf, nef, scp, sepp, aanf, tsctsf, hss, scscf, icscf, pcscf, imsgwf, n3iwf, tngf, eir, smsf, smsc, gmlc, lmf, nsacf, udsf,
                   akma-af (the operator's own application, sign-in with AKMA keys),
                   nssaaf (authentication for a slice by its owner's AAA server),
                   easdf (DNS for phones, so that they find the nearest edge server),
                   imsas (tells applications when a data channel opens or closes in a call),
                   dcsf (decides which data channels a call may have, by the user's data at the HSS),
                   mmsc (multimedia messages between phones, charged on N100),
                   ees (application servers near the phones, charged on N49),
                   ecs (tells phones which edge server to use, and when to change it),
                   adaes (tells how loaded edge sites and applications are),
                   seal (groups, profiles and 5G LANs for applications such as dispatch or transport),
                   ddnmf (phones find each other nearby with ProSe, charged on N48),
                   uae (tells drone operators where their drones are and which are near, and sends their
                   settings, warnings and no-transmit zones to the drones),
                   vae (tells V2X services which vehicles are near and where a service is offered, and sends their
                   messages, sessions and radio settings to the vehicles),
                   aiotf (finds, reads and writes tags without a battery, Ambient IoT),
                   adm (the data and the keys of those tags),
                   ucmf (short IDs for the radio capabilities of phones),
                   cbcf (public warnings to the phones of an area),
                   gba-bsf (keys from the SIM for applications, GBA; not bsf, the Binding Support Function),
                   nswof (phones join a WLAN with their SIM, without the 5G core),
                   nwdaf (AnLF/MTLF), dccf, mfaf, adrf, and the Lawful Interception functions
                   li-admf, li-mdf, li-mdf3. nfs/hello-nf is a Phase 0 throwaway, not a real NF.
bss/<service>/     Standalone TM Forum ODA-layer services (not 3GPP NFs, no NRF registration):
                   product-catalog (TMF620), balance-management (TMF654), subscriber-management
                   (TMF632), roaming-interconnect (TMF651), provisioning, node-config (the settings of all nodes, ADR-1022).
libs/bss-sid/      Shared TM Forum SID DTOs/mapping code bss/ services and nfs/chf link against.
libs/aka-crypto/   5G-AKA/EAP-AKA' crypto (Milenage, KDF) and real SUCI de-concealment (ECIES
                   Profile A/B, TS 33.501 Annex C) -- both independently verified against real,
                   officially-published 3GPP test vectors, not self-consistency tested only.
libs/pfcp-core/    N4/PFCP (TS 29.244) codec, shared by nfs/smf and nfs/upf.
libs/ss7-core/, libs/tcap-core/, libs/map-core/, libs/cap-core/, libs/diameter-core/
                   Legacy 2G/3G interconnect: M3UA+SCCP, TCAP, MAP, CAP (CAMEL), and Diameter
                   Gy/Rf -- real protocol codecs for the CHF/UDM roaming and legacy-HLR paths.
libs/tap3-core/    Real, hand-rolled GSMA TAP3 (TD.57) roaming-CDR BER codec, all 9 real
                   CallEventDetail variants.
libs/tbcd-core/    TBCD-STRING codec (TS 23.003), shared by the legacy-interconnect libs above.
libs/nf-config/    Per-service runtime configuration loader (config/<service>.json).
libs/sbi-generated/, libs/ngap-core/, libs/ngap-generated/
                   Generated SBI DTOs and the NGAP codec (ASN.1 PER via asn1c; since ADR-0659 the NGAP codec is generated by the mouse07410 asn1c fork for standard Aligned PER, open PR #116).
libs/sa5-generated/ Generated SA5 management DTOs (TS 28.550 PerfMeasJobCtrlMnS, TS 28.532
                   FileDataReportingMnS, TS 28.623 ComDefs), namespace sa5_gen (ADR-0740).
libs/li-*/         Lawful Interception libraries (X1/X2/X3/HI codecs, POI runtime, MDF store).
libs/event-bus/    Kafka producer/consumer client over librdkafka (ADR-0365), used by the MFAF.
gui/               Operator GUI: React + JSON Forms (gui/web), C++ backend-for-frontend (gui/bff),
                   schema generator (gui/schema-gen).
agents/            customer-agent and ops-agent (MCP-based, see the AI capabilities table).
simulators/        ransim (UERANSIM-based RAN/UE test tool, external, ADR-0016) and reference
                   implementations (freeDiameter, jss7, osmocom) used for arms-length comparison.
                   oam-pm (ADR-0740): a SIMULATED OAM performance-data source for the NWDAF --
                   TS 28.550 measurement jobs and TS 28.532 file data reporting with TS 28.552
                   values generated from config/oam-pm.json; its PM file is project-defined JSON,
                   not the TS 28.550 format.
config/ deploy/    Per-service JSON config; Docker Compose, Helm charts and database schemas.
tools/             Build-time tooling (the OpenAPI-to-C++ codegen spine) plus sbi-loadgen, the
                   load-generation harness used for real performance measurement (ADR-0244/0246).
specs/             Vendored 3GPP/ETSI build inputs: R19 OpenAPI YAML (SBI API shapes), NGAP ASN.1
                   (specs/NGAP), TS 33.128 ASN.1/XSD and ETSI forge schemas. Specification
                   documents are not redistributed; specs/README.md says how to fetch the exact
                   versions the code cites (ADR-0507). GSMA-member-confidential material (the TAP3
                   spec libs/tap3-core cites) is not vendored either.
tests/             Integration and conformance tests.
docs/              DECISIONS.md (ADR log) and TRACEABILITY.md (procedure -> TS clause -> file -> test).
```
