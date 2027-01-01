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
  <a href="tests"><img src="https://img.shields.io/badge/test%20cases-3%2C300%2B-2ea44f.svg" alt="Test cases: 3,300+"></a>
</td>
</tr>
<tr>
<td align="right"><b>Standards</b></td>
<td>
  <a href="docs/R19_COMPLETENESS.md"><img src="https://img.shields.io/badge/REL--19%20API%20files%20in%20use-264%20of%20472-FF6B00.svg" alt="REL-19 API files in use: 264 of 472"></a>
  <a href="docs/REFERENCE_POINTS.md"><img src="https://img.shields.io/badge/reference%20points%20N0--N100-84%20built%20%7C%200%20one%20side%20of%2084-FF6B00.svg" alt="Reference points N0-N100: 84 built, 0 one side, of 84"></a>
  <a href="nfs"><img src="https://img.shields.io/badge/network%20functions-58-FF6B00.svg" alt="Network functions: 58"></a>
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
  <a href="docs/DECISIONS.md"><img src="https://img.shields.io/badge/decisions-950%2B%20ADRs-00599C.svg" alt="Decisions: 950 ADRs or more"></a>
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
  <img src="docs/diagrams/web/hero-diagram-v0.6.0.webp"
       alt="Hero diagram (v0.6.0, in development): 5G-Advanced to 6G, built today for what's next. Six promises around an AI core: own it, trust nothing, spec in core out, sell anything, see it coming, what's next. The stack in v0.6.0: access, 5G core, voice and messaging, charging, BSS, OSS, AI plane, data and observability, with 58 network functions and 84 of 84 reference points. Measured since the first release, in 6 test runs with simulated phones: 1,642,998 customers set up and 93,345,763 CDRs. Every product is tested for consumer and enterprise customers: 250 product cases in the small test of v0.5.0, 53 new products and 55 packages, 0 wrong charges. New in v0.5.0: drones, connected vehicles, Ambient IoT, partner applications, packages and phone identities that are encrypted. New in v0.6.0: edge sites that share their load and hand over applications, answers about data rates, slice load and API use, consent to being located, and a console with themes. Release 19 today, 6G as the horizon. AI-built, sovereign by design, spec-bound, human-governed" width="920">
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/motto-dark.svg">
    <img src="docs/assets/motto.svg" alt="AI-built. Sovereign by design. Spec-bound. Human-governed."
         width="900">
  </picture>
</p>

**A complete 5G core, charging and billing system in open C++, built from the 3GPP Release 19 specifications.**
Phones register, call, text and browse. Every second and every megabyte is priced, billed and checked. You can read it, run it, fork it and own it.

<table align="center">
<tr>
<td align="center"><b>85.3 million</b><br>charging records<br>since the first release</td>
<td align="center"><b>1.64 million</b><br>test customers<br>since the first release</td>
<td align="center"><b>0 of 787,209</b><br>charges wrong in<br>the v0.4.0 test</td>
<td align="center"><b>52</b><br>network functions</td>
<td align="center"><b>84 of 84</b><br>reference points N0–N100<br>with code at both ends</td>
</tr>
</table>

<p align="center"><b><a href="https://github.com/core5gaBssOss/core5gaBssOss/releases/latest">Latest release</a> · <a href="#run-it">Run it</a> · <a href="#find-your-way">Find your way</a> · <a href="docs/readme/scale-test.md">Test results</a> · <a href="https://github.com/core5gaBssOss/core5gaBssOss/discussions">Discuss</a></b></p>

<h2 align="center">Why it stands out</h2>

| What | What that means here |
|---|---|
| **It earns money, not only bits** | 5G, 4G, VoNR, VoLTE, 2G and 3G calls, SMS, MMS, Wi-Fi and API calls are priced from one catalogue. A new product is data, not code. [107 product cases](docs/readme/products.md) are charged and checked in the release test. |
| **No data beyond the granted amount** | The user plane stops at the last granted octet. In the v0.4.0 test 121 GB were the same number in the user plane, the charging function and the records. |
| **It sees a burst and slows it down** | The analytics read the charging records and judge each customer's use. In a test one phone went from 194 to 4.7 Mbit/s, 63 seconds after its burst began, and back afterwards. [How the AI is kept in check](docs/readme/ai.md) |
| **Spec in, core out** | The interfaces are generated from the official 3GPP OpenAPI files. More than 830 recorded decisions say what was chosen, what was rejected and why. |
| **Works with others** | Open5GS' UPF, free5GC's Wi-Fi gateway and phone, Asterisk and libosmocore phones were tried with it. [Each run](docs/readme/new-in-v0.4.0.md) |
| **Fast on a laptop** | 100 phones register in 0.25 s, against 0.50 to 0.70 s for free5GC v4.3.0 on the same machine; one phone gets 2.1 Gbit/s against 1.8. free5GC needs less memory, and a third less processor time per gigabyte. [All figures](docs/BENCHMARK_RESULTS.md) |

