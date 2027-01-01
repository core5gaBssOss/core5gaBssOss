[← README](../../README.md)

<h2 align="center">Architecture</h2>

<p align="center">
  <a href="../diagrams/view/readme-architecture-v0.6.0.md">
    <img src="../diagrams/web/readme-architecture-v0.6.0.webp"
         alt="Architecture overview showing 5G-Advanced access and core, SBI security, roaming, charging, BSS, OSS, NWDAF, shared runtime and the Release 19 roadmap"
         width="100%">
  </a>
</p>

<p align="center"><sub>Full resolution: <a href="../diagrams/crystal/readme-architecture-v0.6.0.png">PNG</a> · <a href="../diagrams/crystal/readme-architecture-v0.6.0.svg">SVG</a></sub></p>

The overview follows a subscriber from network access through service activation, charging and analytics.
It also shows SBI security and roaming boundaries, with a Release 19 roadmap that identifies implemented slices, partial capabilities and pipeline items.
Each diagram links to the repository snapshot it describes.
The overview and the core, NWDAF, deployment and charging diagrams show the v0.6.0 state (1 January 2027, in development), with the Wi-Fi gateways, local breakout and voice; so do all other diagrams on this page.
On a phone, tap a picture or a link named "phone": GitHub does not show the large SVG files and the 32K poster there.

The name of each diagram file ends with the release it shows, such as `-v0.6.0`, and every picture shows it in the centre of the bottom. [Earlier editions](../diagrams/releases/README.md) are kept by release, to compare.

<p align="center">
  <a href="../diagrams/view/the-road-to-6g-v0.6.0.md">
    <img src="../diagrams/web/the-road-to-6g-preview-v0.6.0.webp"
         alt="The Road to 6G — Release 19 Architecture &amp; Protocol Map, with 220 mapped connections and a register of 98 numbered reference points"
         width="100%">
  </a>
</p>

[Open the poster on a phone](../diagrams/view/the-road-to-6g-v0.6.0.md)
· [Download the full-resolution 32K poster (32,768 × 38,860 PNG)](../diagrams/the-road-to-6g-32k-v0.6.0.png)
· [SVG edition with the clickable protocol and reference-point register](../diagrams/the-road-to-6g-32k-v0.6.0.svg)
(select a connection to highlight its route; 170 nodes and peers, 220 mapped connections, 13 domains)
· the earlier edition, shown while v0.3.3 was the latest release, stays [in its own folder](../diagrams/releases/v0.3.3/) to compare

| Diagram | What it shows | Download |
|---|---|---|
| 5G Core interface map | Individual network functions, wired reference points and protocols | [SVG](../diagrams/crystal/5gc-interface-map-v0.6.0.svg) · [PNG](../diagrams/crystal/5gc-interface-map-v0.6.0.png) · [phone](../diagrams/view/5gc-interface-map-v0.6.0.md) |
| NWDAF and AI flow | Event delivery, analytics, training, inference and CHF quota advice | [SVG](../diagrams/crystal/nwdaf-ai-flow-v0.6.0.svg) · [PNG](../diagrams/crystal/nwdaf-ai-flow-v0.6.0.png) · [phone](../diagrams/view/nwdaf-ai-flow-v0.6.0.md) |
| Deployment topology | Compose lab, shared infrastructure and Helm dependencies | [SVG](../diagrams/crystal/deployment-topology-v0.6.0.svg) · [PNG](../diagrams/crystal/deployment-topology-v0.6.0.png) · [phone](../diagrams/view/deployment-topology-v0.6.0.md) |
| Charging, BSS and OSS | Activation, charging, CDR storage and billing | [SVG](../diagrams/crystal/charging-bss-oss-flow-v0.6.0.svg) · [PNG](../diagrams/crystal/charging-bss-oss-flow-v0.6.0.png) · [phone](../diagrams/view/charging-bss-oss-flow-v0.6.0.md) |

### Release 19 reference points from N0 through N100

[![Release 19 network functions and their 84 numbered connections, with protocols and 3GPP specifications](../diagrams/r19-nf-connections-4k-v0.6.0.png)](../diagrams/view/r19-nf-connections-v0.6.0.md)

| 4K view | PNG | Zoomable SVG |
|---|---|---|
| All 104 project tiles alongside the N0–N100 reference points | [Architecture](../diagrams/architecture-protocols-4k-v0.6.0.png) | [Architecture](../diagrams/architecture-protocols-4k-v0.6.0.svg) · [phone](../diagrams/view/architecture-protocols-v0.6.0.md) |
| Connections grouped by network function | [NF connections](../diagrams/r19-nf-connections-4k-v0.6.0.png) | [NF connections](../diagrams/r19-nf-connections-4k-v0.6.0.svg) · [phone](../diagrams/view/r19-nf-connections-v0.6.0.md) |
| Endpoints, protocols and specifications in number order | [N0–N100](../diagrams/r19-n0-n100-4k-v0.6.0.png) | [N0–N100](../diagrams/r19-n0-n100-4k-v0.6.0.svg) · [phone](../diagrams/view/r19-n0-n100-v0.6.0.md) |

