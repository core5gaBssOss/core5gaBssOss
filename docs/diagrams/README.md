# Diagrams

One directory for every diagram the project has or owes. The architecture diagram's source is
`architecture.json` (tiles, services, reference points), rendered to SVG by
`../../tools/diagrams/render_architecture.py` in the visual language of the project's own
R19 poster (icon tiles per NF grouped by area, reference points labelled with their TS) -- ADR-0361.
Pending diagrams may use the same renderer or Mermaid, whichever fits. Conventions (solid = built
and tested, dashed = in scope and not built) are in `../ARCHITECTURE.md`.

## File names

The name of every picture ends with the release it shows: `5gc-interface-map-v0.6.0.svg`. The current edition is
in this folder, `crystal/`, `web/` and `../assets/` (hero). When a release changes a picture, the edition before moves to
`releases/<its release>/` under its own name, so that a picture can be followed back through the releases
([list](releases/README.md)). `architecture.json` keeps its name; its `release` field gives the name of the two
maps drawn from it. `tools/diagrams/check_readme_sync.py` checks the names in CI
([ADR-0966](../decisions/ADR-0966-the-name-of-each-diagram-ends-with-the-release-it-shows.md)).

From v0.6.0 on, every picture also shows its version in the centre of the bottom, in a strip below the
drawing. `render_architecture.py` adds it to the two maps, `tools/diagrams/stamp_version.py` to all
others; the PNG and WebP files are drawn from the SVG with the strip, and CI checks that none is without it
([ADR-1081](../decisions/ADR-1081-every-picture-shows-its-version-in-the-centre-of-the-bottom.md)).

## Present

| File | What it shows | Published in | Owner of truth |
|---|---|---|---|
| `architecture.json` → `architecture-v0.6.0.svg`, `architecture-dark-v0.6.0.svg` | System architecture: access harness, 5GC control plane with wired reference points, SBI framework, charging, datastores, BSS, AI plane, observability, built/planned distinguished | `README.md` (complete map in expandable section, light + dark) | the JSON; `tools/diagrams/check_readme_sync.py` fails if the SVGs are stale, README does not embed them, or a solid tile's `source` does not exist |

## Crystal architecture series

Each SVG links to the repository snapshot it describes. The PNG versions provide standalone previews.

All eight, the hero, and the two reference-point pictures (`r19-*`) are drawn from the v0.6.0 state in development (`b4b243b1`, 2027-01-01), as their footers or headings say. The
editions before are in `releases/`. The
README shows web-sized WebP previews from `web/` (1,600 px wide, about 1.2 MB for the four
together instead of about 7 MB of PNGs) and links each to its full-resolution PNG and SVG.
Regenerate a preview whenever its source image changes (Pillow, `quality=85`, 1,600 px wide).

| Diagram | Coverage | PNG |
|---|---|---|
| [README overview](crystal/readme-architecture-v0.6.0.svg) | Network lifecycle, SBI security, roaming, operator stack and the Release 19 roadmap | [PNG](crystal/readme-architecture-v0.6.0.png) |
| [5G Core interface map](crystal/5gc-interface-map-v0.6.0.svg) | Individual network functions, wired reference points and protocols | [PNG](crystal/5gc-interface-map-v0.6.0.png) |
| [NWDAF and AI flow](crystal/nwdaf-ai-flow-v0.6.0.svg) | Event delivery, analytics, training, inference and CHF quota advice | [PNG](crystal/nwdaf-ai-flow-v0.6.0.png) |
| [Deployment topology](crystal/deployment-topology-v0.6.0.svg) | Compose lab, shared infrastructure and Helm dependencies | [PNG](crystal/deployment-topology-v0.6.0.png) |
| [Charging, BSS and OSS](crystal/charging-bss-oss-flow-v0.6.0.svg) | Activation, charging, CDR storage and billing | [PNG](crystal/charging-bss-oss-flow-v0.6.0.png) |
| [Release 19 coverage atlas](crystal/coverage-atlas-v0.6.0.svg) | Complete tile inventory and connection register from the checked map | [PNG](crystal/coverage-atlas-v0.6.0.png) |
| [SBI trust and authorization](crystal/sbi-trust-flow-v0.6.0.svg) | NF mutual TLS, NRF tokens, partner networks over the SEPPs, and the other trust boundaries | [PNG](crystal/sbi-trust-flow-v0.6.0.png) |
| [5G-AKA and UE registration](crystal/5g-aka-registration-v0.6.0.svg) | The first registration, in the order the AMF does it, with the UDM, NSACF and PCF | [PNG](crystal/5g-aka-registration-v0.6.0.png) |
| [Security of the network](crystal/security-map-v0.6.0.svg) | What protects each part, what is built in part and what is missing (v0.6.0, in development) | [PNG](crystal/security-map-v0.6.0.png) |

The Deployment, SBI trust, registration, and NWDAF views cover D1, D5, D7, and D10 below.
The NWDAF, charging, and coverage views together document the D9 pipeline.

## The Road to 6G poster and the logo

| File | What it is |
|---|---|
| [`the-road-to-6g-32k-v0.6.0.png`](the-road-to-6g-32k-v0.6.0.png) | The Road to 6G, Release 19 architecture and protocol map, v0.6.0 edition of 2027-01-01: 170 nodes and peers, 220 mapped connections, 13 domains, 32,768 × 38,860 px |
| [`the-road-to-6g-32k-v0.6.0.svg`](the-road-to-6g-32k-v0.6.0.svg) | The same poster as SVG, with the protocol and reference-point register as text; selecting a connection highlights its route (CSS `:target`, no script) |
| [`the-road-to-6g-preview-v0.6.0.png`](the-road-to-6g-preview-v0.6.0.png) | 1,600 px preview; the README shows its WebP copy in `web/` |
| [`releases/`](releases/README.md) | Earlier editions of the poster and of the architecture map, by release, and what changed |

