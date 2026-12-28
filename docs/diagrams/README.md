# Diagrams

One directory for every diagram the project has or owes. The architecture diagram's source is
`architecture.json` (tiles, services, reference points), rendered to SVG by
`../../tools/diagrams/render_architecture.py` in the visual language of the project's own
R19 poster (icon tiles per NF grouped by area, reference points labelled with their TS) -- ADR-0361.
Pending diagrams may use the same renderer or Mermaid, whichever fits. Conventions (solid = built
and tested, dashed = in scope and not built) are in `../ARCHITECTURE.md`.

## Present

| File | What it shows | Published in | Owner of truth |
|---|---|---|---|
| `architecture.json` → `architecture.svg`, `architecture-dark.svg` | System architecture: access harness, 5GC control plane with wired reference points, SBI framework, charging, datastores, BSS, AI plane, observability, built/planned distinguished | `README.md` (complete map in expandable section, light + dark) | the JSON; `tools/diagrams/check_readme_sync.py` fails if the SVGs are stale, README does not embed them, or a solid tile's `source` does not exist |

## Crystal architecture series

Each SVG links to the repository snapshot it describes. The PNG versions provide standalone previews.

Since 2026-12-19 (user request) the README overview and the coverage atlas are the dark editions
from `core5gaBssOss-seamless-diagram-suite-cleaned.zip`, drawn from snapshot `a67eb31e`
(2026-12-07): they still show CAPIF and UAS as pipeline and 49/44 tiles, as their footers say. Since 2026-12-25 the README overview and the core, NWDAF, deployment and charging
diagrams are drawn again from the v0.4.0 state (`da093e84`), as their footers say; the coverage atlas,
the SBI trust and the registration diagram are unchanged. The
README shows web-sized WebP previews from `web/` (1,600 px wide, about 1 MB for the four
together instead of about 7 MB of PNGs) and links each to its full-resolution PNG and SVG.
Regenerate a preview whenever its source image changes (Pillow, `quality=85`, 1,600 px wide).

| Diagram | Coverage | PNG |
|---|---|---|
| [README overview](crystal/readme-architecture.svg) | Network lifecycle, SBI security, roaming, operator stack and the Release 19 roadmap | [PNG](crystal/readme-architecture.png) |
| [5G Core interface map](crystal/5gc-interface-map.svg) | Individual network functions, wired reference points and protocols | [PNG](crystal/5gc-interface-map.png) |
| [NWDAF and AI flow](crystal/nwdaf-ai-flow.svg) | Event delivery, analytics, training, inference and CHF quota advice | [PNG](crystal/nwdaf-ai-flow.png) |
| [Deployment topology](crystal/deployment-topology.svg) | Compose lab, shared infrastructure and Helm dependencies | [PNG](crystal/deployment-topology.png) |
| [Charging, BSS and OSS](crystal/charging-bss-oss-flow.svg) | Activation, charging, CDR storage and billing | [PNG](crystal/charging-bss-oss-flow.png) |
| [Release 19 coverage atlas](crystal/coverage-atlas.svg) | Complete tile inventory and connection register from the checked map | [PNG](crystal/coverage-atlas.png) |
| [SBI trust and authorization](crystal/sbi-trust-flow.svg) | NF mutual TLS, NRF tokens, SEPP and operator access | [PNG](crystal/sbi-trust-flow.png) |
| [5G-AKA and UE registration](crystal/5g-aka-registration.svg) | Selected initial registration exchange from the NGAP tests | [PNG](crystal/5g-aka-registration.png) |

The Deployment, SBI trust, registration, and NWDAF views cover D1, D5, D7, and D10 below.
The NWDAF, charging, and coverage views together document the D9 pipeline.

## The Road to 6G poster and the logo

| File | What it is |
|---|---|
| [`the-road-to-6g-32k.png`](the-road-to-6g-32k.png) | The Road to 6G, Release 19 architecture and protocol map, v0.4.0 edition of 2026-12-28: 170 nodes and peers, 220 mapped connections, 13 domains, 32,768 × 37,680 px |
| [`the-road-to-6g-32k.svg`](the-road-to-6g-32k.svg) | The same poster as SVG, with the protocol and reference-point register as text; selecting a connection highlights its route (CSS `:target`, no script) |
| [`the-road-to-6g-preview.png`](the-road-to-6g-preview.png) | 1,600 px preview; the README shows its WebP copy in `web/` |
| [`releases/`](releases/README.md) | Earlier editions of the poster and of the architecture map, by release, and what changed |

The poster is a standards map (TS 23.501/23.502 reference points and their protocols), not a
status board: its only status mark is the amber "pipeline NF" tab in its legend. The approved
seamless 5G-to-6G logo was applied on 2026-12-19 to the README hero
(`../assets/hero-diagram-v0.3.2.png`), the eight crystal diagrams above and this poster (#248),
each on its live version, so the content of each diagram is unchanged by the logo.

### Artwork backlog: wording the crystal diagrams and the hero still owe

The crystal diagrams are drawn outside the repository (no generator here) and describe the
snapshot in their footer. These corrections were reviewed against `main` at 7d73eec7 on
2026-12-19 and are true there; each needs the artwork redrawn, so they are recorded here until it is:

| Diagram | Owed wording | Source on `main` |
|---|---|---|
| Hero | The release badge and status panel say v0.3.2; the latest published release is v0.3.3. "AI-assisted volume quota sizing is available and off by default." | `CHANGELOG.md`, README "AI" bullet |
| Coverage atlas (the README overview was corrected on 2026-12-25) | CAPIF core is built in part (provider and invoker management, publish and discover); it is no longer pipeline-only. The checked map counts 70 built and 34 pipeline tiles (2026-12-28), not 49 and 44. | `docs/COMPONENT_STATUS.md` row 46 (ADR-0794), `architecture.json` (`tools/diagrams/check_readme_sync.py`) |
| Coverage atlas, poster | The NEF relays UAS authentication and authorization (UUAA) to a configured USS over `Naf_Authentication`; integration tests use a USS test double. Partial UAS support, not pipeline-only. | `CHANGELOG.md` (TS 23.256, TS 29.255) |
| Charging, BSS and OSS | Cumulative usage reporting and release-figure settlement are the defaults; interval reporting and sum-of-intervals settlement are paired opt-in modes (ADR-0803, ADR-0804). | `CHANGELOG.md` [Unreleased] |
| Deployment topology | The NSSF Helm chart has a configurable replica count (default 1); two replicas were exercised in a kind cluster (ADR-0763). | `CHANGELOG.md` |
| All crystal diagrams | Each footer names its snapshot (README overview, core, NWDAF, deployment and charging: v0.4.0 at `DA093E8`, 2026-12-25; the coverage atlas: `MAIN @ A67EB31`, 2026-12-07; SBI trust and registration: v0.3.1 or earlier); regenerate a footer only when that diagram's wording is re-checked against the new commit. | -- |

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
