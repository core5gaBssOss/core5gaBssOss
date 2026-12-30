[← README](../../README.md)

<h2 align="center">About this project</h2>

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
  enabler, Ambient IoT, edge and application enablers, IMS/HSS, ProSe, 5MBS, OAM and media. Parts of
  it are built since v0.4.0 (IMS, HSS, CAPIF, edge, nearby discovery); see [R19 completeness](r19-completeness.md#r19-completeness).
- **AI:** NWDAF analytics, and AI-assisted quota sizing in the CHF (off by default), run in-process
  with ONNX Runtime. The model advises; a deterministic engine decides.
- **Tested end to end every release:** 100,000 provisioned subscribers and 10 million CDRs, from
  UERANSIM phones through the core and the CHF into Doris, with 0 sequence gaps, at about 285
  CDR/s on a single 4-core laptop ([details](scale-test.md#e2e-scale-test)).

This is an open, Apache-2.0 reference implementation that aims at production grade. It is **not
deployable in production yet**: [`docs/COMPLIANCE_P1_P15.md`](../COMPLIANCE_P1_P15.md) lists what
still blocks it, including Lawful Interception items deferred for future implementation.

**Why this matters:**

- Much of the world still has no affordable 5G, and commercial cores are priced for the largest operators. This one is **Apache 2.0**: read it, run it, fork it, own it.
- Built in modern C++ with CMake+vcpkg, with full spec traceability from 3GPP R19 YAML specs.
- Real telco-grade features: NRF/AMF/SMF/UDM/UDR/AUSF/PCF, N4/PFCP, UPF with an eBPF/XDP uplink GTP-U decapsulation path (a lab veth/netns fixture, not a gNB-facing N3), CHF converged charging (TS 32.290) with Gy/Sy/CAP, TMF620/632/651/654 BSS, NWDAF AnLF/MTLF with ONNX Runtime.

**Sovereign AI-Boosted**:

- NWDAF AnLF: NF_LOAD, ABNORMAL_BEHAVIOUR from real charging data, SERVICE_EXPERIENCE per S-NSSAI, SLICE_LOAD_LEVEL per S-NSSAI from the NSACF's slice counts (ADR-0649, merged since), UE_MOBILITY for one SUPI from the AMF's location reports (ADR-0652, merged since), NETWORK_PERFORMANCE number of UEs per TA from the same reports (ADR-0653, merged since). Update 2026-12-24: ABNORMAL_BEHAVIOUR is judged with a model of each subscriber's own usage, trained on the charging records, and the PCF can lower the session's speed because of it (ADR-0885).
- CHF: AI-driven rating & spending-limit policies, anomaly detection for fraud/overuse.
- **Sovereign by design:** the AI layer is built to run on a locally hosted open-weight LLM (any model whose licence you have vetted) for LLM-as-judge and policy reasoning, so a rural or air-gapped deployment needs no cloud dependency. The ML pipelines that ship today (NWDAF, CHF anomaly detection) are classical models, trained in a Python sidecar and run in-process; the LLM agents are on the roadmap, not in this tree yet.
- 100% open infrastructure: Apache Doris, Kafka (KRaft), PostgreSQL 16, Valkey 8 (replaces Redis per OSI compliance), MLflow, scikit-learn.

This targets a **production-grade, spec-traceable reference implementation** (raised from an
original lab-grade scope — see `docs/DECISIONS.md` ADR-0009 for why and what that changed).

"AI-Boosted 5G-Advanced Core, BSS and OSS" is the display name (ADR-0508). The repository is
[`core5gaBssOss/core5gaBssOss`](https://github.com/core5gaBssOss/core5gaBssOss) (ADR-0510); technical
identifiers (CMake project name, vcpkg package name) stay as short slugs. See [`docs/DECISIONS.md`](../DECISIONS.md) for every
architectural choice made (and rejected) along the way.
