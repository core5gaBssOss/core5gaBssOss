<!-- maturity-badges:begin: counts by scripts/docs/gen_readme_badges.py (ADR-0820) -->
<table align="center">
<tr>
<td align="right"><b>Project</b></td>
<td>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache--2.0-2ea44f.svg" alt="License: Apache-2.0"></a>
  <a href="https://github.com/core5gaBssOss/core5gaBssOss/releases/latest"><img src="https://img.shields.io/github/v/release/core5gaBssOss/core5gaBssOss?label=release" alt="Latest release"></a>
  <img src="https://img.shields.io/badge/3GPP-Release%2019-FF6B00.svg" alt="3GPP Release 19">
  <img src="https://img.shields.io/badge/C%2B%2B-20%2F23-00599C.svg" alt="C++20/23">
  <img src="https://img.shields.io/badge/CMake-3.28%2B-064F8C.svg" alt="CMake 3.28+">
</td>
</tr>
<tr>
<td align="right"><b>Quality</b></td>
<td>
  <a href="https://github.com/core5gaBssOss/core5gaBssOss/actions/workflows/ci.yml"><img src="https://github.com/core5gaBssOss/core5gaBssOss/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="https://scorecard.dev/viewer/?uri=github.com/core5gaBssOss/core5gaBssOss"><img src="https://api.scorecard.dev/projects/github.com/core5gaBssOss/core5gaBssOss/badge" alt="OpenSSF Scorecard"></a>
  <a href="https://github.com/core5gaBssOss/core5gaBssOss/actions/workflows/fuzz-nightly.yml"><img src="https://github.com/core5gaBssOss/core5gaBssOss/actions/workflows/fuzz-nightly.yml/badge.svg" alt="Fuzz nightly"></a>
  <a href="https://github.com/core5gaBssOss/core5gaBssOss/actions/workflows/docs-lint.yml"><img src="https://github.com/core5gaBssOss/core5gaBssOss/actions/workflows/docs-lint.yml/badge.svg" alt="Docs lint"></a>
  <a href=".github/workflows/ci.yml"><img src="https://img.shields.io/badge/sanitizers-ASan%20%7C%20UBSan%20%7C%20TSan-2ea44f.svg" alt="Sanitizers in CI: ASan, UBSan, TSan"></a>
  <a href="tests"><img src="https://img.shields.io/badge/test%20cases-3%2C000%2B-2ea44f.svg" alt="Test cases: 3,000+"></a>
</td>
</tr>
<tr>
<td align="right"><b>Standards</b></td>
<td>
  <a href="docs/R19_COMPLETENESS.md"><img src="https://img.shields.io/badge/REL--19%20API%20files%20in%20use-217%20of%20472-FF6B00.svg" alt="REL-19 API files in use: 217 of 472"></a>
  <a href="docs/REFERENCE_POINTS.md"><img src="https://img.shields.io/badge/reference%20points%20N0--N100-84%20built%20%7C%200%20one%20side%20of%2084-FF6B00.svg" alt="Reference points N0-N100: 84 built, 0 one side, of 84"></a>
  <a href="nfs"><img src="https://img.shields.io/badge/network%20functions-56-FF6B00.svg" alt="Network functions: 56"></a>
  <a href="docs/SECURITY_COMPLIANCE.md"><img src="https://img.shields.io/badge/SBI-HTTP%2F2%20%7C%20TLS%201.3%20%7C%20mTLS%20%7C%20OAuth2-FF6B00.svg" alt="SBI: HTTP/2, TLS 1.3, mTLS, OAuth2"></a>
</td>
</tr>
<tr>
<td align="right"><b>Charging and BSS</b></td>
<td>
  <a href="docs/CHARGING_MAPPING.md"><img src="https://img.shields.io/badge/charging-5G%20N40%20%7C%20N28%20%7C%20Diameter%20Gy%20%7C%20Diameter%20Ro%20%7C%20CAMEL-FF6B00.svg" alt="Charging: 5G N40, N28, Diameter Gy, Diameter Ro, CAMEL"></a>
  <a href="bss"><img src="https://img.shields.io/badge/TM%20Forum%20Open%20APIs-TMF620%20%7C%20632%20%7C%20640%20%7C%20651%20%7C%20654-FF6B00.svg" alt="TM Forum Open APIs: TMF620, 632, 640, 651, 654"></a>
</td>
</tr>
<tr>
<td align="right"><b>Engineering</b></td>
<td>
  <a href="docs/DECISIONS.md"><img src="https://img.shields.io/badge/decisions-860%2B%20ADRs-00599C.svg" alt="Decisions: 860 ADRs or more"></a>
  <a href="deploy/docker"><img src="https://img.shields.io/badge/Docker-Compose%20lab-064F8C.svg" alt="Docker Compose lab"></a>
  <a href="deploy/helm"><img src="https://img.shields.io/badge/Kubernetes-Helm%20charts-064F8C.svg" alt="Kubernetes Helm charts"></a>
</td>
</tr>
</table>
<!-- maturity-badges:end -->

<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/title-dark.svg">
    <img src="docs/assets/title.svg" alt="core5gaBssOss title: AI-Boosted 5G-Advanced Core, BSS and OSS — 3GPP Release 19"
         width="920">
  </picture>
</h1>

<p align="center">
  <img src="docs/diagrams/web/hero-diagram-v0.4.0.webp"
       alt="Hero diagram (v0.4.0): 5G-Advanced to 6G, built today for what's next. Six promises around an AI core: own it, trust nothing, spec in core out, sell anything, see it coming, what's next. The stack in v0.4.0: access, 5G core, voice and messaging, charging, BSS, OSS, AI plane, data and observability, with 52 network functions and 84 of 84 reference points. Measured since the first release, in 5 test runs with simulated phones: 1,642,998 customers set up and 85,335,442 CDRs. Every product is tested for consumer and enterprise customers: 107 product cases, 0 wrong charges in v0.4.0, 0 calls and SMS failed. New in v0.4.0: quota, Wi-Fi, voice, slices, roaming, edge and recovery. Release 19 today, 6G as the horizon. AI-built, sovereign by design, spec-bound, human-governed" width="920">
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/motto-dark.svg">
    <img src="docs/assets/motto.svg" alt="AI-built. Sovereign by design. Spec-bound. Human-governed."
         width="900">
  </picture>
</p>

A modular, standards-faithful 5G Core (5GC) and Charging (**CHF + Online Charging, Gy/CAP**) implementation in modern C++, targeting 3GPP
**R19 (5G-Advanced)**. R19 is what 3GPP itself brands *5G-Advanced*; 6G has no
stage-3 specification yet and nothing here implements it, so it is deliberately absent from
the title. **When Release 20 lands and 3GPP defines 6G, the intent is to carry this
architecture forward and revisit the name then** — a statement of direction, not a
capability claim. Every Network Function's northbound API is meant to be **generated**
from the official 3GPP OpenAPI YAML — never hand-written — with a TM Forum SID-aligned
charging/BSS domain, a JSON-schema-driven operator GUI, and AI/ML pipelines wired into **both
NWDAF and the CHF**. The charging half is the CHF of TS 32.290/32.291 plus the
online-charging interfaces it terminates: Diameter Gy credit-control with quota and
re-authorization, Sy spending limits, and CAMEL/CAP for the legacy voice estate. *OCS* is
deliberately not used as the title — TS 32.296 defines that as its own network function, this does
not implement it, and a title should not need a footnote to be true.

**At a glance:**

- **5G Core:** NRF, AMF, SMF, UPF, PCF, UDM, UDR, AUSF, NSSF, NEF, SCP, BSF and Release 19 NFs
  including NWDAF, 5G-EIR, SMSF, NSACF and Lawful Interception. HTTP/2 SBI with mTLS and OAuth2.
- **Charging:** the CHF of TS 32.290/32.291, with Diameter Gy/Rf, Sy and CAMEL/CAP for legacy
  networks, and Diameter Ro for IMS voice in seconds (ADR-0839).
- **BSS:** TM Forum SID-aligned services (TMF620, TMF632, TMF651, TMF654); products and tariffs are
  catalog data, not code. TMF640 Service Activation (`POST`/`GET`/`PATCH /service`) activates a subscriber's
  network data in the UDR, with DTOs generated from the TM Forum swagger; SIM keys never enter a
  TMF640 Service (ADR-0558, ADR-0568, ADR-0569). `PATCH /service/{id}` with `state: inactive` bars the
  subscriber's packet services at the UDR, and `active` clears the bar (ADR-0576).
  `DELETE /service/{id}` bars the subscriber at the UDR, then removes the Service (ADR-0585).
  Listeners registered at `/hub` receive the Service events (ADR-0586).
- **OSS:** an operator console (React + JSON Forms) for NF configuration and approvals, TS 28.552
  performance counters and Prometheus business alarms.