The poster is a standards map (TS 23.501/23.502 reference points and their protocols), not a
status board: its only status mark is the amber "pipeline NF" tab in its legend. The approved
seamless 5G-to-6G logo was applied on 2026-12-19 to the README hero
(now `releases/v0.3.2/hero-diagram-v0.3.2.png`), the eight crystal diagrams above and this poster (#248),
each on its live version, so the content of each diagram is unchanged by the logo.

### Artwork backlog: wording the pictures still owe

The crystal diagrams and the hero are drawn outside the repository (no generator here) and describe the
snapshot in their footer. The wording owed since 2026-12-19 is in the v0.4.0 editions, but for:

| Diagram | Owed wording | Source on `main` |
|---|---|---|
| Hero | The result of the v0.4.0 run with 30 million charging records, once it has ended; it shows the rate test of 2026-12-29. | `docs/BENCHMARK_RESULTS.md` |
| Coverage atlas, poster | The NEF relays UAS authentication and authorization (UUAA) to a configured USS over `Naf_Authentication`; integration tests use a USS test double. Partial UAS support, not pipeline-only. | `CHANGELOG.md` (TS 23.256, TS 29.255) |
| Charging, BSS and OSS | Cumulative usage reporting and release-figure settlement are the defaults; interval reporting and sum-of-intervals settlement are paired opt-in modes (ADR-0803, ADR-0804). | `CHANGELOG.md` |
| Deployment topology | The NSSF Helm chart has a configurable replica count (default 1); two replicas were exercised in a kind cluster (ADR-0763). | `CHANGELOG.md` |

## Diagram backlog and coverage history

Each becomes a file here when it is drawn from what exists, never before. A diagram of something
that is not built is a roadmap slide, and would be labelled as one.

| # | Diagram | What it must be drawn from | Blocked on |
|---|---|---|---|
| D1 | **Deployment diagram** | `deploy/docker/docker-compose.yml` (32 services, 6 Postgres, Doris, Kafka, Valkey) and `deploy/helm/` (7 of 18 NFs) -- update 2026-11-30: `deploy/helm/` now has 35 charts, re-count compose before drawing | nothing -- can be drawn now |
| D2 | **ERD -- charging & BSS** | `nfs/chf/schema.doris.sql`, `schema.postgres.sql`, `schema.features.doris.sql`, `bss/*/schema.sql` | nothing -- can be drawn now |
| D3 | **ERD -- subscriber & policy** | UDR, subscriber-management, PCF policy data | nothing |
| D4 | **Object diagram -- a charging session** | one real N40 Create/Update/Release with its Valkey refs, RatingDecision rows, CDR rows and Kafka events, taken from a live run | nothing |
| D5 | **Security -- SBI trust model** | TS 33.501 clause 13 as implemented: mTLS, NRF as OAuth2 AS, ES256 tokens, where SEPP/N32 would sit (dashed), and the four open non-conformances from ADR-0354 | nothing |
| D6 | **Security -- Lawful Interception architecture** | TS 33.127 clause 5/6/7.22: ADMF/LIPF, POIs per NF, CHF IRI-POI, NRF SIRF, MDF2/3, LI_X1/X2/X3/HI | **Updated 2026-10-02 (docs-audit): LI is partially built now**, not pre-build -- `nfs/li-mdf` (MDF2), real X1/X2/X3/HI2 transport, AMF's partial IRI-POI exist (`docs/SECURITY_COMPLIANCE.md` F1). Solid for what's built (X1/X2/X3/HI2/MDF2/AMF POI), dashed for what isn't (CHF/SMF/UDM/NRF/NEF POIs, SIRF) -- same "solidify per function as each lands" treatment D10 already uses for NWDAF |
| D7 | **Sequence -- 5G-AKA + NAS SMC + registration** | `test_amf_ngap_handover.cpp`'s real flow | nothing |
| D8 | **Sequence -- N28/Sy spending-limit change reaching SMF** | ADR-0328 | nothing |
| D9 | **Data-plane -- event bus and AI pipeline** | ADR-0350/0355: CHF -> Kafka -> Doris -> feature store -> training -> ONNX -> CHF | **Updated 2026-10-02 (docs-audit): NWDAF has landed** (`nfs/nwdaf`, `nfs/dccf`, `nfs/adrf`, `nfs/mfaf` all exist) -- this diagram can likely be drawn solid now, not deferred; not independently re-verified end-to-end in this pass |
| D10 | **NWDAF ecosystem -- AnLF, MTLF, DCCF, ADRF, MFAF** and their stores (Valkey, Doris, Postgres+MLflow, Kafka) | ADR-0359's architecture; TS 23.288 5.1/5A/5B/5C; the 17 Nnwdaf/Ndccf/Nadrf/Nmfaf YAML files | **Updated 2026-10-02 (docs-audit)**: all four NFs now exist in the repo (ADR-0365..0370 per project memory) -- this is likely ready to solidify rather than still a dashed-only design, not independently re-verified in this pass |

Adding a diagram type not listed here is expected -- this table is the queue, not the ceiling.