The diagrams show 84 reference points across 82 numbers plus N16a and N88a. Each double-ended arrow joins two peers and identifies a protocol or representative service. A single reference point can support several procedures. The solid and dashed architecture tiles track project implementation separately.

The numbering follows 3GPP TS 23.501 §§4.2.7, 4.3 and 4.4.2.2. TS 32.240 assigns N44–N49 and N100 for charging. TS 33.535 covers AKMA, TS 33.220 and 33.223 cover GBA, and TS 23.228 defines the IMS links including N72, N91 and N92. The map marks N90 and N93–N95 as reserved under the policy allocation in TS 23.501. The cited register has no entries for N0, N25, N39, N53–N54, N64, N69, N73–N79 or N98.

On **N40**, SMF reports usage and requests quota from CHF through `Nchf_ConvergedCharging` (TS 32.291). On **N28**, PCF subscribes to spending-limit changes through `Nchf_SpendingLimitControl` (TS 29.594). A CHF notification can trigger a policy update from PCF to SMF on **N7** (TS 29.512). The project records the charging lifecycle and policy callback in ADR-0050 and ADR-0286. Since 2026-12-20 the CHF can keep policy counters per subscriber that follow their spending and notify the PCF by themselves ([ADR-0833](../decisions/ADR-0833-policy-counters-follow-the-subscriber-s-spending.md)).

The map counts 49 built tiles and 44 pipeline tiles, as drawn on 7 December; by 20 December its checked source, [`docs/diagrams/architecture.json`](../diagrams/architecture.json), counted 51 built and 42 pipeline, because the CAPIF core moved to built in part ([ADR-0794](../decisions/ADR-0794-capif-core-function-pr-1-api-provider-management-and-api.md)) and the HSS has its UDM interworking services ([ADR-0796](../decisions/ADR-0796-hss-the-udm-hss-interworking-services-ts-29-563-nhss-ueau.md)). Drawn again for v0.4.0 on 28 December, it counts 70 built and 34 pipeline tiles, as the coverage atlas does since 29 December; the earlier edition stays [in its own folder](../diagrams/releases/README.md) to compare. Individual functions have narrower coverage. SEPP supports TLS and PRINS on N32 with roaming intermediaries still in the pipeline. TSCTSF supports AF-requested QoS, with time synchronization in the pipeline. See [component status](../COMPONENT_STATUS.md) for the capability-level record.

Additional architecture views.

- [Release 19 coverage atlas](../diagrams/crystal/coverage-atlas-v0.6.0.svg) · [PNG](../diagrams/crystal/coverage-atlas-v0.6.0.png) · [phone](../diagrams/view/coverage-atlas-v0.6.0.md)

<p align="center">
  <a href="../diagrams/view/coverage-atlas-v0.6.0.md">
    <img src="../diagrams/web/coverage-atlas-v0.6.0.webp"
         alt="Release 19 coverage atlas: the tile and connection inventory of the architecture map — core platform, Release 19 extensions (solid tile = in the repository, dashed = pipeline) and the connection register"
         width="100%">
  </a>
</p>

- [SBI trust and authorization](../diagrams/crystal/sbi-trust-flow-v0.6.0.svg) · [PNG](../diagrams/crystal/sbi-trust-flow-v0.6.0.png) · [phone](../diagrams/view/sbi-trust-flow-v0.6.0.md)
- [Security of the network](../diagrams/crystal/security-map-v0.6.0.svg) · [PNG](../diagrams/crystal/security-map-v0.6.0.png) · [phone](../diagrams/view/security-map-v0.6.0.md)
- [5G-AKA and UE registration](../diagrams/crystal/5g-aka-registration-v0.6.0.svg) · [PNG](../diagrams/crystal/5g-aka-registration-v0.6.0.png) · [phone](../diagrams/view/5g-aka-registration-v0.6.0.md)

<details>
<summary>Complete architecture map (CI-checked, light and dark)</summary>

The detailed map preserves the full function and roadmap inventory, wired reference points, and their sources. It shows the v0.6.0 state (1 January 2027, in development); the editions of v0.5.0, v0.4.0 and v0.3.3 are [kept to compare](../diagrams/releases/README.md).

<p align="center">
  <a href="../diagrams/view/architecture-v0.6.0.md">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="../diagrams/architecture-dark-v0.6.0.svg">
      <img src="../diagrams/architecture-v0.6.0.svg"
           alt="Architecture: 5GC control plane, SBI framework, charging, datastores, BSS, AI plane and observability, with the reference points wired in code"
           width="100%">
    </picture>
  </a>
</p>

</details>