- **In the pipeline (R19 completeness, ADR-0539):** V2X/A2X, UAS (drones), the V2X application
  enabler, Ambient IoT, edge and application enablers, IMS/HSS, ProSe, 5MBS, OAM and media. None of
  it is built yet; see [R19 completeness](#r19-completeness).
- **AI:** NWDAF analytics, and AI-assisted quota sizing in the CHF (off by default), run in-process
  with ONNX Runtime. The model advises; a deterministic engine decides.
- **Tested end to end every release:** 100,000 provisioned subscribers and 10 million CDRs, from
  UERANSIM phones through the core and the CHF into Doris, with 0 sequence gaps, at about 285
  CDR/s on a single 4-core laptop ([details](#e2e-scale-test)).

This is an open, Apache-2.0 reference implementation that aims at production grade. It is **not
deployable in production yet**: [`docs/COMPLIANCE_P1_P15.md`](docs/COMPLIANCE_P1_P15.md) lists what
still blocks it, including Lawful Interception items deferred for future implementation.

**Why this matters:**

- Much of the world still has no affordable 5G, and commercial cores are priced for the largest operators. This one is **Apache 2.0**: read it, run it, fork it, own it.
- Built in modern C++ with CMake+vcpkg, with full spec traceability from 3GPP R19 YAML specs.
- Real telco-grade features: NRF/AMF/SMF/UDM/UDR/AUSF/PCF, N4/PFCP, UPF with an eBPF/XDP uplink GTP-U decapsulation path (a lab veth/netns fixture, not a gNB-facing N3), CHF converged charging (TS 32.290) with Gy/Sy/CAP, TMF620/632/651/654 BSS, NWDAF AnLF/MTLF with ONNX Runtime.

**Sovereign AI-Boosted**:

- NWDAF AnLF: NF_LOAD, ABNORMAL_BEHAVIOUR from real charging data, SERVICE_EXPERIENCE per S-NSSAI, SLICE_LOAD_LEVEL per S-NSSAI from the NSACF's slice counts (ADR-0649, open PR), UE_MOBILITY for one SUPI from the AMF's location reports (ADR-0652, open PR), NETWORK_PERFORMANCE number of UEs per TA from the same reports (ADR-0653, open PR). Update 2026-12-24: ABNORMAL_BEHAVIOUR is judged with a model of each subscriber's own usage, trained on the charging records, and the PCF can lower the session's speed because of it (ADR-0885).
- CHF: AI-driven rating & spending-limit policies, anomaly detection for fraud/overuse.
- **Sovereign by design:** the AI layer is built to run on a locally hosted open-weight LLM (any model whose licence you have vetted) for LLM-as-judge and policy reasoning, so a rural or air-gapped deployment needs no cloud dependency. The ML pipelines that ship today (NWDAF, CHF anomaly detection) are classical models, trained in a Python sidecar and run in-process; the LLM agents are on the roadmap, not in this tree yet.
- 100% open infrastructure: Apache Doris, Kafka (KRaft), PostgreSQL 16, Valkey 8 (replaces Redis per OSI compliance), MLflow, scikit-learn.

This targets a **production-grade, spec-traceable reference implementation** (raised from an
original lab-grade scope — see `docs/DECISIONS.md` ADR-0009 for why and what that changed).

"AI-Boosted 5G-Advanced Core, BSS and OSS" is the display name (ADR-0508). The repository is
[`core5gaBssOss/core5gaBssOss`](https://github.com/core5gaBssOss/core5gaBssOss) (ADR-0510); technical
identifiers (CMake project name, vcpkg package name) stay as short slugs. See [`docs/DECISIONS.md`](docs/DECISIONS.md) for every
architectural choice made (and rejected) along the way.

<h2 align="center">R19 at a glance</h2>

Every major area of the project, with what is built and what is already in the pipeline. The counts are the tiles of the complete architecture map below, generated from `docs/diagrams/architecture.json` and checked in CI (ADR-0553).

<!-- r19-areas:start (generated by tools/diagrams/gen_readme_areas.py; do not edit) -->

| Area | Built (diagram tiles) | Already in Pipeline (diagram tiles) | ADR | Status |
|---|---|---|---|---|
| Access | 4 — gNB (test), UE (test), N3IWF · TNGF, NSWOF | 0 | ADR-0550 | ✅ Built (gNB/UE test harness) + N3IWF/TNGF built in part (ADR-0550, tiled since 2026-12-28). Update 2026-12-24: phones on Wi-Fi register and have traffic through another vendor's N3IWF (ADR-0884) and through our own (ADR-0887) |
| 5GC control plane | 16 — UPF, SMF, PCF, AMF, AUSF, UDM, UDR, NSACF, NSSF, SMSF, 5G-EIR, NEF, UDSF, TSCTSF, UCMF, CBCF | 1 — SoR·MNPF·EIF | ADR-0546 | ✅ Built + 🕒 extensions Already in Pipeline |
| SBI framework | 3 — BSF, NRF, SCP | 0 | — | ✅ Built |
| Interconnect and data network (N32 · N6) | 2 — SEPP, Roaming | 0 | — | ✅ Built |
| Charging (CHF · Gy · CAP) | 4 — Diameter, SS7 stack, CAMEL / CAP, CHF | 0 | — | ✅ Built |
| BSS/OSS — TM Forum | 4 — Product Catalog, Balance Mgmt, Subscriber Mgmt, Provisioning | 0 | ADR-0553 | ✅ Built |
| Data stores | 4 — Apache Kafka, Apache Doris, PostgreSQL ×6, Valkey | 0 | — | ✅ Built |
| AI plane | 9 — MFAF, DCCF, ADRF, Feature store, Training sidecar, ONNX Runtime, MCP server, NWDAF · AnLF, NWDAF · MTLF | 1 — Agents | — | ✅ Built + 🕒 extensions Already in Pipeline |
| Operations (observability · GUI · OAM) | 2 — OpenTelemetry, Operator GUI | 1 — OAM / media | ADR-0547 | ✅ Built + 🕒 extensions Already in Pipeline |
| Security (AAnF · NSSAAF) | 2 — AAnF, NSSAAF | 0 | — | ✅ Built |
| Lawful interception | 1 — LI | 0 | — | ✅ Built |
| V2X · A2X | 1 — PCF V2X | 4 — AMF V2X, NRF V2X, CHF V2X, VAE | ADR-0540 · 0542 · 0551 | ✅ PCF V2X/A2X UE policy built (ADR-0551 · 0555 · 0563; P6b and P7 re-delivery deferred) · ✅ AMF V2X over PC5 (ADR-0976) · ✅ NRF V2X (ADR-0977) · VAE server with two of its 12 APIs (ADR-0978) + 🕒 rest Already in Pipeline |
| UAS — drones · UAE | 0 | 3 — USS, UAE, UAV | ADR-0541 | 🕒 Already in Pipeline (first step in progress: the NEF relays UUAA to a USS over `Naf_Authentication`, tested with a USS test double, ADR-0798; next step built 2026-12-29: the AMF authenticates a drone at registration, the SMF when it sets up a session, ADR-0971; the UAE server with two of its 8 APIs, ADR-0972) |
| Ambient IoT | 0 | 3 — AIOTF, ADM, AIoT | ADR-0543 | 🕒 Already in Pipeline (first step in progress: NRF discovery of AIOTFs by `aiot-area-ids`, ADR-0797; built 2026-12-29: the ADM, ADR-0979, NGAP in the AMF, ADR-0980, the AIOTF and the way through the NEF, ADR-0981) |
| Edge (EES/ECS · EASDF) | 2 — EES/ECS, EASDF | 0 | ADR-0544 | ✅ Built in part (EASDF, ADR-0913; two of the 19 APIs of an EES, ADR-0927) + 🕒 the ECS and the rest Already in Pipeline |
| Enablers (SEAL · CAPIF · NSCE · AIMLE …) | 1 — CAPIF | 11 — NSCE, SM/SAn, AIMLE, LMS, ETC, SEAL, ADAES, AADRF, SEALDD, VFL, PIN | ADR-0544 | ✅ Built + 🕒 extensions Already in Pipeline |
| IMS and messaging | 10 — HSS, GBA BSF, IMS AS, SMSC, P-CSCF, I-CSCF, S-CSCF, DCSF, IMS-GWF, MMSC | 4 — MF, MMTel, SMS-R, MSGin5G | ADR-0545 | ✅ Built + 🕒 extensions Already in Pipeline |
| Network slice management (NSMF · NSSMF) | 2 — NSMF, NSSMF | 0 | ADR-0795 | ✅ Built for the 5G core: slice subnets (`nfs/nssms`, 2026-12-27, ADR-0935), slices and the customer's order (`nfs/nsms` and `bss/provisioning`, 2026-12-27, ADR-0936) + 🕒 radio and transport Already in Pipeline (NSACF, NSSF built; NSSAAF in ADR-0546) |
| ProSe · 5MBS · positioning | 3 — LMF, GMLC, 5G DDNMF | 6 — ProSe AF, PKMF, PAnF, SLPKMF, MB-SMF/UPF, MBSF/MBSTF | ADR-0546 | ✅ Built + 🕒 extensions Already in Pipeline |

Totals: 70 built tiles, 34 in pipeline — the same tiles as the complete architecture map below; each tile is counted in exactly one area. A ✅ area can still have deferred items inside a built function: see `docs/COMPONENT_STATUS.md` and ADR-0553.

<!-- r19-areas:end -->

<h2 align="center">Architecture</h2>

<p align="center">
  <a href="docs/diagrams/crystal/readme-architecture-v0.4.0.svg">
    <img src="docs/diagrams/web/readme-architecture-v0.4.0.webp"
         alt="Architecture overview showing 5G-Advanced access and core, SBI security, roaming, charging, BSS, OSS, NWDAF, shared runtime and the Release 19 roadmap"
         width="100%">
  </a>
</p>

<p align="center"><sub>Full resolution: <a href="docs/diagrams/crystal/readme-architecture-v0.4.0.png">PNG</a> · <a href="docs/diagrams/crystal/readme-architecture-v0.4.0.svg">SVG</a></sub></p>

The overview follows a subscriber from network access through service activation, charging and analytics.
It also shows SBI security and roaming boundaries, with a Release 19 roadmap that identifies implemented slices, partial capabilities and pipeline items.
Each diagram links to the repository snapshot it describes.
The overview and the core, NWDAF, deployment and charging diagrams show the v0.4.0 state (2026-12-29), with the Wi-Fi gateways, local breakout and voice; so do all other diagrams on this page.
The name of each diagram file ends with the release it shows, such as `-v0.4.0`. [Earlier editions](docs/diagrams/releases/README.md) are kept by release, to compare.

<p align="center">
  <a href="docs/diagrams/the-road-to-6g-32k-v0.4.0.png">
    <img src="docs/diagrams/web/the-road-to-6g-preview-v0.4.0.webp"
         alt="The Road to 6G — Release 19 Architecture &amp; Protocol Map, with 220 mapped connections and a register of 98 numbered reference points"
         width="100%">
  </a>
</p>

[Download the full-resolution 32K poster (32,768 × 37,680 PNG)](docs/diagrams/the-road-to-6g-32k-v0.4.0.png)
· [SVG edition with the clickable protocol and reference-point register](docs/diagrams/the-road-to-6g-32k-v0.4.0.svg)
(select a connection to highlight its route; 170 nodes and peers, 220 mapped connections, 13 domains)
· the earlier edition, shown while v0.3.3 was the latest release, stays [in its own folder](docs/diagrams/releases/v0.3.3/) to compare

| Diagram | What it shows | Download |
|---|---|---|
| 5G Core interface map | Individual network functions, wired reference points and protocols | [SVG](docs/diagrams/crystal/5gc-interface-map-v0.4.0.svg) · [PNG](docs/diagrams/crystal/5gc-interface-map-v0.4.0.png) |
| NWDAF and AI flow | Event delivery, analytics, training, inference and CHF quota advice | [SVG](docs/diagrams/crystal/nwdaf-ai-flow-v0.4.0.svg) · [PNG](docs/diagrams/crystal/nwdaf-ai-flow-v0.4.0.png) |
| Deployment topology | Compose lab, shared infrastructure and Helm dependencies | [SVG](docs/diagrams/crystal/deployment-topology-v0.4.0.svg) · [PNG](docs/diagrams/crystal/deployment-topology-v0.4.0.png) |
| Charging, BSS and OSS | Activation, charging, CDR storage and billing | [SVG](docs/diagrams/crystal/charging-bss-oss-flow-v0.4.0.svg) · [PNG](docs/diagrams/crystal/charging-bss-oss-flow-v0.4.0.png) |

### Release 19 reference points from N0 through N100

[![Release 19 network functions and their 84 numbered connections, with protocols and 3GPP specifications](docs/diagrams/r19-nf-connections-4k-v0.4.0.png)](docs/diagrams/r19-nf-connections-4k-v0.4.0.svg)

| 4K view | PNG | Zoomable SVG |
|---|---|---|
| All 104 project tiles alongside the N0–N100 reference points | [Architecture](docs/diagrams/architecture-protocols-4k-v0.4.0.png) | [Architecture](docs/diagrams/architecture-protocols-4k-v0.4.0.svg) |
| Connections grouped by network function | [NF connections](docs/diagrams/r19-nf-connections-4k-v0.4.0.png) | [NF connections](docs/diagrams/r19-nf-connections-4k-v0.4.0.svg) |
| Endpoints, protocols and specifications in number order | [N0–N100](docs/diagrams/r19-n0-n100-4k-v0.4.0.png) | [N0–N100](docs/diagrams/r19-n0-n100-4k-v0.4.0.svg) |

The diagrams show 84 reference points across 82 numbers plus N16a and N88a. Each double-ended arrow joins two peers and identifies a protocol or representative service. A single reference point can support several procedures. The solid and dashed architecture tiles track project implementation separately.

The numbering follows 3GPP TS 23.501 §§4.2.7, 4.3 and 4.4.2.2. TS 32.240 assigns N44–N49 and N100 for charging. TS 33.535 covers AKMA, TS 33.220 and 33.223 cover GBA, and TS 23.228 defines the IMS links including N72, N91 and N92. The map marks N90 and N93–N95 as reserved under the policy allocation in TS 23.501. The cited register has no entries for N0, N25, N39, N53–N54, N64, N69, N73–N79 or N98.

On **N40**, SMF reports usage and requests quota from CHF through `Nchf_ConvergedCharging` (TS 32.291). On **N28**, PCF subscribes to spending-limit changes through `Nchf_SpendingLimitControl` (TS 29.594). A CHF notification can trigger a policy update from PCF to SMF on **N7** (TS 29.512). The project records the charging lifecycle and policy callback in ADR-0050 and ADR-0286. Since 2026-12-20 the CHF can keep policy counters per subscriber that follow their spending and notify the PCF by themselves ([ADR-0833](docs/decisions/ADR-0833-policy-counters-follow-the-subscriber-s-spending.md)).

The map counts 49 built tiles and 44 pipeline tiles, as drawn on 7 December; by 20 December its checked source, [`docs/diagrams/architecture.json`](docs/diagrams/architecture.json), counted 51 built and 42 pipeline, because the CAPIF core moved to built in part ([ADR-0794](docs/decisions/ADR-0794-capif-core-function-pr-1-api-provider-management-and-api.md)) and the HSS has its UDM interworking services ([ADR-0796](docs/decisions/ADR-0796-hss-the-udm-hss-interworking-services-ts-29-563-nhss-ueau.md)). Drawn again for v0.4.0 on 28 December, it counts 70 built and 34 pipeline tiles, as the coverage atlas does since 29 December; the earlier edition stays [in its own folder](docs/diagrams/releases/README.md) to compare. Individual functions have narrower coverage. SEPP supports TLS and PRINS on N32 with roaming intermediaries still in the pipeline. TSCTSF supports AF-requested QoS, with time synchronization in the pipeline. See [component status](docs/COMPONENT_STATUS.md) for the capability-level record.

Additional architecture views.

- [Release 19 coverage atlas](docs/diagrams/crystal/coverage-atlas-v0.4.0.svg) · [PNG](docs/diagrams/crystal/coverage-atlas-v0.4.0.png)

<p align="center">
  <a href="docs/diagrams/crystal/coverage-atlas-v0.4.0.svg">
    <img src="docs/diagrams/web/coverage-atlas-v0.4.0.webp"
         alt="Release 19 coverage atlas: the tile and connection inventory of the architecture map — core platform, Release 19 extensions (solid tile = in the repository, dashed = pipeline) and the connection register"
         width="100%">
  </a>
</p>

- [SBI trust and authorization](docs/diagrams/crystal/sbi-trust-flow-v0.4.0.svg) · [PNG](docs/diagrams/crystal/sbi-trust-flow-v0.4.0.png)
- [5G-AKA and UE registration](docs/diagrams/crystal/5g-aka-registration-v0.4.0.svg) · [PNG](docs/diagrams/crystal/5g-aka-registration-v0.4.0.png)

<details>
<summary>Complete architecture map (CI-checked, light and dark)</summary>

The detailed map preserves the full function and roadmap inventory, wired reference points, and their sources. It shows the v0.4.0 state (2026-12-28); the edition of v0.3.3 is [kept to compare](docs/diagrams/releases/README.md).

<p align="center">
  <a href="docs/diagrams/architecture-v0.4.0.svg">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="docs/diagrams/architecture-dark-v0.4.0.svg">
      <img src="docs/diagrams/architecture-v0.4.0.svg"
           alt="Architecture: 5GC control plane, SBI framework, charging, datastores, BSS, AI plane and observability, with the reference points wired in code"
           width="100%">
    </picture>
  </a>
</p>

</details>

<h2 align="center">Source of truth</h2>

3GPP OpenAPI YAML (REL-19, vendored under [`specs/`](specs/)) is the only source for API shapes,
paths, schemas, and enums used anywhere in this repo. Nothing here hand-writes a DTO that the YAML
can generate, and nothing invents a TS number, reference point, or field name that isn't in the
spec text. Full conventions are in [`CLAUDE.md`](CLAUDE.md).

<h2 align="center">Status</h2>

Summary:

| Area | Status |
|---|---|
| SBI framework and code generation from the R19 YAML | Done |
| Control plane: UE registration and PDU session establishment, end to end over real NGAP/NAS | Done Update 2026-12-24: also slices, handover with traffic, restarts that keep the state, and phones on untrusted Wi-Fi |
| User plane: PFCP and an eBPF/XDP uplink GTP-U path (lab fixture, not a gNB-facing N3) | Done for what is stated Update 2026-12-24: traffic in both directions between simulated phones and a data network, IPv4 and IPv6, limits per flow, N9 and local breakout; run in containers on one host |
| Charging and TM Forum BSS | Verified end to end in the lab |
| NWDAF and AI/ML pipelines | In progress Update 2026-12-24: the first closed loop, from charging records to a policy, runs end to end (ADR-0885) |
| Release 19 NFs (Tier 2/3) | In progress: 10 of 16 Tier 2 NFs built; Tier 3 not started. R19 completeness (V2X/A2X, UAS drones, VAE, Ambient IoT, edge and application enablers, IMS/HSS, ProSe, 5MBS, OAM, media): 287 REL-19 API files in the pipeline, none built yet ([register](docs/R19_COMPLETENESS.md), ADR-0539) |
| Operator console | Started |
| Lab packaging (Compose, Helm) | Partial Update 2026-12-24: installation, upgrade and rollback of the Compose lab from a guide ([`docs/operations/lab-installation.md`](docs/operations/lab-installation.md)) |

### New for v0.4.0

Update 2026-12-24. These are on their way into v0.4.0, which is **not published yet**: it waits until the gaps listed in
[ADR-0860](docs/decisions/ADR-0860-priority-order-for-the-gaps-found-in-the-comparison-with.md) are closed. Each one has a run with the real network functions
and a simulated phone or peer behind it, on one machine; its ADR says what is missing.

| What | How far | Decision |
|---|---|---|
| A phone moves to another gNB and its traffic goes on | nothing lost in the lab, over N2 and Xn | [ADR-0882](docs/decisions/ADR-0882-handover-moves-the-traffic-over-n2-and-with-a-path-switch.md) |
| Phones on Wi-Fi | through another vendor's N3IWF, tried with free5GC's | [ADR-0884](docs/decisions/ADR-0884-a-phone-registers-over-an-untrusted-network-through-another.md) |
| Own Wi-Fi gateways | `n3iwf` for untrusted Wi-Fi, tried with free5GC's phone; `tngf` for trusted Wi-Fi, tried with free5GC's phone over simulated Wi-Fi; no rekeying yet | [ADR-0887](docs/decisions/ADR-0887-our-own-n3iwf-and-tngf-in-c.md) |
| A second CHF takes over | killed under load: nothing charged twice; Valkey and PostgreSQL are still single | [ADR-0888](docs/decisions/ADR-0888-a-second-instance-takes-over-and-nothing-is-charged-twice.md) |
| Paid calls and SMS with other vendors' phone software | Asterisk phones talk and libosmocore phones text over the simulated radio; sound, records, balances and bills agree; no commercial phone yet | [ADR-0890](docs/decisions/ADR-0890-paid-voice-and-sms-between-phones-of-other-vendors-and-each.md) |
| No data beyond the granted amount | the UPF stops at the last granted octet or second; without an answer from a CHF there is no new quota and no new session | [ADR-0891](docs/decisions/ADR-0891-no-data-beyond-the-granted-amount.md) |
| Another vendor's UPF | Open5GS 2.7.7 with our SMF: traffic both ways, charged as the phone counts it; tried on one host, and on 2026-12-26 with the UPF on a second machine | [ADR-0893](docs/decisions/ADR-0893-the-smf-works-with-another-vendor-s-upf-and-the-core-and.md) |
| Charging records | one for each service of a request; loaded in bulk, about 7,700 instead of 850 a second with one connection on a busy laptop | [ADR-0892](docs/decisions/ADR-0892-the-cdr-table-keeps-one-record-for-each-service-and-takes.md) |
| Against free5GC v4.3.0 | 100 phones register at once in about 0.23 s, at free5GC in 0.60 to 0.66 s; ours needs more memory. Sessions and data speed compared on 2026-12-28 with v0.4.0: 100 phones registered in 0.25 s (free5GC 0.50 to 0.70 s), with a session each in 0.32 s (0.49 to 0.51 s); one phone gets 2.1 Gbit/s of TCP (1.8); free5GC needs a third less processor time per gigabyte and less memory; [all figures](docs/BENCHMARK_RESULTS.md) | [ADR-0889](docs/decisions/ADR-0889-charging-answers-do-not-wait-for-doris-and-the-core.md) |
| IPv6 | one session carries IPv4 and IPv6, with one limit and one bill | [ADR-0881](docs/decisions/ADR-0881-ipv6-and-ipv4v6-sessions-the-smf-announces-the-prefix-the.md) |
| Local breakout | traffic that a rule names leaves near the gNB, the rest over N9 | [ADR-0878](docs/decisions/ADR-0878-n9-and-local-breakout-an-uplink-classifier-at-a-upf-near.md) |
| An application moves its traffic | request at the NEF, new path in the running session | [ADR-0883](docs/decisions/ADR-0883-an-application-moves-its-traffic-and-network-functions-talk.md) |
| Requests through the SCP | a setting per NF; the SCP also finds the target | [ADR-0883](docs/decisions/ADR-0883-an-application-moves-its-traffic-and-network-functions-talk.md) |
| Slices | NSSF, NRF, subscription and UPF selection agree; a wrong slice is refused with its cause | [ADR-0871](docs/decisions/ADR-0871-a-phone-registers-only-on-the-slices-of-its-subscription.md) |
| Rates per flow | MBR and GBR of each PCC rule, held by the UPF | [ADR-0879](docs/decisions/ADR-0879-the-upf-enforces-the-bit-rates-of-each-service-data-flow.md) |
| Idle phones | the UPF buffers, the AMF pages, the packet arrives | [ADR-0863](docs/decisions/ADR-0863-the-upf-buffers-downlink-packets-for-an-idle-phone-and.md) |
| Restarts | SMF, NRF and AMF keep their state, usage is counted once | [ADR-0873](docs/decisions/ADR-0873-the-session-management-repository-and-access-functions-keep.md) |
| Charging without loss or doubles | records on disk until Doris has them, repeated requests answered once | [ADR-0861](docs/decisions/ADR-0861-charging-records-are-kept-on-disk-until-doris-has-them.md) |
| Orders change a customer | another product, suspend, resume, end | [ADR-0876](docs/decisions/ADR-0876-orders-change-a-customer-product-suspend-resume-end.md) |
| A day pass with one price (v0.5.0) | bought for a time next to the customer's own product, paid once, ends by itself; its data costs nothing more | [ADR-0986](docs/decisions/ADR-0986-a-product-for-a-time-is-bought-once-and-ends-by-itself.md) |
| Certificates and keys | renewed without a restart | [ADR-0875](docs/decisions/ADR-0875-certificates-cas-and-token-keys-change-without-a-restart.md) |
| Installation, upgrade, rollback | from a guide, with the data kept | [ADR-0874](docs/decisions/ADR-0874-a-clean-installation-upgrade-and-rollback-that-anyone-can.md) |
| From charging records to a policy | the NWDAF learns each subscriber's usage, the PCF can slow a burst down | [ADR-0885](docs/decisions/ADR-0885-charging-records-become-usage-features-a-model-and-a-policy.md) |

By reference point, N0 to N100. CI checks each state against the code; the full list with
specifications, gaps and build order is in [`docs/REFERENCE_POINTS.md`](docs/REFERENCE_POINTS.md). "Both
sides built" means that both ends have code, not that every procedure is covered.

<!-- reference-points:begin -->
| State | Count | Reference points |
|---|---|---|
| ✅ Both sides built | 84 of 84 | N1, N2, N3, N4, N5, N6, N7, N8, N9, N10, N11, N12, N13, N14, N15, N16, N16a, N17, N18, N19, N20, N21, N22, N23, N24, N26, N27, N28, N29, N30, N31, N32, N33, N34, N35, N36, N37, N38, N40, N41, N42, N43, N44, N45, N46, N47, N48, N49, N50, N51, N52, N55, N56, N57, N58, N59, N60, N61, N62, N63, N65, N66, N67, N68, N70, N71, N72, N80, N81, N82, N83, N84, N85, N86, N87, N88, N88a, N89, N91, N92, N96, N97, N99, N100 |
| ⚠️ One side only | 0 of 84 |  |
| 🕒 Already in Pipeline | 0 of 84 |  |
<!-- reference-points:end -->

By phase:

| Phase | What | Status |
|---|---|---|
| 0 | Foundations: CMake+vcpkg skeleton, `libs/sbi-core` (HTTP/2, OAuth2, ProblemDetails, headers, logging, tracing), TLS 1.3 + mTLS | Done. ProblemDetails `cause` (REVIEW-5ae0ef1 SBI-03, v0.2.0 item 4): since 2026-11-15 the 404s of these NFs send the cause their spec defines, one NF per PR (NRF, NEF for AM policy only, then every NEF 404 with a defined cause since ADR-0601, UDR, UDM, PCF, AMF, SMF, NWDAF, SMSF, NSSF, AUSF, ADRF, DCCF, EIR, GMLC, LMF; ADR-0577..0601), and the UDM answers 502 `INBOUND_SERVER_ERROR` when its UDR is overloaded (ADR-0602); BSF, MFAF, CHF and NSACF need none. Open: the rest of the NEF (closed 2026-11-21 by ADR-0601, #52), `invalidParams`, BSS services (status: docs/reviews/REVIEW-5ae0ef1.md). Update 2026-11-23: `invalidParams` (TS 29.500 Table 5.2.7.2-1 NOTE 1) is in progress: sbi-core can carry it (ADR-0607, #58), and the UDR (ADR-0609, #60) and SEPP (ADR-0610, #62) send it for every NOTE 1 answer whose parameter they know; UDSF, NRF, UDM and SMF are open PRs (#63, #64, #67, #72); the 422s of the JSON parse helpers still carry none (ADR-0607). BSS services: the user chose the TM Forum `Error` for the TMF servers (ADR-0612); the TMF620/632/651/654 swaggers are vendored (ADR-0611, #59) and `libs/tmf-core` builds the `Error` (ADR-0612, #61); moving each BSS service onto it is in open PRs #65, #66, #69, #70, #71. Request values put into a peer's URI path are encoded as one path segment (ADR-0570 class) in the UDM, NEF, AUSF and SMF (ADR-0570, ADR-0575, ADR-0606, ADR-0603, ADR-0604); the AMF is open PR #56. Update 2026-11-27: the UDSF (ADR-0608, #63), NRF (ADR-0613, #64) and UDM (ADR-0614, #67) send `invalidParams` too; step 2 for every other NF that answers a NOTE 1 cause is in open PRs #72 and #74-#89 (ADR-0621, ADR-0623..0630, ADR-0632..0639); BSS roaming-interconnect answers the TM Forum `Error` (ADR-0616, #65), the other four BSS services are open PRs #66, #69, #70, #71; the AMF encodes the SUPI in its peer URIs (ADR-0605, #56), so only the PCF is left of the ADR-0570 class. Later 2026-11-27: the NEF, GMLC, AMF, LMF, MFAF, TSCTSF and AAnF step 2 merged too (#74, #84-#89; ADR-0623, ADR-0634..0639), and bss/provisioning and bss/product-catalog answer the TM Forum `Error` (ADR-0615 #66, ADR-0619 #69); still open: step 2 for the SMF, ADRF, NWDAF, PCF, AUSF, BSF, NSSF, CHF, SMSF and EIR (#72, #75-#83) and BSS balance-management and subscriber-management (#71, #70). Update 2026-11-30: all of them merged -- SBI-03 step 2 for the SMF, ADRF, NWDAF, PCF, AUSF, BSF, NSSF, CHF, SMSF and EIR (#72, #75-#83) and BSS balance-management and subscriber-management (#71, #70), so every NF that answers a NOTE 1 cause sends `invalidParams` and every BSS TMF server answers the TM Forum `Error`; the PCF part of the ADR-0570 class merged too (ADR-0641, #92), which closes that class Update 2026-12-04: the HTTP/2 server no longer drops a connection carrying concurrent streams (two overlapping TLS reads; found by the E2E provisioning run, ADR-0667). 2026-12-04: `SBI_WORKER_THREADS` sizes the SBI handler thread pool (ADR-0670). |
| 1 | Codegen spine: `tools/sbi-codegen`, generated DTOs/serializers from the R19 YAML | Done |
| 2 | Control-plane core: NRF, AMF, SMF, UDM, UDR, AUSF, PCF; UE registration + PDU session establishment end-to-end | Done. Open (2026-12-20): the AMF and the SMF do not call the UDM (N8, N10), nor the AMF the NSSF (N22) or the 5G-EIR (N17); they use fixed or configured values instead, and the calls are planned ([`docs/REFERENCE_POINTS.md`](docs/REFERENCE_POINTS.md)). Update 2026-12-01: the AMF now delivers Namf_EventExposure notifications (registration state and NR location, at registration, deregistration, path switch and handover) to its subscribers, the AMF input of NWDAF UE mobility analytics (ADR-0651, open PR). Update 2026-12-02: the AMF pages a CM-IDLE UE for an N1N2MessageTransfer (NGAP Paging, 202 ATTEMPTING_TO_REACH_UE) and delivers the stored N1/N2 information on the UE's Service Request, or notifies UE_NOT_RESPONDING when T3513 expires (TS 23.502 4.2.3.3, the AMF part; ADR-0656, open PR; the SMF/UPF downlink-data trigger is not built yet). Update 2026-12-03: the SMF part of the downlink-data trigger is built: buffering on at AN release, a PFCP Downlink Data Report leads to the N1N2MessageTransfer that pages the UE, and the N2 SM information goes back on Service Request (ADR-0660, open PR); the UPF downlink buffering and the AMF calls that drive it are still to come, so it runs only in a test with a scripted UPF. Update 2026-12-02: the SMF selects PDU session type IPv4, IPv6 or IPv4v6 and allocates a /64 IPv6 prefix, off until a DNN has an IPv6 prefix pool (ADR-0655, open PR); Router Advertisement and the UPF IPv6 path are not done. Update 2026-12-03: the SMF delivers Nsmf_EventExposure PDU_SES_EST and PDU_SES_REL and relays a UPF_EVENT subscription to the session's UPF (Nupf_EventExposure, found through the NRF), the SMF part of NWDAF UE Communication analytics (ADR-0662, open PR); one SUPI per UPF_EVENT subscription, no any-UE or group target Update 2026-12-04: the AMF sends the Registration Accept in an NGAP Initial Context Setup Request carrying KgNB, which the first UERANSIM pilot showed was missing: without it the gNB had no UE context for the PDU session's tunnel (ADR-0665). Update 2026-12-06: the SMF installs the PCF's service data flow rules: a PDU session on DNN `ims` gets the voice media flow as its own GBR QoS flow (5QI 1) in the NAS Accept and the N2 setup, its own PFCP PDRs, QER and rating-group URR, and its own rating group in the CHF Create, usage Updates and Release; an online flow without units has its gate closed (ADR-0745). The UPF's SDF classification is a separate PR, so voice media is not yet counted end to end. Update 2026-12-06 (ADR-0749): the AMF also serves a second PDU session while the UE is registered (the IMS session next to the internet one), and checks uplink NAS messages against the COUNT estimated from their own sequence number (TS 24.501 4.4.3.1); verified end to end with the patched UERANSIM. Update 2026-12-07 (ADR-0754): the AMF answers the mobility and periodic registration update a UE sends after a radio link failure (a REGISTRATION REQUEST with its 5G-GUTI, TS 24.501 5.5.1.3), with a new 5G-GUTI and a TAI list, or rejects it with cause #9 so the UE registers afresh; both Registration Accepts now carry a TAI list. This, not a missing Service Request, is why UEs of the v0.3.x qualification run never recovered. Re-activating their PDU sessions on the new connection is the next step. That step is ADR-0755 (open PR): the AMF deactivates the user plane at the SMF on an AN release and re-activates it on a SERVICE REQUEST or registration update, sending the SMF's N2 SM information with the Accept in one INITIAL CONTEXT SETUP REQUEST (TS 23.502 4.2.6, 4.2.3.2). Update 2026-12-24: the SMF reads the subscription at the UDM (N10, ADR-0876) and the AMF asks the NSSF (N22, ADR-0870, ADR-0871); registration of the AMF at the UDM (N8) and the 5G-EIR check (N17) are still open. Update 2026-12-25: the AMF asks the 5G-EIR about a phone at its initial registration (N17, ADR-0894); N8 registration is still open |
| 3 | User plane: N4/PFCP, UPF datapath (an eBPF/XDP uplink GTP-U decapsulation path; lab veth/netns fixture, not a gNB-facing N3; no downlink and no LI hook) | Done for what is stated. Update 2026-11-27: downlink (v0.3.0 item 1) started. Tracing it found that no NGAP PDU Session Resource Setup was ever sent at PDU session establishment, so the gNB never got the N3 tunnel. The SMF now sends the N2 SM information (TS 23.502 4.3.2.2.1 step 11) and installs a downlink PDR that matches the UE IP and carries the QFI (ADR-0642, open PR); the AMF side (steps 12-15) and the UPF downlink datapath are the next two PRs (update 2026-11-28: the AMF now sends NGAP PDU Session Resource Setup Request and forwards the gNB's Response to the SMF, which installs the gNB tunnel at the UPF, ADR-0643, open PR; the UPF downlink datapath remains); update 2026-11-29: a userspace downlink (ADR-0645, open PR): packets for a UE address read from the TUN device leave as GTP-U G-PDUs with the PDU Session Container (QFI) to the gNB's tunnel; the downlink half only, no end-to-end ping yet because the XDP uplink is still on the lab veth, and no downlink usage counting. Update 2026-11-29: the URR counts downlink octets toward charging and usage reports carry Total, Uplink and Downlink Volume (ADR-0646, open PR). Update 2026-11-29: a userspace N3 uplink receives the gNB's G-PDUs on the advertised address, UDP 2152, and answers Echo Requests (ADR-0647, open PR); the end-to-end ping still needs the lab's N6 route and NAT. Update 2026-11-30: all of v0.3.0 item 1's code is merged -- the SMF part (ADR-0642, #93), the AMF part (ADR-0643, #95), the UPF userspace downlink (ADR-0645, #98), the Volume Measurement IE (#99), downlink usage counting (ADR-0646, #100) and the userspace N3 uplink (ADR-0647, #101); the lab N6 route and NAT are an open PR (ADR-0650) and no end-to-end ping has been run. Update 2026-11-30: the lab UPF container routes the UE pool to upf-tun0, forwards and source-NATs on egress (ADR-0650, open PR), the last piece the end-to-end ping needs besides the UPF PRs; the ping itself has not been run. Update 2026-12-02: `libs/pfcp-core` encodes and decodes the whole TS 29.244 8.2.62 UE IP Address IE, IPv6 and IPv4v6 included (ADR-0657, open PR); the SMF and UPF do not use it yet. Update 2026-12-02: the UPF exports its TS 28.552 N3, N6 and N4 measurements as metrics (ADR-0654, open PR); no throughput figure is measured yet. Update 2026-12-03: the UPF notifies Nupf_EventExposure USER_DATA_USAGE_MEASURES (the session's uplink, downlink and total octets from its URR, one-time or periodic), the UPF input of NWDAF UE Communication analytics (ADR-0661, open PR); a session without a URR, or a UPF without a datapath, has nothing to report. 2026-12-04: the XDP datapath holds 262,144 sessions (was 64) and sends one usage report per quota crossing (ADR-0669). Update 2026-12-24: IPv6 and IPv4v6 sessions, off by default (ADR-0881). Update 2026-12-24: handover between two gNBs with traffic, over N2 and with a path switch (ADR-0882). Update 2026-12-24: an application moves the traffic of a running session to a UPF near it (NEF, BSF, UDR, PCF, SMF), and the SCP forwards requests, off by default (ADR-0883; [`docs/operations/sbi-communication.md`](docs/operations/sbi-communication.md)). Update 2026-12-24: both directions work over N3 with a simulated phone and gNB; buffering for idle phones, IPv6, rates per flow, N9 and handover are built (ADR-0863, ADR-0878, ADR-0879, ADR-0881, ADR-0882) |
| 4 | Charging + TM Forum SID/BSS layer | Live-verified end to end. 2026-12-04: no false CDR sequence-gap alarms, and each SMF session's charging Updates reach the CHF in order (ADR-0668). 2026-12-04: no false CDR sequence-gap alarms, and each SMF session's charging Updates reach the CHF in order (ADR-0668). 2026-12-04: the CHF batch CDR insert no longer blocks other CDR writes, and a short Doris load is logged (ADR-0672).. 2026-12-04: the product catalog accepts a TMF620 `prodSpecCharValueUse` without `id`, which v4.1.0 makes optional (ADR-0671). 2026-12-24: records survive a CHF crash (ADR-0861), a repeated request is never charged twice (ADR-0880), balance, record and bill carry one amount (ADR-0867), each customer can be rated from their own products (ADR-0850, off by default), and orders change, suspend and end a customer (ADR-0876) |
| 5 | NWDAF + AI/ML pipelines | In progress — AnLF (Nnwdaf_AnalyticsInfo + EventsSubscription + DataManagement; NF_LOAD from data collected via the DCCF, predicted with the MTLF's model in-process via ONNX Runtime; ABNORMAL_BEHAVIOUR from real charging data, SERVICE_EXPERIENCE from the SMF QOS_MON feed aggregated per S-NSSAI, ADR-0358/0360/0368/0369/0379), MTLF (Nnwdaf_MLModelProvision, Python training sidecar + MLflow, models through the ADRF, ADR-0369), MFAF (ADR-0365), DCCF (ADR-0366), ADRF (ADR-0367) on the no-in-process-state architecture of ADR-0359; Nnwdaf_MLModelMonitor accuracy loop (ADR-0370); the VFL hook -- Nnwdaf_VFLTraining/VFLInference subscription surface (ADR-0380); Nnwdaf_MLModelTraining subscription CRUD and model notification (ADR-0471, FL round logic next); an optional LLM extension seam is specified but not built (ADR-0470); next roaming / HFL (ADR-0359 step 6). Update 2026-11-30: NWDAF analytics coverage is the v0.3.0 headline (user decision); SLICE_LOAD_LEVEL (TS 23.288 6.3) is computed from the NSACF's slice counts collected through the DCCF, statistics only (ADR-0649, open PR); 4 of the 23 R19 analytics IDs. Next: AMF event delivery, which UE_MOBILITY and UE_COMMUNICATION need. Update 2026-12-02: the AMF event delivery merged (ADR-0651, #107), and UE_MOBILITY for one SUPI is computed from the AMF's location reports collected through the DCCF, statistics only (ADR-0652, open PR); 5 of the 23 once it merges. NETWORK_PERFORMANCE (number of UEs per TA, ADR-0653, open PR) uses the same reports; 6 of the 23 once both merge. Both have merged, and so have QOS_SUSTAINABILITY (ADR-0742) and USER_DATA_CONGESTION (ADR-0743), statistics from the SIMULATED OAM cell throughput (ADR-0740, ADR-0741): 8 of the 23 on main. UE_COMMUNICATION (ADR-0756, open PR) is statistics for one SUPI from the UPF usage reports collected through the SMF; 9 of the 23 once it merges Update 2026-12-24: UE_COMMUNICATION has merged (9 of the 23). The first closed loop runs end to end with a simulated phone: charging records, usage per window, a trained model, ABNORMAL_BEHAVIOUR, and a lower session AMBR from the PCF over N23 and N7 (ADR-0885). Update 2026-12-27, for the version after v0.4.0: applications outside the core get the analytics through the NEF (ADR-0937), and DN_PERFORMANCE tells the traffic rate per data network and slice from the UPF's counters, without delay and loss, which nothing measures yet (ADR-0938): 10 of the 23. SM_CONGESTION tells which phones the congestion control of the SMF kept waiting, and how much (ADR-0939, ADR-0940). DISPERSION tells at which cells and on which slices phones use their data; numbers of messages are not counted (ADR-0941). PDU_SESSION_TRAFFIC tells how much of a phone's traffic is in the flows expected in a session, from volumes per flow of the UPF (ADR-0942). NSI_LOAD_LEVEL tells the load of a slice and its instance with the numbers of phones and sessions (ADR-0943). MOVEMENT_BEHAVIOUR tells how many phones were in an area and which share of them moved, without speed or direction (ADR-0944). SIGNALLING_STORM tells which AMF gets too many requests and from which phones, from the counts the AMF reports (ADR-0945, ADR-0946): 16 of the 23 |
| 6 | R19 feature NFs (Tier 2/3) | In progress — 10 of 16 Tier 2 NFs built (5G-EIR, SMSF, GMLC, LMF, NSACF, NWDAF-AnLF, MFAF, DCCF, ADRF, UDSF) the SEPP in part (N32 with TLS security or PRINS, telescopic FQDN, ADR-0491-0494; no roaming intermediaries) the AAnF in part (AKMA, ADR-0495-0497) and the TSCTSF in part (AF requested QoS, ADR-0498); Tier 3 not started. R19 completeness entered the pipeline on 2026-11-01 (ADR-0539..0547): first V2X/A2X in the PCF, AMF, NRF and CHF, then the UAS NFs (TS 29.255, TS 29.257) and the VAE server (TS 29.486) |
| 7 | GUI / operations console | **Started** — React + JSON Forms operator GUI behind a C++ backend-for-frontend (`gui/`, ADR-0420..0425): OIDC login against a real, self-hosted Keycloak realm (ADR-0441 — authorization-code + PKCE, real TOTP MFA gating a real `acr` claim via Keycloak step-up; back-channel logout and per-action step-up still deferred), shop-scoped RBAC + maker-checker + hash-chained audit in the `operator_iam` DB, customer onboarding, TMF620 catalog proposals, approvals, and NF configuration (schemas derived for all 34 components; four-eyes editing live for `product-catalog` only). `oam-gui-bff` is now containerized for compose (Dockerfile, `docker-compose.yml` service, ADR-0442) — the login proof runs a real, compiled `oam-gui-bff` binary in a real container against a real, containerized Keycloak, both sharing the lab CA; the Node/`gui/web` build stage ran and was verified inside Docker, but the C++ builder stage (`vcpkg`, `asn1c`, `cmake --build`) never completed inside Docker in this session — three attempts were all defeated by host network conditions before finishing, disclosed in full in ADR-0442, which also has the exact command for whoever next has a working link to build and reverify the real image. The Helm chart also lands with this ADR but is lint/template-verified only — it does not start in a real cluster yet (no chart in this repo provisions `operator_iam`'s PostgreSQL in-cluster). Dear ImGui engineering console: later track. Scope still fixed: **all** product/tariff/policy configuration must be GUI-editable (ADR-0289); settings of 30 of the 32 built reference points can be changed on the screens at each node, checked in CI ([ADR-0847](docs/decisions/ADR-0847-every-reference-point-is-configured-on-the-operator-screens.md), 2026-12-22) |
| 8 | Lab packaging (`make lab-up`) | Partial (counted 2026-10-08) — Compose builds 33 services from this repo's Dockerfiles: 27 NF services (including the UPF, added by ADR-0466, and the `nwdaf-mtlf` variant), `oam-gui-bff`, `postgres-chf`, and 4 BSS services; Helm charts exist for 9 NFs (amf, ausf, li-admf, nrf, pcf, smf, udm, udr, upf) plus keycloak and oam-gui-bff. **UPF packaging (ADR-0466): the image was built and the container run once on 2026-10-09 (it registers with the NRF over TLS 1.3 + mTLS and serves PFCP; that run found and fixed a missing `libli_core`/`libxml2` and a missing `pki-init` certificate), but the eBPF/XDP datapath does not start in the container (`mount --make-shared /run/netns: Permission denied`, cause not yet determined), no SMF PFCP association was tried, and the Helm chart was never applied to a cluster; the UPF now advertises its auto-detected address (`advertised_ipv4: auto`) instead of `127.0.0.1`, covered by unit tests but not yet exercised SMF-to-UPF in a container.** No `make lab-up` yet (there is no Makefile) Update 2026-12-12: first Kubernetes run (kind, one node): NRF ×1 and NSSF ×2 from this repo's images and charts; both NSSF instances registered and were discovered, and 45 of 45 NSSelection requests succeeded while one pod was deleted (ADR-0763, open PR). Update 2026-12-12: the udr, adrf and charging PostgreSQL stores have versioned schema migrations (`scripts/db/migrate.py`, `deploy/db/migrations.json`) and a backup/restore procedure run once and measured (`docs/operations/schema-migrations-and-backup.md`, ADR-0762, open PR); not yet wired into compose or Helm start-up. |
| P4.12 | Telco-grade hardening (TPS governance, chaos, business alarming, retention, autoscaling) | Done except P11, which is deferred — see [`docs/COMPLIANCE_P1_P15.md`](docs/COMPLIANCE_P1_P15.md) |
| Voice | IMS voice over NR, then SMS, Diameter Ro and 2G/3G calls ([ADR-0745](docs/decisions/ADR-0745-voice-over-an-ims-pdu-session-charged-per-rating-group.md)) | In progress (2026-12-21) — HSS for the IMS (ADR-0819); I-CSCF, S-CSCF and P-CSCF register phones with IMS AKA and IPsec (ADR-0824, ADR-0825, ADR-0831, ADR-0832); phones call each other (ADR-0835); each call asks the PCF for its own voice QoS flow over N5, and the flow ends with the call at the SMF, the UPF, the phone and the radio (ADR-0837, ADR-0838). Voice charging per minute: the UPF measures each call's seconds and the SMF reports them to the CHF (ADR-0806, merged); the CHF answers Diameter Ro for IMS voice in seconds (ADR-0839, merged). The S-CSCF sends calls to application servers over ISC by each user's initial filter criteria, with their default handling (ADR-0840, merged). The IMS-GWF charges IMS calls online over Diameter Ro towards the CHF: a reservation before the call goes on, updates while it lasts, 403 with no credit and a release when the credit is used up (ADR-0841, PR open, merged 2026-12-21 as #283; on rating group 12 of its own, apart from the bearer's rating group 2 at the SMF, and in the lab call path by the S-CSCF's shared filter set 1). Next: voice charging, Diameter Ro (the IMS-GWF that sends it; built since ADR-0841), SMS, 2G/3G calls. SMS started: the UDM finds the SMSF of a phone number and tells the SMS-GMSC when the phone can take SMS again (ADR-0842, PR open; merged 2026-12-22 as #285); the SMSF sends a phone's SMS to the SMS-IWMSC and brings the Service Centre's answer back to the phone (ADR-0843, PR open; merged 2026-12-22 as #286); the SMSC, the message centre, stores each SMS in its own PostgreSQL and delivers it, or waits for the UDM's alert when the phone is away ([ADR-0844](docs/decisions/ADR-0844-the-smsc-takes-stores-and-forwards-sms-over-sbi-sms-iwmsc.md), PR open; the SMSF does not register phones at the UDM yet, so outside the tests a recipient counts as away; since [ADR-0845](docs/decisions/ADR-0845-the-smsf-registers-at-the-udm-and-checks-the-sms.md), PR open, it does and it checks the SMS subscription); the SMSF and the message centre follow. Not yet: emergency calls, application servers (the S-CSCF routes to them since ADR-0840; no service AS yet), a call that waits for its QoS flow. No test run has carried calls yet. SMS are charged at the CHF over N46: reserved first, paid when delivered, refused without credit (ADR-0848, PR open). |

**Phase 2** — all 7 NFs implemented; both target procedures (TS 23.502 §4.2.2.2.2 UE Registration,
§4.3.2.2.1 PDU Session Establishment) verified end-to-end over real NGAP/N2 (SCTP + ASN.1 PER) and
NAS-5GS in a single `nr-gnb`/`nr-ue` interop run: NG Setup → Initial Registration (including a real
SQN resynchronization) → SecurityModeCommand/Complete → RegistrationAccept → AM Policy Association
with PCF → PDU Session Establishment, built from PCF's real QoS decision and delivered to the UE
via `Namf_Communication`. See `docs/DECISIONS.md` ADR-0032–ADR-0038 and
[`docs/TRACEABILITY.md`](docs/TRACEABILITY.md) for exactly what was proven how. That flow was
originally a manual `nr-gnb`/`nr-ue` interop run; ADR-0264–ADR-0267 turned it into an automated
regression test, driving the same procedures from the project's own test gNB and UE over a real
SCTP association (`AmfNgapTestGnb.RegisteredUeEstablishesARealPduSession`).

**Phase 3** — UPF registers with NRF, answers PFCP Heartbeat/Association/Session Establishment;
SMF discovers UPF via `Nnrf_NFDiscovery` and creates a real N4 session on every PDU Session
Establishment. The eBPF/XDP datapath passes the BPF verifier, registers TEIDs from real PFCP
signalling in a live BPF map, and decapsulates a real GTP-U packet end-to-end to the TUN device.
See ADR-0043.

**N28/Sy** — the spending-limit chain now runs end to end, CHF → PCF → SMF: PCF pushes a real
`SmPolicyNotification` to the `notificationUri` SMF supplies, and SMF serves the `pcf-notify`
callback it had been advertising since ADR-0038 with nothing behind it. The status→policy mapping
is **operator data** (`policy_counter_actions` in `config/pcf.json`), not code, because TS 29.594
leaves `currentStatus` a free-form string the spec never enumerates — the GUI that edits that data
lands with Phase 7 (ADR-0286). Update 2026-12-20: the status also changes by
itself when a subscriber's spending reaches a configured limit (`policy_counters` in `config/chf.json`,
ADR-0833); before, only an operator could change it.

**Phase 4** — CHF live-verified for the full charging lifecycle (`Nchf_ConvergedCharging`
Create/Update/Release, real quota-consumption tracking and re-authorization closing the loop
through UPF usage measurement and a live PFCP Session Modification, ADR-0050). Real legacy
interconnect (SS7 M3UA+SCCP, TCAP, MAP, CAP/CAMEL, Diameter Gy/Rf) and a real TM Forum BSS layer
(product-catalog/TMF620, balance-management/TMF654, subscriber-management/TMF632,
roaming-interconnect/TMF651) are all live-verified over mTLS. GSMA TAP3 roaming-CDR encoding is
wired end-to-end. See [`docs/CHARGING_MAPPING.md`](docs/CHARGING_MAPPING.md) for the SID/BSS field
mapping. Balance management serves its TMF654 SBI on the sbi-core worker pool since 2026-12-18
([ADR-0808](docs/decisions/ADR-0808-balance-management-serves-its-sbi-on-the-worker-pool-not.md)),
after the v0.3.3 qualification calibration showed every CHF reserve queueing on one thread. Subscriber
management and roaming interconnect followed on 2026-12-19, and product catalog in its own change
([ADR-0815](docs/decisions/ADR-0815-product-catalog-subscriber-management-and-roaming.md)).
Its audit trail (`balance_mgmt.audit_record`) is partitioned by day like the other balance event
tables, and the charging PostgreSQL vacuums in smaller passes ([ADR-0817](docs/decisions/ADR-0817-balance-audit-record-partitioned-by-day-and-charging.md), proposed
2026-12-19; an A/B load run decides whether the settings stay).

**P4.12 (telco-grade hardening)** — per-protocol TPS spike protection across **all three** protocol
front doors (SBI on the 22 servers that existed then, Diameter, and SS7/M3UA — ADR-0280/0285/0288, each off unless
configured; 24 of today's 27 NF configs carry a `tps` setting, and `nrf`, `li-mdf` and `li-mdf3` do not, which has not been investigated); chaos tests that kill CHF mid-session and partition the balance store, asserting no
lost usage and no double-charge (ADR-0281); business-level alarming wired to real exported metrics
with Prometheus rules (ADR-0282); CDR retention that archives before it deletes (ADR-0283).

Two things that hardening deliberately did **not** close, both recorded rather than glossed:
**P8 autoscaling is blocked by architecture** — only UDR and CHF hold no in-process state, so only
UDR has an HPA; moving the other NFs' state out of process is scheduled with **P11**
(ADR-0284). And **P11 geo-redundancy itself is deferred** by decision. The full matrix, including a
ranked list of what would still block a production deployment, is in
[`docs/COMPLIANCE_P1_P15.md`](docs/COMPLIANCE_P1_P15.md).

<a id="e2e-scale-test"></a>
<h2 align="center">End-to-end scale test — every release</h2>

Every release, starting with v0.3.0, is qualified by one end-to-end run on a single machine:
**100,000 provisioned subscribers and 10 million CDRs**. The CDRs come from simulated phones
through the real 5G core and charging path, not from a synthetic CDR generator. Each release's
notes carry that run's measured results; nothing in this section is extrapolated.

IMS calls, 4G, 3G and 2G voice and SMS join this run with the first release that contains them
([ADR-0836](docs/decisions/ADR-0836-release-qualification-runs-include-ims-4g-3g-and-2g-calls.md)). No run has tested them yet.
v0.4.0 is the first release with IMS calls and SMS. It is published before its run; the results will be
added here. Update 2026-12-24: v0.4.0 is not published yet (see [New for v0.4.0](#new-for-v040)).
Update 2026-12-29: v0.4.0 was tested before it is published, with IMS calls, 3G and 2G calls and SMS; its results are below, after those of the first run.

**The path under test:** UERANSIM UEs and gNBs → AMF and SMF (N1/N2/N4) → UPF (XDP datapath,
usage reporting) → SMF → CHF (`Nchf_ConvergedCharging` over HTTP/2 with mTLS) → CDRs in Apache
Doris. Subscribers are provisioned through the BSS provisioning API, a resumable order saga
(ADR-0382), into the UDR and the BSS. Later orders change the product, suspend, resume or end the
service (ADR-0876); open sessions follow at once.

**First run: the baseline, 2026-12-04 20:02 to 2026-12-05 17:14 IST, on a pre-v0.3.0 build** (ADR-0744)

| | Measured |
|---|---|
| Subscribers provisioned | 100,000: 80,000 consumer (prepaid) and 20,000 enterprise (postpaid). Each has UDR authentication, subscription and policy data, plus a BSS party, account, product subscription and balance bucket. Provisioned at 126.6 orders/s, p50 50 ms, p99 199 ms. |
| Attached at once | 500 UEs, 500 PDU sessions, 10 gNBs (UERANSIM v3.3.0); 432–482 of them carrying traffic |
| Traffic | Uplink ICMP from every UE, 1,400-byte packets every 50 ms |
| CDRs | 10,008,711 (4,136 Create, 10,004,575 Update) from 2,132 charging sessions; 252.9 MB in Doris |
| Integrity | 0 sequence gaps, 0 lost rows |
| Sustained rate | about 285 CDR/s on the final build (10-minute windows: 272–308) |
| Machine | One laptop: Intel Core i7-4800MQ (4 cores / 8 threads), 30 GB RAM, 2 TB SATA SSD. The whole core, the BSS, UERANSIM and Doris all ran on it. |
| Software | UERANSIM v3.3.0, Apache Doris 4.1.3 |
| NF errors | 0 in the UPF, CHF, PCF, UDM, AUSF, UDR and NRF. The AMF and SMF log a known line on every registration and session, because no NSACF is deployed. The SMF also logged one OAuth2 token error at startup, before its NRF registration. |

What this run does **not** show:

- **The 10M is cumulative.** It built up over four rounds while bugs found by the run were fixed
  (ADR-0668 to ADR-0672). Only the last round's rate is a capacity figure; the wall-clock time
  to 10M is not.
- **Simulator stability:** UERANSIM v3.3.0's gNB crashed twice under load, so 50 UEs were idle
  for the last ~4.5 hours.
- **Downlink:** echo replies do not reach the UE yet, so the load is uplink volume only. This is
  under investigation.
- **Lab settings:** CDRs are batched, so up to 1 s of them is lost if the CHF is killed; all
  subscribers share one test K/OPc; the tariff is zero-rated.
- **Not a production capacity claim:** this is one laptop, with no redundancy.

**v0.4.0, 29 December 2026, 07:18 to 15:50 Dubai time**: 100,000 customers, 250 phones, calls and SMS at 20 a second, on one laptop

| | Measured |
|---|---|
| Customers | 100,000: 80,000 consumer and 20,000 enterprise, on nine products; 99,955 were drawn by the traffic and each of them has CDRs |
| CDR rows | 2,007,731, of them 787,434 final; 65 a second |
| Calls and SMS | 612,398 started and completed, 0 failed: VoNR 175,069, VoLTE 175,451, 3G 43,804, 2G 43,538, SMS 174,536 (all delivered) |
| Charges | 787,209 checked against a price worked out apart from the CHF, 0 wrong; 100 enterprise bills, 0 wrong |
| Data | 121,160,974,000 octets, equal in the UPF, the CHF and the CDRs |
| Integrity | 0 stored twice, 0 sequence gaps, 0 sessions left open, 0 restarts |
| Product cases | 107 cases for 100 consumers and 100 enterprise customers each: 21,400 customers, 0 wrong; 201 bills of families, departments and their company, 0 wrong |
| Roaming | 5,000 sessions in another network, 0 failed, all at the roaming price |
| Speed steps, up / down | 203.4 / 201.7 Mbit/s without a limit; 98.3 / 96.3 in the 100 step; 9.6 / 9.6 in the 10 step; 1.0 / 1.0 in the 1 step, also over 60 seconds |
| Usage by analytics | equal to the CDRs to the octet |
| Retest with grants of at most 512 MB (ADR-0970) | the 107 cases again for 21,614 new customers, 201 shared and 100 enterprise bills: 0 wrong; 186.8 Mbit/s on the 10 GB bundle with the limit and without it |
| Slowdown during a session of the 10 GB bundle | 194.2 to 4.7 Mbit/s by a 5 Mbps rule, 62.6 seconds and 1.53 GB after the burst began; back to 204.5 afterwards |

What this run does **not** show:

- **Radio.** Data and voice media come from 250 simulated phones. Calls, SMS and the product cases are the requests that the network functions send the CHF.
- **Slow faults.** It ran 8.5 hours, not days.
- **Late starts.** 12.7 % of the calls and SMS started more than a second late. All were completed and charged; the cause is not found.
- **The model for abnormal use.** It had 151 of the 500 usage windows it needs, so the analytics worked by the average of the day. A burst of 300 MB after 30 sessions of 1 MB brought one session from 212 to 4.7 Mbit/s by the 5 Mbps rule of the PCF, and back after its 600 seconds. With the 10 GB bundle it did **not** act within the session: the whole bundle is one quota, so the analytics saw the use only at the end. Since then the CHF grants at most 512 MB at once ([ADR-0970](docs/decisions/ADR-0970-a-data-grant-is-at-most-512-mb-so-a-session-comes-back-for.md)); the retest above shows a session of that bundle slowed while it runs. The main run was not repeated with this change.
- **Calls while the disk is slow.** In the longer run after the main test, 62 of about 590,000 calls and SMS, all VoNR or VoLTE, got the CHF's answer too late while the disk was slow. No finished charge was wrong. v0.5.0 serves the calls of a connection side by side.
- **A real 2G or 3G exchange (MSC).** 2G and 3G calls were charged for this project's test client only. A real exchange packs two CAP parameters in another way and cannot be charged with v0.4.0; the correction comes with v0.5.0.
- **The mix of the later rule.** From v0.5.0 half of the customers are enterprise and all cases are equal ([test plan](docs/RELEASE_TEST_PLAN.md)).

**Since the first release: 1,642,998 customers set up and 85,335,442 CDRs** ([register](docs/RELEASE_TEST_PLAN.md#total-since-the-first-release)).

<h2 align="center">Open-source products</h2>

**With the license each actually ships under** (from the vcpkg port
metadata and the projects' own LICENSE files — not recalled). P1 is strict OSI-only; the two rows
that need a word are marked.

| Layer | Product | Version | License |
|---|---|---|---|
| CDR analytics / feature store | Apache Doris | 4.1.3 | Apache-2.0 |
| Event bus | Apache Kafka (KRaft) | 3.9.0 | Apache-2.0 |
| Relational | PostgreSQL | 16 | PostgreSQL License |
| Partition automation (`charging` event tables) | pg_partman | 5.5.0 | PostgreSQL License (ADR-0392) |
| Session cache | **Valkey** | 8 | BSD-3-Clause — replaces Redis 7.4 (RSALv2/SSPL, not OSI), per ADR-0044 |
| Inference | ONNX Runtime | 1.23.2 | MIT |
| Model tracking | MLflow | sidecar | Apache-2.0 |
| Model training (sidecars) | scikit-learn · skl2onnx · onnx | sidecar | BSD-3-Clause · Apache-2.0 · Apache-2.0 |
| HTTP/2 · TLS | nghttp2 · OpenSSL · curl | 1.69 · 3.6.3 · 8.21 | MIT · Apache-2.0 · curl |
| Async | Boost.Asio / Beast | 1.91 | BSL-1.0 |
| JSON | nlohmann/json · simdjson | 3.12 · 4.6.6 | MIT · Apache-2.0 OR MIT |
| Kafka client | librdkafka | 2.14.2 | BSD-2-Clause (port metadata unset; LICENSE file verified) |
| DB clients | libpqxx · redis-plus-plus · libmariadb | 8.0.2 · 1.3.15 · 3.4.8 | BSD-3-Clause · Apache-2.0 · LGPL-2.1+ |
| Telemetry · logging | opentelemetry-cpp · spdlog | 1.28 · 1.17 | Apache-2.0 · MIT |
| Auth | jwt-cpp | 0.7.2 | MIT |
| Errors | tl-expected | 1.3.1 | CC0-1.0 — a public-domain dedication OSI declined to list (2012). Permissive; **flagged for P1 review**, not hidden |
| Tests | GoogleTest · libFuzzer | 1.17 | BSD-3-Clause · Apache-2.0 WITH LLVM-exception |
| Operator GUI (`gui/web`) | React · JSON Forms (core/react/vanilla) | 19.3 · 3.8.0 | MIT · MIT |
| GUI build only | TypeScript · Vite (rolldown, lightningcss) | 5.9 · 8.3 | Apache-2.0 · MIT (MIT, MPL-2.0) — whole npm lockfile gated OSI-only by ctest (ADR-0420) |
| Operator GUI identity provider | Keycloak | 26.0 | Apache-2.0 — self-hosted OIDC, authorization-code + PKCE, TOTP MFA (ADR-0441) |

<h2 align="center">Commercial products the CHF/BSS model supports today</h2>

Product and tariff definitions are **TMF620 catalog data, not code** (principle P7): CHF's rating
engine reads `ratingGroup`, `validityTime`, `quotaHoldingTime` and the volume/time/unit quota
thresholds from a `ProductOfferingPrice`'s own `prodSpecCharValueUse` extension points, and grants
from its `unitOfMeasure`. So the shapes below are expressed by configuring offerings, not by
changing C++.

Stated at the honest level of detail — what is really expressible today, and what is not:

| Commercial product | Status | What backs it |
|---|---|---|
| **Slice- / UPF- / DNN-scoped bundle** (e.g. 10 GB on slice 1, 5 GB on slice 10, or an allowance tied to one UPF) | **Supported** | a `chargingScope` characteristic on the offering price constrains it by any attribute the N40 request carries — `sNSSAI`, `uPFID`, `dnnId`, `ratType`, `hPlmnId`, `servingCNPlmnId` and more (ADR-0303). An array means any-of, so one bundle can span several slices. Catalog data, so a new scoped product is not a code change. **All three protocols**: N40 scopes on the TS 32.291 request, Diameter Gy on every AVP the peer sent — by wire code (`Gy.avp.432`) and by real TS 32.299 name (`Gy.Rating-Group`), 613 names cross-checked four ways — and CAMEL/CAP on the InitialDP's own parameters (ADR-0346, ADR-0351). **CAP scoping is not yet exercised end-to-end** — unit-tested at the edges only, see ADR-0351 Update 2026-12-06 (ADR-0753, after v0.3.0): the SMF now sends the session's DNN and S-NSSAI to the CHF on N40 (`pDUSessionChargingInformation`); in v0.3.0 it sent neither, so DNN- and slice-scoped prices could not match on N40 traffic (found by the v0.3.0 qualification run). |
| **Data bundle** (e.g. 10 GB) | **Supported** | `unitOfMeasure` GB/MB → `GrantedUnit.totalVolume`, with real quota consumption tracking and re-authorization driven by UPF usage measurement over PFCP (ADR-0050); granted in parts of at most 512 MB, `max_volume_grant_megabytes` of the CHF (ADR-0970) |
| **Service-unit bundle** (e.g. N events/messages) | **Supported** | any non-GB/MB `unitOfMeasure` → `GrantedUnit.serviceSpecificUnits` |
| **Prepaid / real-time balance** | **Supported** | reserve-then-finalize against a TMF654 balance bucket; CHF refuses to record a reservation it could not make, so no traffic is served against money that was never held (ADR-0281). **Finalization is proportional to reported usage** (ADR-0297): a subscriber who uses 1 GB of a 5 GB reservation is charged for 1 GB, on both the HTTP `Nchf_ConvergedCharging` Release and the Diameter Gy CCR-T paths. Over-usage never debits more than was reserved. **Optional settlement on the sum of usage intervals** (ADR-0804, `usage_settlement_mode` = `sum_of_intervals`, paired with the SMF/UPF `since_last_report` of ADR-0803): the HTTP Release then settles on every Update's interval plus its own, kept per ChargingDataRef in Redis, with a retransmitted Update counted once; the default `release_figure` is unchanged. Gy CCR-T still settles on its own figure |
| **Tiered / fair-use throttling** | **Supported** | an operator maps a spending-limit status to an `authSessAmbr` change in `policy_counter_actions`, which PCF pushes to SMF (ADR-0286); SMF installs it as a real PFCP `CreateQer` with an MBR at establishment (ADR-0308), and **re-authorises it mid-session** when a spending limit is later crossed -- a changed `authSessAmbr` becomes an N4 `UpdateQer` (or `CreateQer` if the session had none) that UPF accepts (ADR-0328), so hitting a quota throttles a session already in progress rather than only a new one. The rate the UE is told in the NAS Accept and the rate UPF enforces come from one read of PCF's decision, so they cannot drift. An `authSessAmbr` this build cannot parse sends **no** QER and logs loudly, leaving the session unthrottled rather than throttled by a guessed value. The UPF holds both directions to that rate, downloads included, since [ADR-0846](docs/decisions/ADR-0846-the-upf-holds-a-session-to-its-uplink-and-downlink-session.md) (2026-12-22; before it, one uplink path only); measured in unit tests at 1, 10 and 100 Mbps, not yet with real traffic |
| **Voice + data bundle** | **Supported (monetary pooling)** | one offering price whose `ratingGroup` is an array covers several rating groups, so voice and data are a single product with one price, validity and lifecycle rather than two that drift apart (ADR-0309). Spend was always pooled — both debit the same balance bucket. **Not** pooled: a single *unit* allowance decremented by both ("10 GB usable as data or minutes"), which would need a minutes-to-octets conversion no specification defines. A CAP-charged call priced in SEC/MIN is billed for the seconds used (ADR-0304); one priced in GB still bills its whole grant. Voice usage through the whole core is being built (ADR-0745): an IMS PDU session whose voice flow has its own rating group; the PFCP SDF Filter IE and the PCF's voice PCC rule are done. The UPF part is in an open PR: the voice PDR shares the session's N3 tunnel, voice packets (IPv4) are classified by the PDR's SDF filter and counted and reported under their own URR, in their own QoS flow downlink; the voice QER's gate is enforced (a voice flow charged online with no units granted is dropped, fail closed), its bit rate is not enforced yet. Update 2026-12-06 (ADR-0745 voice phase 1, test kit): an IMS PDU session (DNN `ims`, pool 10.46.0.0/16) in the UERANSIM UE config, a LAB voice+data offering (RG 1 data per 100 MB, RG 2 voice media per 1 MB, `scripts/e2e-voice/seed-voice-data-offering.sh`), an RTP-like media generator (`tools/voice-rtp`, simulated G.711 media, no SIP/IMS signalling) and a pilot that counts CDRs per rating group (`scripts/e2e-voice/pilot.sh`); RG 2 CDRs need the SMF and UPF voice parts of ADR-0745. Per-call voice (ADR-0745 phase 2, open PR): an N5 AF session's media component becomes a PCC rule the SMF adds by a network-requested PDU session modification (N1 command, NGAP PDU Session Resource Modify, N4 SDF rules); stock UERANSIM cannot take part yet, so no call has been run end to end. Update 2026-12-06: UERANSIM is patched for that modification in the project's public AGPL-3.0 fork (ADR-0747, open PR); built, not yet run against the core. Update 2026-12-06 (ADR-0750): for a call added to a running IMS session (ADR-0745 phase 2) only the downlink voice octets are rated on the voice rating group; its uplink octets are rated on the session's rating group until Traffic Endpoints. Update 2026-12-06 (ADR-0752, after v0.3.0): the CHF now rates every price of an offering, not only the first, so the voice kit's offering with a separate RG 1 data price and RG 2 voice price charges both; in v0.3.0 only its first price was consulted, and the v0.3.0 qualification run used one price with `ratingGroup` `[1, 2]` instead. |
| **Roaming bundle** | **Partial — rating done, settlement not** | rating now distinguishes roaming from home traffic: a derived `roaming` attribute (`servingCNPlmnId != hPlmnId`) scopes an offering, so one roaming tariff covers every partner network rather than needing one offering per PLMN, and it composes with slice/DNN scopes (ADR-0305). Omitted rather than defaulted when the request carries no PLMN pair, so home traffic is never silently rated as roaming or the reverse. TMF651 `InterconnectAgreement` and `libs/tap3-core` (GSMA TD.57 TAP 3.12, 112 codec functions, both directions) exist; **TAP IN/OUT batch processing is not built yet** (C5 of ADR-0300), and RAP (TD.32) / NRTRDE (TD.35) would need those documents |
| **Time-based bundle** (e.g. 24-hour pass, per-minute voice) | **Supported** | a `unitOfMeasure` of SEC/MIN/HOUR/DAY produces a real `GrantedUnit.time` (ADR-0304), finalized proportionally against elapsed seconds. This one change also closed two disclosed deferred items it was the root cause of: CAP's `maxCallPeriodDuration` was always 0 because it derives from `grant->time`, and CAP could not charge proportionally because its report is in time while its grant was in volume. On 5G PDU sessions the SMF did not report `usedUnitContainer.time` before [ADR-0806](docs/decisions/ADR-0806-upf-measures-duration-and-the-smf-reports-usedunitcontainer.md) (open PR, stacked on ADR-0803): with it the UPF measures duration (DURAT, Inactivity Detection Time) and the SMF reports the seconds, so a per-minute voice bundle is drawn down; not yet run end to end |
| **Shared / family / group bundle** | **Supported** | a TMF654 `Bucket` with `isShared: true` whose `relatedParty` names its members: every member's usage reserves and debits against that one bucket, so a family genuinely draws down a single allowance (ADR-0307). No new resource and no schema change were needed — `isShared` and `relatedParty` are the standard's own fields and both columns already existed. An expired or suspended shared bucket is refused in the store rather than at each call site, and a subscriber never resolves to a bucket they are not a member of |
| **Postpaid billing / invoicing** | **Partial — bill generation done, delivery not** | real TS 32.298 BER-encoded CDRs land in Doris with retention and archival (ADR-0283), and `billing::run_bill` aggregates TMF678 `AppliedCustomerBillingRate` line items into a real `CustomerBill` with derived totals, marking items billed so a re-run cannot double-charge (ADR-0310). Line items are produced from real Release CDRs by `chf::cdrs_to_billing_items`, with the amount the session was settled at and its currency (ADR-0849), and the chain is covered end to end by `test_cdr_billing_chain.cpp`. **Still absent**: a bill-cycle scheduler, delivery, dunning and payment. Mixed-currency accounts and zero-activity bills omit the amount rather than stating a wrong or fabricated one |
| **Slice prices (S-NSSAI)** (e.g. low latency at one price, IoT at another) | **Supported** | the scope `sNSSAI` gives each slice its own price; one price can cover several slices, or one slice together with one data network ([ADR-0303](docs/decisions/archive/ADR-0303-attribute-based-rating-c7-and-the-mechanism-c1-c2-c5-are.md), [ADR-0968](docs/decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md)). The SMF sends the slice of every session. A slice without its own price pays the general price of the offering |
| **Enterprise shared bundle** (e.g. data, Wi-Fi data, calls, SMS, MMS, edge services, nearby discovery and API calls for a department) | **Supported for one level** | the employees of a department share one balance for every service that is charged; each department has its own, gets its own bill, and one bill can cover the whole company ([ADR-0307](docs/decisions/archive/ADR-0307-shared-family-group-buckets-the-standard-already-had-the.md), [ADR-0968](docs/decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md)). Money is shared, not a count of GB or minutes. **Not built:** a limit of the company above its departments, or of one employee inside a department; planned for v0.5.0 |
| **4G data** (e.g. 1 GB on 4G at its own price) | **Supported** | a P-GW charges over Diameter Gy (RFC 8506); a price with the scope `protocol` = `Gy` is for 4G only, so one offering has a 4G and a 5G price ([ADR-0967](docs/decisions/ADR-0967-every-product-of-the-readme-is-charged-and-checked-in-every.md)). Tested with a scripted P-GW, no 4G radio |
| **Wi-Fi data** (e.g. cheaper data at home on Wi-Fi) | **Supported** | a price with the scope `ratType` = `WLAN` or `TRUSTED_WLAN`; the SMF tells the CHF the access of each session ([ADR-0851](docs/decisions/ADR-0851-the-smf-tells-the-chf-the-networks-the-radio-and-the-upf-of.md)), phones come in through the N3IWF or the TNGF ([ADR-0887](docs/decisions/ADR-0887-our-own-n3iwf-and-tngf-in-c.md)) |
| **MMS** (e.g. 100 picture messages) | **Supported** | the MMSC charges sending, for each recipient, and fetching on N100 ([ADR-0926](docs/decisions/ADR-0926-the-mmsc-charges-sending-and-fetching-a-multimedia-message.md)) |
| **Edge services** (e.g. 1,000 discoveries for a provider) | **Supported** | the EES charges registration and discovery of edge applications on N49 ([ADR-0927](docs/decisions/ADR-0927-the-ees-registers-edge-application-servers-and-is-charged.md)); off as shipped (`edge_charging` in `config/ees.json`) |
| **Nearby discovery** (e.g. an app that finds friends close by) | **Supported** | the 5G DDNMF charges announcing, monitoring and matches on N48 ([ADR-0928](docs/decisions/ADR-0928-a-5g-ddnmf-lets-phones-find-each-other-nearby-and-charges.md)); off as shipped (`prose_charging` in `config/ddnmf.json`) |
| **API calls** (e.g. 1,000 calls for a partner) | **Supported** | the NEF charges the calls of an application ([ADR-0897](docs/decisions/ADR-0897-api-calls-through-the-nef-are-charged-at-the-chf.md)); off as shipped (`exposure_charging` in `config/nef.json`) |
| **Tracking of goods** (e.g. find and read the tags in a warehouse) | **Supported from v0.5.0** | the NEF charges each Ambient IoT request on its own rating group ([ADR-0981](docs/decisions/ADR-0981-ambient-iot-the-aiotf-takes-inventories-and-sends-commands.md)); set `rating_groups` in `exposure_charging` of `config/nef.json`. Tested with simulated tags and readers |
| **Drone services** (e.g. flight information for a drone operator, data on a slice of its own) | **Supported from v0.5.0** | the UAV flight assistance API of the NEF has its own price, and the slice scope gives the drone's data another. Tested with simulated drones |
| **Vehicle services** (e.g. settings and data for a fleet) | **Supported from v0.5.0** | the service parameter API of the NEF, which sets the V2X policy of vehicles, has its own price, and so has data on the V2X slice. Tested with simulated vehicles |
| **Analytics** (e.g. 1,000 requests about the load of the network) | **Supported from v0.5.0** | the analytics API of the NEF has its own price; every kind of analytics costs the same |
| **2G and 3G calls** (e.g. 0.08 EUR a minute on 2G) | **Supported from v0.5.0** | the exchange (MSC) asks the CHF over CAP before the call starts and reports how long it lasted; the CAMEL service key is the rating group. Tested with a simulated MSC ([ADR-0985](docs/decisions/ADR-0985-the-chf-speaks-cap-the-way-an-msc-does.md)) |

**Every product is tested in every load run** ([ADR-0967](docs/decisions/ADR-0967-every-product-of-the-readme-is-charged-and-checked-in-every.md)). The main traffic has the bundles of
[`bundles.json`](scripts/e2e-voice/bundles.json); [`product_round.py`](scripts/e2e-voice/product_round.py) orders, charges and bills every product, case by case, and compares
each charge with a price worked out by hand. CI fails when a row of the table above has no test. A pass by time, such as the 24-hour pass, is
charged for the time used, in proportion: one hour of a EUR 2.40 day costs EUR 0.10. A pass with one fixed price for the day is built for v0.5.0
([ADR-0986](docs/decisions/ADR-0986-a-product-for-a-time-is-bought-once-and-ends-by-itself.md)): it is bought next to the customer's own product and ends by itself.

**Shared balances pay for every service**, not only data, calls and SMS: Wi-Fi and 4G data, MMS, edge services, nearby discovery and API calls too, for a family and
for a department. In the cases named *shared* each family and each department has ten people, one for each service.

**All products and their tests.** Prices are test prices, not a rate card. Every bundle's customers also call by VoNR, VoLTE, 3G and 2G and send SMS; what a bundle
does not price is charged at the standard tariff.

| Bundle in the main traffic | Customers of 100,000 | Segment | LAB prices in EUR |
|---|---|---|---|
| Data 10 GB | 10,000 | consumer, prepaid | Data 10.00 per 10 GB |
| Combo voice, SMS and data | 12,000 | consumer, prepaid | Data 4.00 per 5 GB; VoNR 0.02 per minute; VoLTE 0.02 per minute; 3G call 0.02 per minute; 2G call 0.02 per minute; SMS 2.00 per 100 SMS |
| SMS 1000 | 4,000 | consumer, prepaid | SMS 10.00 per 1,000 SMS |
| 100 minutes | 6,000 | consumer, prepaid | VoNR 1.50 per 100 minutes; VoLTE 1.50 per 100 minutes; 3G call 1.50 per 100 minutes; 2G call 1.50 per 100 minutes |
| Family, one balance for four | 8,000 | consumer, prepaid | Data 15.00 per 20 GB |
| Data with speed steps | 10,000 | consumer, prepaid | Data 1.00 per 100 MB |
| Business Combo | 16,000 | enterprise, postpaid | Data 0.80 per GB; VoNR 0.01 per minute; VoLTE 0.01 per minute; 3G call 0.01 per minute; 2G call 0.01 per minute; SMS 1.00 per 100 SMS |
| Business shared, one balance for ten | 20,000 | enterprise, prepaid | Data 50.00 per 100 GB; VoNR 10.00 per 1,000 minutes; VoLTE 10.00 per 1,000 minutes; 3G call 10.00 per 1,000 minutes; 2G call 10.00 per 1,000 minutes; SMS 15.00 per 1,000 SMS |
| Business slice 1-000001 | 7,000 | enterprise, postpaid | Data on the slice 1.20 per GB |
| Business with roaming | 7,000 | enterprise, postpaid | Data at home 0.90 per GB; Data abroad 2.00 per 100 MB |

The product round has 107 cases, each for 100 consumers and 100 enterprise customers: 21,400 customers. From v0.5.0 it has 135: tracking of goods, drones, vehicles, analytics, 2G and 3G calls, a day pass with one price, the limits of a company and speed steps are new (cases 108 to 135).

| # | Offering | Case | Consumer pays (EUR) | Enterprise pays (EUR) |
|---|---|---|---|---|
| 1 | 24-hour pass | 1 minute | 0.001667 | 0.000833 |
| 2 | 24-hour pass | 1 hour | 0.1 | 0.05 |
| 3 | 24-hour pass | 12 hours | 1.2 | 0.6 |
| 4 | 24-hour pass | 24 hours | 2.4 | 1.2 |
| 5 | 1-hour pass | 15 minutes | 0.15 | 0.075 |
| 6 | 1-hour pass | 60 minutes | 0.6 | 0.3 |
| 7 | 7-day pass | 1 day | 2 | 1 |
| 8 | 7-day pass | 7 days | 14 | 7 |
| 9 | Data 10 GB | 1 MB | 0.001 | 0.0005 |
| 10 | Data 10 GB | 500 MB | 0.5 | 0.25 |
| 11 | Data 10 GB | 5 GB | 5 | 2.5 |
| 12 | Data 10 GB | all 10 GB | 10 | 5 |
| 13 | Data 100 MB | 1 MB | 0.01 | 0.005 |
| 14 | Data 100 MB | 50 MB | 0.5 | 0.25 |
| 15 | Data 100 MB | all 100 MB | 1 | 0.5 |
| 16 | price per data network | internet, 500 MB | 1 | 0.5 |
| 17 | price per data network | voice network, 500 MB | 0.5 | 0.25 |
| 18 | price per data network | office, 500 MB | 0.2 | 0.1 |
| 19 | price per data network | factory, 500 MB | 0.2 | 0.1 |
| 20 | price per data network | another network, 500 MB | 2 | 1 |
| 21 | price per UPF | UPF A, 500 MB | 0.5 | 0.25 |
| 22 | price per UPF | UPF B, 500 MB | 1 | 0.5 |
| 23 | price per UPF | another UPF, 500 MB | 3 | 1.5 |
| 24 | price per slice | broadband 1-000001, 500 MB | 1 | 0.5 |
| 25 | price per slice | premium broadband 1-000002, 500 MB | 1.5 | 0.75 |
| 26 | price per slice | low latency 2, 500 MB | 5 | 2.5 |
| 27 | price per slice | IoT 3, 500 MB | 0.2 | 0.1 |
| 28 | price per slice | vehicles 4, 500 MB | 3 | 1.5 |
| 29 | price per slice | machines 5, 500 MB | 4 | 2 |
| 30 | price per slice | operator's own 128, 500 MB | 2.5 | 1.25 |
| 31 | price per slice | another slice 1-000003, 500 MB | 2 | 1 |
| 32 | two slices, one price | first slice 1-000001, 500 MB | 0.6 | 0.3 |
| 33 | two slices, one price | second slice 1-000002, 500 MB | 0.6 | 0.3 |
| 34 | two slices, one price | outside both, 500 MB | 1.5 | 0.75 |
| 35 | slice and data network | company slice and office, 500 MB | 0.4 | 0.2 |
| 36 | slice and data network | company slice, internet, 500 MB | 1.2 | 0.6 |
| 37 | slice and data network | another slice, office, 500 MB | 1.2 | 0.6 |
| 38 | slice and data network | another slice, internet, 500 MB | 1.2 | 0.6 |
| 39 | calls on a slice | voice slice, 10 minutes | 0.1 | 0.05 |
| 40 | calls on a slice | another slice, 10 minutes | 0.3 | 0.15 |
| 41 | price per access | Wi-Fi, 500 MB | 0.2 | 0.1 |
| 42 | price per access | trusted Wi-Fi, 500 MB | 0.3 | 0.15 |
| 43 | price per access | 4G radio, 500 MB | 0.6 | 0.3 |
| 44 | price per access | RedCap device, 500 MB | 0.4 | 0.2 |
| 45 | price per access | fixed line, 500 MB | 0.1 | 0.05 |
| 46 | price per access | satellite, low orbit, 50 MB | 1 | 0.5 |
| 47 | price per access | satellite, high orbit, 50 MB | 1 | 0.5 |
| 48 | price per access | 5G radio, 500 MB | 1 | 0.5 |
| 49 | roaming | at home, 500 MB | 0.5 | 0.25 |
| 50 | roaming | partner network, 500 MB | 2.5 | 1.25 |
| 51 | roaming | partner network on Wi-Fi, 500 MB | 1.5 | 0.75 |
| 52 | roaming | another network abroad, 50 MB | 1 | 0.5 |
| 53 | roaming | another network abroad on Wi-Fi, 50 MB | 1 | 0.5 |
| 54 | calls | VoNR, 10 seconds | 0.01 | 0.005 |
| 55 | calls | VoNR, 1 minute | 0.06 | 0.03 |
| 56 | calls | VoNR, 10 minutes | 0.6 | 0.3 |
| 57 | calls | VoNR, 1 hour | 3.6 | 1.8 |
| 58 | calls | VoLTE, 10 seconds | 0.005 | 0.0025 |
| 59 | calls | VoLTE, 1 minute | 0.03 | 0.015 |
| 60 | calls | VoLTE, 10 minutes | 0.3 | 0.15 |
| 61 | calls | VoLTE, 1 hour | 1.8 | 0.9 |
| 62 | data, minutes and SMS as one | 1 GB of data | 2 | 1 |
| 63 | data, minutes and SMS as one | 10 minutes | 0.12 | 0.06 |
| 64 | data, minutes and SMS as one | 100 minutes | 1.2 | 0.6 |
| 65 | data, minutes and SMS as one | 50 SMS | 0.1 | 0.05 |
| 66 | SMS 100 | 1 SMS | 0.04 | 0.02 |
| 67 | SMS 100 | 3 SMS | 0.12 | 0.06 |
| 68 | SMS 100 | 10 SMS | 0.4 | 0.2 |
| 69 | SMS 100 | all 100 SMS | 4 | 2 |
| 70 | MMS 100 | 1 phone | 0.06 | 0.03 |
| 71 | MMS 100 | 3 phones | 0.18 | 0.09 |
| 72 | MMS 100 | 20 phones | 1.2 | 0.6 |
| 73 | MMS 100 | all 100 | 6 | 3 |
| 74 | edge services | 1 request | 0.02 | 0.01 |
| 75 | edge services | 10 requests | 0.2 | 0.1 |
| 76 | edge services | all 1,000 requests | 20 | 10 |
| 77 | nearby discovery | 1 match | 0.02 | 0.01 |
| 78 | nearby discovery | 10 matches | 0.2 | 0.1 |
| 79 | nearby discovery | all 100 matches | 2 | 1 |
| 80 | API calls | 1 call | 0.004 | 0.002 |
| 81 | API calls | 100 calls | 0.4 | 0.2 |
| 82 | API calls | all 1,000 calls | 4 | 2 |
| 83 | 4G data | 4G, 1 MB | 0.003 | 0.0015 |
| 84 | 4G data | 4G, 500 MB in two reports | 1.5 | 0.75 |
| 85 | 4G data | 4G, 1 GB in four reports | 3 | 1.5 |
| 86 | 4G data | 4G, company access point, 500 MB | 0.5 | 0.25 |
| 87 | 4G data | the same offering on 5G, 500 MB | 4.5 | 2.25 |
| 88 | all services | 5G data, 500 MB | 0.4 | 0.2 |
| 89 | all services | Wi-Fi data, 500 MB | 0.1 | 0.05 |
| 90 | all services | 4G data, 500 MB | 0.3 | 0.15 |
| 91 | all services | VoNR, 10 minutes | 0.2 | 0.1 |
| 92 | all services | VoLTE, 10 minutes | 0.1 | 0.05 |
| 93 | all services | 2 SMS | 0.06 | 0.03 |
| 94 | all services | 1 MMS | 0.08 | 0.04 |
| 95 | all services | 1 edge request | 0.02 | 0.01 |
| 96 | all services | 1 nearby match | 0.04 | 0.02 |
| 97 | all services | 1 API call | 0.01 | 0.005 |
| 98 | all services | shared: 5G data, 500 MB | 0.4 | 0.2 |
| 99 | all services | shared: Wi-Fi data, 500 MB | 0.1 | 0.05 |
| 100 | all services | shared: 4G data, 500 MB | 0.3 | 0.15 |
| 101 | all services | shared: VoNR, 10 minutes | 0.2 | 0.1 |
| 102 | all services | shared: VoLTE, 10 minutes | 0.1 | 0.05 |
| 103 | all services | shared: 2 SMS | 0.06 | 0.03 |
| 104 | all services | shared: 1 MMS | 0.08 | 0.04 |
| 105 | all services | shared: 1 edge request | 0.02 | 0.01 |
| 106 | all services | shared: 1 nearby match | 0.04 | 0.02 |
| 107 | all services | shared: 1 API call | 0.01 | 0.005 |
| 108 | tracking of goods | 1 request | 0.05 | 0.025 |
| 109 | tracking of goods | 10 requests | 0.5 | 0.25 |
| 110 | tracking of goods | all 100 requests | 5 | 2.5 |
| 111 | drone services | 1 request | 0.1 | 0.05 |
| 112 | drone services | all 100 requests | 10 | 5 |
| 113 | drone services | data of a drone, 500 MB | 2 | 1 |
| 114 | vehicle services | 1 request | 0.08 | 0.04 |
| 115 | vehicle services | all 100 requests | 8 | 4 |
| 116 | vehicle services | data of a vehicle, 500 MB | 1.5 | 0.75 |
| 117 | analytics | 1 request | 0.05 | 0.025 |
| 118 | analytics | 20 requests | 1 | 0.5 |
| 119 | analytics | all 1,000 requests | 50 | 25 |
| 120 | 2G and 3G calls | 2G, 1 minute | 0.08 | 0.04 |
| 121 | 2G and 3G calls | 2G, 10 minutes | 0.8 | 0.4 |
| 122 | 2G and 3G calls | 3G, 1 minute | 0.05 | 0.025 |
| 123 | 2G and 3G calls | 3G, 10 minutes | 0.5 | 0.25 |
| 124 | day pass, one price | 1 MB | 3 | 1.5 |
| 125 | day pass, one price | 10 GB | 3 | 1.5 |
| 126 | company limits | within the limit of the company | 0.5 | 0.25 |
| 127 | company limits | over the limit of the company | 0 | 0 |
| 128 | company limits | within the limit of the department | 0.5 | 0.25 |
| 129 | company limits | over the limit of the department | 0 | 0 |
| 130 | company limits | within the limit of the employee | 0.5 | 0.25 |
| 131 | company limits | over the limit of the employee | 0 | 0 |
| 132 | speed steps | 1 GB | 10 | 5 |
| 133 | speed steps | 2 GB | 20 | 10 |
| 134 | speed steps | 4 GB | 40 | 20 |
| 135 | speed steps | 6 GB | 60 | 30 |

**The test of each release** ([ADR-0968](docs/decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md)): first 100,000 customers, 50,000 consumer and 50,000 enterprise, with 2 million CDRs, and at least 100 product cases for 100 consumers and 100 enterprise customers each. No release is published
without it. Then, if there is time before the next release, 8 million more, 10 million in all. From v0.5.0 every one of the 100,000 customers
belongs to a test case, and each case has the same number of consumers, enterprise customers and CDRs ([ADR-0969](docs/decisions/ADR-0969-from-v0-5-0-the-test-cases-and-the-cdrs-are-spread-equally.md)). The run of v0.4.0 began before this rule, with 80,000 consumer
and 20,000 enterprise customers.

**New products of each release.** Every release adds the products that its new functions make possible:

| Release | New products | What makes them possible |
|---|---|---|
| v0.4.0 | Data with speed steps of 100, 10 and 1 Mbps | [ADR-0855](docs/decisions/ADR-0855-speed-levels-of-100-10-and-1-mbps-for-throttled-bundles.md) |
| v0.4.0 | Each customer pays the prices of the products they bought | [ADR-0850](docs/decisions/ADR-0850-the-chf-rates-each-customer-from-the-products-they-bought.md) |
| v0.4.0 | Own prices abroad, by radio (5G, Wi-Fi) and by UPF | [ADR-0851](docs/decisions/ADR-0851-the-smf-tells-the-chf-the-networks-the-radio-and-the-upf-of.md) |
| v0.4.0 | Combo of data, VoNR, VoLTE, 2G and 3G calls and SMS, for consumers and business | [ADR-0856](docs/decisions/ADR-0856-charged-vonr-volte-2g-3g-and-sms-traffic-for-the-load-runs.md), [ADR-0857](docs/decisions/ADR-0857-the-bundles-and-the-100-000-customers-of-the-load-run.md) |
| v0.4.0 | MMS, Edge services, Nearby discovery, API calls | [ADR-0926](docs/decisions/ADR-0926-the-mmsc-charges-sending-and-fetching-a-multimedia-message.md), [ADR-0927](docs/decisions/ADR-0927-the-ees-registers-edge-application-servers-and-is-charged.md), [ADR-0928](docs/decisions/ADR-0928-a-5g-ddnmf-lets-phones-find-each-other-nearby-and-charges.md), [ADR-0897](docs/decisions/ADR-0897-api-calls-through-the-nef-are-charged-at-the-chf.md) |
| v0.4.0 | Prices for each network slice (S-NSSAI), and bundles that a family or a department shares for every service | [ADR-0303](docs/decisions/archive/ADR-0303-attribute-based-rating-c7-and-the-mechanism-c1-c2-c5-are.md), [ADR-0307](docs/decisions/archive/ADR-0307-shared-family-group-buckets-the-standard-already-had-the.md), [ADR-0968](docs/decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md) |
| v0.5.0, planned | Company hierarchy: company, departments and employees share every service, with a limit at each level | built for v0.5.0 ([ADR-0987](docs/decisions/ADR-0987-a-company-s-shared-balance-has-a-limit-for-each-department.md)); planned in [ADR-0968](docs/decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md) |
| v0.5.0, planned | Analytics for business customers: a price for each request about data network performance, Wi-Fi performance or how users spread | NWDAF analytics, sold through the NEF's API calls; not built as a product yet |

**Which product applies to which customer** ([ADR-0850](docs/decisions/ADR-0850-the-chf-rates-each-customer-from-the-products-they-bought.md)): with
`customer_products.enabled` in `config/chf.json`, the CHF rates each customer only from the products
they bought, then from the operator's standard tariff, and a postpaid customer needs no balance. It
is off by default; off, every customer is rated from the first catalogue price that matches, so
different products must then differ by slice, data network or rating group.

**Throttled bundles** ([ADR-0855](docs/decisions/ADR-0855-speed-levels-of-100-10-and-1-mbps-for-throttled-bundles.md)): the shipped `speed-limit` counter takes a customer to 100, 10 and 1 Mbps
as their monthly spending rises. A customer gets it through a network profile with `policy_counter`; everyone else keeps
their speed. **Roaming-, radio- and UPF-specific prices** ([ADR-0851](docs/decisions/ADR-0851-the-smf-tells-the-chf-the-networks-the-radio-and-the-upf-of.md)): the SMF tells the CHF the networks,
the radio type and the UPF of each session.

**Load traffic for voice and SMS** ([ADR-0856](docs/decisions/ADR-0856-charged-vonr-volte-2g-3g-and-sms-traffic-for-the-load-runs.md)): `tools/service-traffic-gen` charges VoNR, VoLTE,
3G and 2G calls at the CHF and sends SMS from phone to phone, at a fixed rate. The calls exist at the charging
interfaces only: no SIP, radio or voice packets.

**Customers and bundles for load runs** ([ADR-0857](docs/decisions/ADR-0857-the-bundles-and-the-100-000-customers-of-the-load-run.md)): `scripts/e2e-voice/seed_bundles.py`
creates nine consumer and enterprise bundles, Combo included, and onboards customers with them through the order API.

**Every `Partial` row above is committed work, not a permanent state** (ADR-0300, user-directed): a
standard telco has to be able to sell all of them. The attribute-based mechanism that paragraph
planned is built (ADR-0303): any attribute arriving at CHF on N40 or N28 -- `sNssai`, `uPFID`, `dnn`,
`ratType`, `servingNetworkId` -- can both rate and scope a product, so "10 GB on slice 1, 5 GB on
slice 10, or an allowance tied to a UPF" are configurations of one mechanism. What is still open
are the three `Partial` rows: unit pooling across voice and data, roaming settlement, and postpaid
bill delivery. TAP OUT batch construction and TAP IN validation are built (ADR-0306,
`bss/roaming-interconnect`, on top of `libs/tap3-core`, GSMA TD.57 TAP 3.12); real roaming CDR file
ingestion and settlement are not. RAP (TD.32) and NRTRDE (TD.35) remain unstarted and would need
those documents.

AI-assisted quota sizing (ONNX, in-process) adjusts **volume** grants only; service-specific-unit
grants are deliberately excluded (ADR-0248's own disclosed scope).

**Phase 7 requirement (user-directed, ADR-0289):** every product configuration surface above must be
editable **from the GUI** — no product, tariff, quota, throttle or partner change may require editing
a file or a database by hand. Concretely that means TMF620 offerings and prices including their
`prodSpecCharValueUse` characteristics, TMF654 balance buckets and top-ups, the N28 spending-limit
`policy_counter_actions` mapping, NSACF slice admission quotas, and TMF651 interconnect agreements.
All of them are already JSON-shaped data behind real APIs, which is what makes the GUI a rendering
problem rather than a re-architecture.

Full phase plan: [`PROMPT.md`](PROMPT.md).

<h2 align="center">What that means in practice</h2>

**On charging — the whole surface, not a demo slice.**

- **All 25 charging-information types TS 32.291 defines** are detected, scoped and stored — the
  complete set, not a convenient subset.
- **Charge anything that arrives.** 5G N40, 4G Diameter Gy and CAMEL/CAP all rate from the *same*
  catalog against the *same* offerings. A tariff written once prices the 5G session, the legacy
  data session and the CAMEL voice call.
- **613 AVP names** generated from TS 32.299 and agreed by four independent derivations before a
  single one is emitted, so a Gy attribute is scopable **by name**, never only by number — and an
  AVP the dictionary has never heard of is still scopable the moment it arrives.
- **Duplicate-safe by construction.** TS 29.500 clause 5.2.8 idempotency keys are claimed
  atomically *before* a charging request is processed, so a retransmitted Release cannot
  double-charge or orphan a session.
- **5,000,000 CDR rows driven through the real N40 path and rated** (ADR-0455, 2026-10-05): 1,240,000
  sessions plus 10,000 warm-up over 99,999 distinct subscribers (Consumer and Enterprise), four CHFs,
  host Release binaries on a single host, `failed=0` and no error or critical log lines on any CHF,
  at 35.7 sessions/s. The earlier 3.3M-row corpus granted nothing and cost nothing, so it is not a
  charging result. Not measured: the feature table against the raw CDRs beyond row and subscriber
  counts, and anything on more than one host.

**On AI — advisory, auditable, and switchable off.**

- **Inference is in-process C++** via ONNX Runtime. No Python anywhere on the runtime path, ever;
  training is a sidecar that produces an artifact, not a dependency.
- **AI quota sizing ships with a kill switch, default OFF.** Billing is not a place to discover
  what a model does.
- **Every AI-influenced decision is auditable**: the RatingDecision row records the model id and
  version, the input feature vector, the output score, and *which deterministic bound actually
  applied* — so an operator can always answer "why was I charged this?"
- **One feature store, computed once** from CHF's own CDRs, so a model, a revenue query and a bill
  run cannot quietly disagree about the same subscriber's usage.
- **Every model versioned in MLflow** with training-data lineage and a drift path through
  `Nnwdaf_MLModelMonitor`.

<h2 align="center">AI capabilities</h2>

One AI feature runs in the charging path (default OFF). The NWDAF analytics and drift monitoring
below are built and still in progress; the remaining items on this list are not built. Both halves are stated because an "AI-native" claim is easy to make and this table is what
backs it.

| Capability | Status | What backs it |
|---|---|---|
| **Dynamic GSU / predictive quota sizing** (grant size adapts to the subscriber's own usage history) | **Built, default OFF** | real ONNX Runtime **in-process C++ inference** (`chf::AiQuotaSizer`) -- never a Python call at runtime. A Python sidecar (`nfs/chf/training/train_quota_sizing.py`) trains, MLflow tracks the run, and CHF loads only the exported `.onnx` artifact (ADR-0074) |
| **Per-subscriber feature store** | **Built** | `chf::QuotaFeatureStore` in Valkey (Redis protocol) keeps a rolling usage window per `SUPI`+`ratingGroup`, updated when real `usedUnitContainer` figures are reported |
| **Model governance / auditability** | **Built** | every AI-influenced rating decision records an `aiAdvisory`: model id, model version, the exact input feature vector, the model's output, and **which deterministic bound actually applied**. A decision the model did not influence records no advisory, which is a real state rather than a missing record |
| **Deterministic guardrails** | **Built** | the model *suggests*; the rating engine *decides*. The grant is always the price-configured base multiplied by a clamp to **[0.5x, 2.0x]** -- never the raw prediction. Plus a kill switch (`CHF_AI_QUOTA_SIZING_ENABLED`, **default OFF**), a per-inference latency budget, model-version pinning, and a cold-start path that falls back to the plain deterministic grant |
| **NWDAF (AnLF + MTLF)** | **Built** (in progress) | `nfs/nwdaf`, one binary with `role` anlf / mtlf / both (ADR-0359/0369). AnLF: `Nnwdaf_AnalyticsInfo`, `EventsSubscription`, `DataManagement`, data collected via DCCF/MFAF (ADR-0358/0360/0368). MTLF: `Nnwdaf_MLModelProvision`; `Nnwdaf_MLModelTraining` subscription CRUD, unsubscribe-info, model notification and `immReport` plus federated learning (a linear model trained by the Python sidecar): the CLIENT round (interim model, status report, delay notification) and a config-driven SERVER (client discovery, round loop, FedAvg, FL_FINISHED) -- both coded and unit-tested only, never run end-to-end; the server's callback is unauthenticated and its result is not used by the AnLF yet; no 403 causes or `termTrainReq` (ADR-0471); trains through `nfs/nwdaf/training/train_nf_load.py` (MLflow-tracked), stores models through the ADRF, the AnLF retrieves them and infers **in-process with ONNX Runtime** (ADR-0369). NEF's `AnalyticsExposure` / `ReportingNetworkStatus` routes still answer **501** -- not yet wired to it (ADR-0324) Update 2026-12-24: the NWDAF computes the usage of each subscriber from the CHF's charging records itself, the MTLF trains on it and keeps the better of the new and the present model, and the PCF is its first consumer inside the core (ADR-0885; [`docs/operations/usage-analytics.md`](docs/operations/usage-analytics.md)) |
| **The three mandated analytics** (NF load prediction, anomaly detection, slice SLA / service experience) | **All three built** | NF load: statistics over collected NRF observations and **predictions** from the MTLF's model for a future period, with confidence (ADR-0368/0369). Anomaly detection: `ABNORMAL_BEHAVIOUR` from real charging data, two of nine exception ids (ADR-0358). Slice SLA / service experience: `SERVICE_EXPERIENCE` aggregates the SMF's `QOS_MON` per-slice latency into a per-S-NSSAI `svcExprc` (ADR-0379, SMF producer -> NWDAF collect -> aggregate); the MOS is a disclosed lab mapping over synthesized SMF latency, not a calibrated model Update 2026-12-24: large usage is judged with a model of the subscriber's own usage, trained on real charging records; the statistics are the fallback (ADR-0885) |
| **Energy-efficiency analytics, federated learning (VFL)** | **Both built** | VFL: the NWDAF `Nnwdaf_VFLTraining` / `Nnwdaf_VFLInference` subscription surface is built (ADR-0380); the federated-training coordination behind it is Phase D. Energy-efficiency (ADR-0381): the frozen R19 Nnwdaf SBI has **no** energy `NwdafEvent`/DTO (energy is OAM / TS 28.552-sourced per TS 23.501 5.51.2.2.3), so it is built the faithful way -- the **TS 28.554 6.7.2.2 Energy-Efficiency KPI** (data volume / energy) per S-NSSAI, exposed as the OAM-style Prometheus metric `nwdaf_slice_energy_efficiency_bit_per_joule` rather than a fabricated Nnwdaf surface; volume from the SMF QOS_MON `ulDataRate`/`dlDataRate` (real TS 29.508 fields), energy from a disclosed configurable power model standing in for the TS 28.552 `PEE.Energy` feed the lab has no telemetry for |
| **Drift monitoring** (`Nnwdaf_MLModelMonitor`) | **Built** | the AnLF registers the model it uses at the MTLF, the MTLF subscribes for its accuracy, the AnLF judges every prediction against the load then observed (correct within a tolerance, TS 23.288 5C.1) and notifies below threshold; the MTLF re-trains and re-provisions with `modelUpdateInd` (ADR-0370). MTLF-side accuracy from ADRF-stored inference data (6.2E.2) is not built |
| **ARPU / RPU-driven charging models, churn propensity, next-best-offer** | **Not built** | no model, and in several cases no collected training data either |
| **Agentic / MCP layer over NF state** | **Corrected 2026-10-02 (docs-audit): started, not "never started"** | `tools/mcp-server` + `config/mcp-server.json` exist. Read-only MCP tool server built with PII governance from commit one (ADR-0331, fixing two routed-to-nonexistent-endpoint tools in ADR-0332); `agents/customer-agent` built and fully feasible (ADR-0333); `agents/ops-agent` built but deliberately half-deliverable -- its analytics half is blocked on NEF's `FetchAnalyticsInfo` (`nfs/nef/src/main.cpp`), which still hardcodes `501` rather than calling NWDAF, not on NWDAF's own existence (ADR-0335) |

**Honest summary:** the platform has *one* AI capability in the charging path -- dynamic grant sizing -- and
it ships disabled; the NWDAF analytics are built separately and still in progress. The architecture around it is the part that is genuinely reusable: train in
Python, serve ONNX in-process from C++, keep features in Valkey, clamp the model's influence to a
bounded multiplier on a deterministic decision, and log every advisory with the bound that applied.
That shape is what additional models plug into. Calling the system "AI-powered" today would be
overstating a single clamped regressor behind a default-off switch.

<h2 align="center">Security compliance — 3GPP 33-series, Release 19</h2>

Assessed against the specifications fetched from the official 3GPP archive
(`tools/specs/fetch_3gpp_specs.py`; versions in `specs/3gpp/MANIFEST.tsv`). Full findings with
clause citations and code evidence: [`docs/SECURITY_COMPLIANCE.md`](docs/SECURITY_COMPLIANCE.md).
**Stated honestly: this is a partial-compliance picture with hard items still deferred for future implementation, not a certification: Lawful Interception coverage (per-NF POIs and real packet capture) and the mandatory SNOW 3G NAS algorithms are the blocking ones.** (SNOW 3G is built since 2026-12-23, ADR-0864; Lawful Interception coverage remains.) Last cross-checked against `docs/SECURITY_COMPLIANCE.md` and the code on 2026-10-08; the 33.501, 33.210, 33.117 and 33.535 rows were updated on 2026-10-23 from ADR-0476–0478 and ADR-0491–0497.

| TS | Subject | Applies here | Status |
|---|---|---|---|
| 33.501 | 5G security architecture | **Core** | **Partial** — mTLS, signed OAuth2, 5G-AKA, EAP-AKA′, SUCI/SIDF, NAS security, SoR, UPU implemented; **SNOW 3G (mandatory 128-NEA1/NIA1) missing** (and NEA0) until 2026-12-23, now built and chosen per phone from the operator's lists (ADR-0864; the ETSI/GSMA undertaking for the algorithm is for its users to settle), NRF discovery authorization now enforced for `allowedNfTypes`/`allowedPlmns`/`allowedNssais` (ADR-0477; `allowedNfDomains` not evaluated); SEPP built in part (N32-c/N32-f with TLS or PRINS, telescopic FQDN, ADR-0491–0494; no roaming intermediaries); SNI never exercised in the lab (IP-literal base URLs) and the SBA certificate profile (TS 33.310 §6.1.3c) not assessed, per F6/F7 |
| 33.210 | NDS/IP, TLS profile | **Core** | **Partial** — TLS 1.3 by default; an opt-in TLS 1.2 floor (`tls_min_version`, ADR-0478) is unit-tested against a TLS 1.2-only peer but not run in any NF, and the full TLS 1.2 profile is not verified |
| 33.117 | SCAS general catalogue | **Core** | **Partial** — overload, fuzzing, safe JSON parsing ✓; duplicate JSON keys rejected with 400 in the SBI server (§4.3.6.3, ADR-0476; the detector is unit-tested, the server hook compile-checked only); management-plane baseline not yet assessed |
| 33.126 / 33.127 / 33.128 | Lawful Interception | **Core** | **Partial — still a deployment blocker.** Built and tested: the **ADMF** (`nfs/li-admf`, ADR-0462: the LI_HI1 receiver for the LEA per ETSI TS 103 120 with the six LI lifecycle workflows of Annex H.5, warrants in its own PostgreSQL, an append-only audit trail, and the LIPF that provisions the POIs and MDF2 over LI_X1 incl. keepalives and NE reports), the MDF2 mediation & delivery path (`nfs/li-mdf`: LI_X1 provisioning, LI_X2 xIRI intake, LI_HI2 delivery to the LEMF; ADR-0373–0377) and the **AMF IRI-POI** (`nfs/amf` `li_poi`: Registration, Deregistration, LocationUpdate, IdentifierAssociation/Deassociation and StartOfInterception-with-registered-UE xIRIs, each proven through the real AMF process, ADR-0378/0393/0440/0457/0460/0461), the **SMF IRI-POI** (`nfs/smf` `li_poi`: PDU-session establishment, modification, release, start-of-interception and unsuccessful xIRIs, ADR-0463), the **UDM IRI-POI** (`nfs/udm` `li_poi`: serving-system, start-of-interception, cancel-location and UE-authentication-response xIRIs, ADR-0475), the **SMSF IRI-POI** (`nfs/smsf` `li_poi`: SMSMessage and SMSReport for SMS-MO from and SMS-MT to a target, with TruncateTPUserData redaction; MO and MT SMS over NAS run end to end through the real AMF and SMSF, MT over the SBI path Nsmsf_SMService_MtForwardSm with the test as SMS-GMSC, ADR-0486 -- MAP MT-FORWARD-SHORT-MESSAGE is not built), the **NEF IRI-POI** (`nfs/nef` `li_poi`: NEFAFSessionWithQoSProvision for an AF's AsSessionWithQoS create/update/revoke naming a target GPSI, ADR-0487 -- the other NEF LI cases wait on NEF functionality), the **CHF IRI-POI** (`nfs/chf` `li_poi`: ChargingDataEvent for Nchf ChargingDataRequests and Rf ACRs, ADR-0488 -- TS 33.128 j70's ASN.1 makes roamerInOut mandatory while its table makes it optional; by decision the ASN.1 is followed, so a request without roamerInOut, i.e. every home-network one today, is withheld; Rf carries no roamerInOut and is reported), the **NWDAF IRI-POI** (`nfs/nwdaf` `li_poi`: NWDAFEventsSubscription, NWDAFEventsNotification and NWDAFAnalyticsInfoQuery for a single target SUPI, ADR-0489 -- the mandatory consumer NF type comes from the request's User-Agent, which every NF here sends since ADR-0490; a subscription without one, or from a type outside the record's enumeration, is withheld; roaming analytics records need Nnwdaf_RoamingAnalytics, not served) and the **content-of-communication chain** (ADR-0464: the SMF's CC-TF triggers a CC-POI in the UPF over LI_X1, packets leave as LI_X3 PDUs, `nfs/li-mdf3` delivers HI3 CC to the LEMF), proven by `LiCcChain.*` with test-fed packets. **Not real interception yet:** nothing in the UPF datapath calls the CC-POI (the eBPF program is uplink decapsulation only and cannot attach in CI), so `cc_capable` stays false for the UPF in any real deployment. Still missing: the AMF's PathSwitchRequest LocationUpdate end-to-end test and Unsuccessful-procedure event, an SMS-GMSC/IWMSC (the SMSF's MT path is driven only by tests and MO SMS is answered RP-ERROR), the rest of the NEF POI (AF-session-with-QoS notification, NIDD, device triggering, MSISDN-less MO SMS, parameter and 5G LAN provisioning), the CHF POI's Translated records, the UPF datapath hook and a privileged-host packet-capture verification (ADR-0463 stage 4), the LI_MDF packet-header-report approach (TS 33.127 6.2.3.9.1 approach 2), the NRF SIRF and HI1 JSON/signing — so no real user-plane content is intercepted, and an ADMF task that needs CC is refused for any element that is not `cc_capable` rather than downgraded. A licensed operator still cannot deploy without these. |
| 33.528 | SCAS for PCF | Core | Unapproved shell — the document itself says "shall not be implemented"; defers to 33.117 |
| 33.535 | AKMA | In scope (AAnF, Tier 2) | **Partial** — AAnF built in part: anchor and application keys, context removal, GPSI for AFs and the NEF path, roaming check (ADR-0495–0497); the operator's own application signs phones in with it (N62, ADR-0906); no change notifications |
| 33.122 | CAPIF security | In scope (Tier 3) | **Partial** — CAPIF core function (`nfs/capif`, ADR-0794) built in part: API invoker onboarding with an OAuth 2.0 onboarding credential over server-certificate TLS, CCF-issued client certificates (CN = API invoker ID / API provider function ID) and mutual TLS for every other CAPIF API (6.1); offboarding without the event to the AEF (6.8 step 7), AEF authentication and authorization (CAPIF-2e, AEF_Security) not built yet |
| 33.203 | IMS access security | In scope (IMS AS, Tier 3) | Not built yet |
| 33.220 / 33.223 / 33.224 | GBA / GBA Push | In scope (`nfs/gba-bsf`; `nfs/bsf` is the 5G BSF of TS 29.521, not GBA's) | **Partial** — bootstrapping with the SIM, keys for applications, GBA Push up to the push information (N65–N68, ADR-0911); no GBA_Digest, no 2G GBA, no generic push layer (33.224) |
| 33.102 / 33.401 | 3G / EPS security | Out of scope (no EPC; 4G charging *interfaces* only; the keys that a phone takes to or from 4G over N26 are built, ADR-0930) | — |
| 33.106 / 33.107 / 33.108 | 3G/EPS LI | Superseded by 33.126/127/128 per their own Scope | — |
| 33.246 / 33.511 / 33.256 / 33.536 | MBMS, gNB SCAS, UAS, V2X | Out of scope | — |
| 33.258 | *(requested)* | **Not a published 3GPP TS** — the archive has 33.250/256/259 only | — |

<h2 align="center">Capability-completeness closure of deferred items</h2>

Alongside the phase plan, an ongoing effort closes real deferred items found by comparing this project
against free5GC's and open5GS's own actual source (not just their docs) — every change is real,
live-verified, and tracked as its own ADR rather than just unit-tested. NRF, AMF, SMF, AUSF, PCF,
UDM, CHF, and UPF have each closed multiple real procedure/resource items deferred for future implementation this way (N2 handover,
5G ProSe authentication, TS 32.298 CDR encoding, the full PFCP Association lifecycle, and more).

Full section (moved verbatim, links adjusted for the new location): [`docs/CAPABILITY_GAP_ANALYSIS.md`](docs/CAPABILITY_GAP_ANALYSIS.md#capability-completeness-deferred-item-closure-moved-from-readmemd).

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
                   ddnmf (phones find each other nearby with ProSe, charged on N48),
                   uae (tells drone operators where their drones are and which are near),
                   vae (tells V2X services which vehicles are near and where a service is offered),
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
                   (TMF632), roaming-interconnect (TMF651), provisioning.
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
[`.github/workflows/ci.yml`](.github/workflows/ci.yml). Self-hosted CI runs on two machines, MASTERMIND-007 and mastermind-073, which share every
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

Lab: `docker compose -f deploy/docker/docker-compose.yml up --build`. For the whole lab use `make lab-up`, which adds the generated `deploy/docker/docker-compose.lab.yml`: since ADR-0514 the Valkey NFs log in with their own ACL users, and only the overlay's configs carry them (ADR-0571). Installation, a check with a simulated phone, upgrade and rollback, step by step: [`docs/operations/lab-installation.md`](docs/operations/lab-installation.md) (ADR-0874).

<h2 align="center">Documentation</h2>

| Document | What it covers |
|---|---|
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Architecture |
| [`docs/DECISIONS.md`](docs/DECISIONS.md) | Every architectural decision (ADRs), including rejected alternatives |
| [`docs/TRACEABILITY.md`](docs/TRACEABILITY.md) | Procedure → TS clause → code → test |
| [`docs/CHARGING_MAPPING.md`](docs/CHARGING_MAPPING.md) | 3GPP charging fields → TM Forum SID → TMF API |
| [`docs/SECURITY_COMPLIANCE.md`](docs/SECURITY_COMPLIANCE.md) | 3GPP 33-series assessment |
| [`docs/REFERENCE_POINTS.md`](docs/REFERENCE_POINTS.md) | Every reference point from N0 to N100: its ends, protocol, specification and state (generated, checked against the code, ADR-0834) |
| [`docs/R19_COMPLETENESS.md`](docs/R19_COMPLETENESS.md) | Every REL-19 OpenAPI file not used by code yet, with its owning ADR (generated, ADR-0539) |
| [`specs/README.md`](specs/README.md) | Vendored spec inputs, and how to fetch the documents the code cites |
| [`CHANGELOG.md`](CHANGELOG.md) | Releases and notable changes |

<h2 align="center">R19 completeness: V2X, UAS, Ambient IoT and enablers (in pipeline)</h2>

<a id="r19-completeness"></a>
Of the 472 REL-19 OpenAPI files in `specs/5G_APIs-REL-19/`, **287 are not used by any code yet**.
[`docs/R19_COMPLETENESS.md`](docs/R19_COMPLETENESS.md) lists every one with its owning ADR. It is
generated by `scripts/docs/gen_r19_deferred_register.py`, which fails on any REL-19 spec family that has
no owner, so nothing from R19 drops out unnoticed. Everything below is a **placeholder: 🕒 Already in
Pipeline, no code yet.** Each track is built one subsystem at a time, and its procedure list is
approved before any code is written.

| Track | What is missing | Stage-3 YAML | Files | ADR | Status |
|---|---|---|---|---|---|
| V2X / A2X in the core | PCF V2X/A2X policy, AMF V2X/A2X context, NRF capability fields, CHF charging data (UDM/UDR data is in) | TS 29.525, TS 29.518, TS 29.510, TS 32.291 | partial areas | [ADR-0540](docs/decisions/ADR-0540-v2x-and-a2x-in-the-core-nfs-pcf-policy-amf-context-nrf.md) | 🕒 Already in Pipeline (first); in progress: PCF increments 1-2 of 3 (V2X/A2X policy provisioning through the NEF and UDR; V2XP/A2XP delivery to the UE in MANAGE UE POLICY COMMAND over N1), [ADR-0551](docs/decisions/ADR-0551-pcf-v2x-a2x-ue-policy-provisioning-p1-p7.md), [ADR-0555](docs/decisions/archive/ADR-0555-pcf-v2xp-a2xp-ue-policy-delivery-over-n1-adr-0551-increment.md); increment 3 of 3 in progress: UE-requested V2X/A2X policy provisioning (UE POLICY PROVISIONING REQUEST) and re-delivery after a UE policy delivery failure (CON_STATE_CH via UpdateNotify), [ADR-0563](docs/decisions/ADR-0563-pcf-v2x-a2x-ue-requested-policy-provisioning-and-pcf.md); AMF part built for V2X over PC5 (authorization at the gNB, UE policy association, V2X policy to and from the phone), [ADR-0976](docs/decisions/ADR-0976-the-amf-authorizes-v2x-over-pc5-at-the-gnb-and-asks-the-pcf.md); NRF part built (discovery of PCFs by V2X, A2X and ProSe support), [ADR-0977](docs/decisions/ADR-0977-a-pcf-is-found-by-the-v2x-a2x-and-prose-support-that-it.md) |
| UAS (drones) | USS `Naf_Authentication`, the UAE server (C2 operation mode, USS change, DAA, flight path and route, no-transmit zones, real-time UAV status, UAV dynamic info), AMF/UDM UAV fields (the NEF's UUAA and flight assistance are in; the NEF now relays UUAA to the USS over `Naf_Authentication`, ADR-0798; the AMF and the SMF ask for it, ADR-0971; the UAE server has real-time UAV status and UAV dynamic info, ADR-0972, and flight routes, ADR-0975) | TS 29.255, TS 29.257 | 9 | [ADR-0541](docs/decisions/ADR-0541-uas-drones-naf-authentication-ts-29-255-and-the-uae-server.md) | 🕒 Already in Pipeline |
| V2X application enabler (VAE) | 12 VAE services, from application requirement and V2V config to HD map dynamic info and VRU zone management (HD map dynamic info and service continuity are in, ADR-0978) | TS 29.486 | 12 | [ADR-0542](docs/decisions/ADR-0542-v2x-application-enabler-server-vae-ts-29-486.md) | 🕒 Already in Pipeline |
| Ambient IoT | AIOTF (`Naiotf_AIoT`), `Nadm_Sec`, AIoT fields in NRF/NSSF/CHF (the AMF, NEF and UDR AIoT parts are in; the NRF discovers AIOTFs by `aiot-area-ids`, ADR-0797; the ADM with `Nadm_Sec`, ADR-0979, and the AIOTF, [ADR-0981](docs/decisions/ADR-0981-ambient-iot-the-aiotf-takes-inventories-and-sends-commands.md), are in) | TS 29.569, TS 29.369 | 2 + partial areas | [ADR-0543](docs/decisions/ADR-0543-ambient-iot-completion-aiotf-ts-29-569-nadm-sec-ts-29-369.md) | 🕒 Already in Pipeline |
| Edge computing and application enablers | CAPIF, EES/ECS, NSCE, spatial maps, AIMLE, LMS, ADAE, SEAL, SEALDD, VFL | TS 29.222, TS 29.558, TS 24.558, TS 29.435, TS 29.437, TS 29.482, TS 29.549, TS 29.548, TS 29.530, … | 140 | [ADR-0544](docs/decisions/ADR-0544-edge-computing-and-application-enablers-ees-ecs-nsce-sm-san.md) | 🕒 Already in Pipeline (except the CAPIF core, built in part since 2026-12-14: provider and invoker management, publish and discover, [ADR-0794](docs/decisions/ADR-0794-capif-core-function-pr-1-api-provider-management-and-api.md)) |
| IMS, HSS, GBA and messaging | HSS, GBA BSF, SMS router, IWK-MSC, MMTel/data channel, IMS AS, MF, MSGin5G | TS 29.562, TS 29.563, TS 29.309, TS 29.577, TS 29.579, TS 29.392, TS 29.175, TS 29.176, TS 29.538 | 30 | [ADR-0545](docs/decisions/ADR-0545-ims-hss-gba-and-messaging-ts-29-562-29-563-29-309-29-577-29.md) | 🕒 Already in Pipeline (2026-12-14: ⚠️ HSS partial -- `nfs/hss` serves the five TS 29.563 UDM-HSS interworking services, Nhss_UEAU/SDM/UECM/EE/PP, and registers `hssInfo` with the NRF; subscriber data seeded from config into memory, no S6a/Diameter, EE monitoring refused 501 with no MME; TS 29.562 Nhss_ims* (Nhss_imsUECM, Nhss_imsUEAU, Nhss_imsSDM) served since 2026-12-19, [ADR-0819](docs/decisions/ADR-0819-the-hss-serves-the-cscfs-over-nhss-ims-registration-sip.md), [ADR-0796](docs/decisions/ADR-0796-hss-the-udm-hss-interworking-services-ts-29-563-nhss-ueau.md); 2026-12-20: ⚠️ S-CSCF partial -- `nfs/scscf` registers, authenticates with IMS AKA and deregisters users over SIP; no calls yet, [ADR-0824](docs/decisions/ADR-0824-the-s-cscf-registers-and-authenticates-ims-users-against.md); ⚠️ I-CSCF partial -- `nfs/icscf` routes registrations and incoming calls to the S-CSCF, [ADR-0825](docs/decisions/ADR-0825-the-i-cscf-routes-registrations-and-incoming-calls-to-the-s.md); ⚠️ P-CSCF partial -- `nfs/pcscf` registers phones and protects them with IPsec; no calls yet, [ADR-0831](docs/decisions/ADR-0831-the-p-cscf-registers-phones-and-protects-them-with-ipsec.md); first VoNR step in: IMS voice indication and P-CSCF address delivery, off by default ([ADR-0818](docs/decisions/ADR-0818-the-amf-indicates-ims-voice-over-ps-and-the-smf-delivers-p.md)); first VoNR step in: IMS voice indication and P-CSCF address delivery, off by default ([ADR-0818](docs/decisions/ADR-0818-the-amf-indicates-ims-voice-over-ps-and-the-smf-delivers-p.md))))))) |
| ProSe, 5MBS, PIN and remaining 5GC services | 5G DDNMF, ProSe AF, PKMF, PAnF, SLPKMF, SoR AF, MNPF, PIN, MB-SMF, MBSF, MBSTF, EASDF, UCMF, NSSAAF, TSCTSF (rest), EIF | TS 29.555, 29.557, 29.559, 29.553, 29.586, 29.550, 29.578, 29.583, 29.532, 29.580, 29.581, 29.556, 29.673, 29.675, 29.526, 29.565, 29.566 | 28 | [ADR-0546](docs/decisions/ADR-0546-prose-5mbs-pin-and-remaining-5gc-services-ts-29-5xx-29-67x.md) | 🕒 Already in Pipeline |
| OAM and media | Management services (provisioning, NRM, PM, fault, intent, energy, MDA, AI/ML NRM) and 5G media streaming / data collection | TS 28.xxx, TS 26.xxx | 84 | [ADR-0547](docs/decisions/ADR-0547-oam-ts-28-xxx-and-media-ts-26-xxx-rel-19-apis.md) | 🕒 Already in Pipeline |
| Network slice management | Network slice provisioning (NSMF role, NSMS_P in TS 28.531) and network slice subnet provisioning (NSSMF role, NSSMS_P), ServiceProfile / SliceProfile create and delete, slice NRM, generic provisioning MnS; split out of ADR-0547 | TS 28.531, TS 28.541, TS 28.532 | 4 | [ADR-0795](docs/decisions/ADR-0795-network-slice-management-ts-28-531-ts-28-541-ts-28-532-as.md) | ✅ NSSMS_P for the 5G core built (2026-12-27, [ADR-0935](docs/decisions/ADR-0935-slice-subnets-of-the-5g-core-are-ordered-over-a-management.md)): order, change, end, feasibility, lock and notifications; NSMS_P and the customer's order as a TMF640 service built (2026-12-27, [ADR-0936](docs/decisions/ADR-0936-network-slices-are-ordered-as-a-tmf640-service.md)); radio and transport 🕒 Already in Pipeline |

Order of work: V2X/A2X in the PCF, then the AMF, NRF and CHF; then TS 29.255, TS 29.257 and
TS 29.486; then Ambient IoT; then the other tracks. Where stage-3 YAML is missing for an R19 item,
the work follows stage 2 and the item is recorded as deferred for future implementation in the 3GPP specification section below.

<h2 align="center">3GPP specification open points and deferred items</h2>

Places where the specifications leave a choice open or do not say what an implementation must do.
Each entry records what this project does instead and the ADR with the reasoning.

| Open point or deferred item | Specs read | What this project does | ADR |
|---|---|---|---|
| No mapping from a PCF SM Policy Association release cause (TS 29.512 `SmPolicyAssociationReleaseCause`) to the 5GSM cause of the PDU SESSION RELEASE COMMAND the SMF sends (TS 24.501 6.3.3.2) | TS 23.502 4.3.4.2, 4.16.6; TS 29.512 4.2.3.3, 5.6.3.23; TS 24.501 6.3.3.2 | `INSUFFICIENT_RES` -> #26 "insufficient resources"; every other value -> #36 "regular deactivation" | [ADR-0523](docs/decisions/archive/ADR-0523-ue-and-pcf-requested-pdu-session-release-ts-23-502-4-3-4-2.md) |
| The 5G loss-of-connectivity reasons (6-9) in `MonitoringEventReport.lossOfConnectReason` are conditioned on the "Loss_of_connectivity_notification" feature; values 0-5 are EPC-only | TS 29.522 4.4.2; TS 29.122 5.3.4 | The NEF always reports 6-9 (the only values that apply to 5GC), with or without the feature | [ADR-0527](docs/decisions/archive/ADR-0527-nef-monitoring-notifications-as-ts-29-122.md) |
| The Subject DN / SAN contents of an inter-PLMN SEPP certificate (where its PLMN-ID is) are delegated to GSMA FS.34, not a 3GPP specification | TS 33.501 13.1.2; TS 33.310 6.1.3c.5.3.1; TS 23.003 28.2 | PLMN-IDs are read from dNSName SANs under `5gc.mnc<MNC>.mcc<MCC>.3gppnetwork.org`, the TS 23.003 SEPP FQDN form (as TS 33.310's inter-SNPN profile does) | [ADR-0529](docs/decisions/archive/ADR-0529-sepp-per-plmn-trust-anchors-on-n32-ts-33-501-13-1-2-sec-01.md) |
| The SoR protection cause for a CounterSoR about to wrap is spelled `COUNTER_WRAP` in the application-error table and "COUNTER-WRAP" in the procedure text | TS 29.509 j60 5.3.2.2.1, table 6.2.7.3-1 | The AUSF sends `COUNTER_WRAP`, the table's spelling (user decision) | ADR-0534 |
| In the Requested UE policies IE of a UE POLICY PROVISIONING REQUEST, TS 24.577 §5.3.2.2b and TS 24.587 §8.3.2 disagree on how the A2X indicator (A2XI) separates PC5 from Uu policies | TS 24.577 5.3.2.2b; TS 24.587 5.3.2, 8.3.2 | A2XI=1 is read as a request for both: the PCF sends both A2X PC5 and A2X Uu parameters in the MANAGE UE POLICY COMMAND | [ADR-0563](docs/decisions/ADR-0563-pcf-v2x-a2x-ue-requested-policy-provisioning-and-pcf.md) |

<h2 align="center">Contributing / working style</h2>

This project is built in small, reviewable increments — one NF or subsystem at a time, with the
TS 23.502 procedure list for each NF shown and approved before implementation. Every stub,
simplification, or non-conformant shortcut is called out explicitly rather than left for review to
discover. See [`CLAUDE.md`](CLAUDE.md) for the full engineering rules and mandated tech stack.

**Outside contributions** are being prepared, not yet open. The rules are in
[`.github/CONTRIBUTING.md`](.github/CONTRIBUTING.md) (ADR-0467): one area per PR (Core,
Provisioning, Charging/BSS, Products and Catalog, Security/LI, NWDAF/Analytics, Automation/Deploy,
GUI; platform libraries are maintainer-only), the maintainer keeps the final merge and releases, and
contributions will need a signed CLA. `CODEOWNERS`, area and size labels with a one-area-per-PR
check, and the "Protect main" ruleset (no deletion, no force-push, linear history) are in place
(ADR-0509; since 2026-12-03 the label check runs on `pull_request` for same-repository PRs only,
because GitHub now restricts `pull_request_target` on public repositories, ADR-0658), and the repository moved to the `core5gaBssOss` organization (ADR-0510). The CLA text
and bot and `bootstrap.sh` are **not done yet**; fork-PR approval is already required for every
outside contributor. Releases follow SemVer, recorded in [`CHANGELOG.md`](CHANGELOG.md). This README
is append/update only: it grows and is updated as the project moves on, and nothing is ever removed
from it (ADR-0512). CI (ADR-0468, ADR-0469) lints
only the `.cpp` files a push changed (a PR: everything it changes against `main`), skips the build and sanitizer jobs when the whole diff against `main` is docs, and runs
`lint`, then `build`, then the sanitizers.

<h2 align="center">Work with this project</h2>

- **Questions, ideas, deployment experiences:**
  [GitHub Discussions](https://github.com/core5gaBssOss/core5gaBssOss/discussions).
- **Bugs and spec deviations:**
  [open an issue](https://github.com/core5gaBssOss/core5gaBssOss/issues) --
  cite the 3GPP TS clause or YAML file it departs from, if you can.
- **Collaboration, pilots, research or commercial use:** reach the maintainer through
  [GitHub (@prajithparan)](https://github.com/prajithparan), or start a Discussion and say which.
- **Contributing code:** see *Contributing / working style* above.

Personal open-source project; not affiliated with or endorsed by my employer.

<h2 align="center">License</h2>

Apache License 2.0 — see [`LICENSE`](LICENSE).

Third-party material keeps its own terms: the vendored 3GPP OpenAPI, ASN.1 and XSD files are
© 3GPP Organizational Partners, and the ETSI forge schemas are BSD-3-Clause. Implementing 3GPP
specifications may require licences, including patent licences, beyond this project's licence.
See [`NOTICE`](NOTICE). 3GPP and ETSI specification documents are not included; see
[`specs/README.md`](specs/README.md) to fetch them.