<h2 align="center">Architecture</h2>

<p align="center">
  <a href="docs/diagrams/view/readme-architecture-v0.6.0.md">
    <img src="docs/diagrams/web/readme-architecture-v0.6.0.webp"
         alt="Architecture overview showing 5G-Advanced access and core, SBI security, roaming, charging, BSS, OSS, NWDAF, shared runtime and the Release 19 roadmap"
         width="100%">
  </a>
</p>

<p align="center"><a href="docs/readme/architecture.md">All diagrams and every reference point</a> · <a href="docs/diagrams/crystal/readme-architecture-v0.6.0.svg">this map as SVG</a> · <a href="docs/diagrams/view/the-road-to-6g-v0.6.0.md">The Road to 6G, for a phone</a> · <a href="docs/diagrams/the-road-to-6g-32k-v0.6.0.png">The Road to 6G: the 32K poster</a> (38 MB, for a computer)</p>

<h2 align="center">Run it</h2>

A Linux machine with Docker is enough. The first build takes 2 to 4 hours.

```sh
make lab-build-fast LAB_BUILD_JOBS=8   # once
make lab-up                            # the core, charging, BSS and databases
make lab-registered                    # must end with: 0 service(s) not registered
simulators/ransim/fetch-and-build.sh && make lab-phone   # a simulated phone registers and has traffic
```

[Installation guide, upgrade and rollback](docs/operations/lab-installation.md) · [Manual of the operator console](docs/console-manual/README.md) · [Build from source](docs/readme/building.md)

<h2 align="center">Where it stands</h2>

This is a reference implementation that aims at production grade. **Do not run it in production yet.**

- [What still blocks it](docs/COMPLIANCE_P1_P15.md), lawful interception among it. Phones and gNBs in the tests are simulated: no real radio yet.
- 2G and 3G calls work with this project's own test client, not yet with a real exchange; the correction comes with v0.5.0.
- When the disk was slow, 62 of about 590,000 calls and SMS got their charging answer too late. No finished charge was wrong.
- 210 of the 472 Release 19 API files are in use. Next, in v0.5.0: drones, vehicles, Ambient IoT, day passes and company limits.

<h2 align="center">Find your way</h2>

| You want to know | Read |
|---|---|
| What the project is, and why | [About this project](docs/readme/about.md) |
| What is new in v0.4.0, and what works with whom | [New for v0.4.0](docs/readme/new-in-v0.4.0.md) · [Changelog](CHANGELOG.md) |
| <a id="e2e-scale-test"></a>How it was tested, with all results | [End-to-end scale test](docs/readme/scale-test.md) · [Test plan and totals](docs/RELEASE_TEST_PLAN.md) |
| Which products can be sold, with their test prices | [Commercial products](docs/readme/products.md) · [3GPP charging to TM Forum](docs/CHARGING_MAPPING.md) |
| Which parts of Release 19 are built | [R19 at a glance](docs/readme/r19-areas.md) · [Status by area](docs/readme/status.md) |
| <a id="r19-completeness"></a>What is still to come | [R19 completeness](docs/readme/r19-completeness.md) · [Open points in the specifications](docs/readme/open-points.md) |
| How it is built inside | [Architecture and diagrams](docs/readme/architecture.md) · [Reference points N0 to N100](docs/REFERENCE_POINTS.md) · [Repository layout](docs/readme/building.md) |
| What the AI does, and what it may not do | [AI capabilities](docs/readme/ai.md) |
| How secure it is | [Security against the 33-series](docs/readme/security.md) |
| Why something is the way it is | [Decisions](docs/DECISIONS.md) · [From procedure to code to test](docs/TRACEABILITY.md) |
| Which open-source products it uses, with licences | [Open-source products](docs/readme/open-source.md) |
| How to take part | [Contributing and contact](docs/readme/contributing.md) |

<h2 align="center">License</h2>

Apache License 2.0 — see [`LICENSE`](LICENSE).

Third-party material keeps its own terms: the vendored 3GPP OpenAPI, ASN.1 and XSD files are
© 3GPP Organizational Partners, and the ETSI forge schemas are BSD-3-Clause. Implementing 3GPP
specifications may require licences, including patent licences, beyond this project's licence.
See [`NOTICE`](NOTICE). 3GPP and ETSI specification documents are not included; see
[`specs/README.md`](specs/README.md) to fetch them.
