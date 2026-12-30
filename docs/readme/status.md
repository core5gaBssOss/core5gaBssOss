[← README](../../README.md)

<h2 align="center">Status</h2>

Summary:

| Area | Status |
|---|---|
| SBI framework and code generation from the R19 YAML | Done |
| Control plane: UE registration and PDU session establishment, end to end over real NGAP/NAS | Done Update 2026-12-24: also slices, handover with traffic, restarts that keep the state, and phones on untrusted Wi-Fi |
| User plane: PFCP and an eBPF/XDP uplink GTP-U path (lab fixture, not a gNB-facing N3) | Done for what is stated Update 2026-12-24: traffic in both directions between simulated phones and a data network, IPv4 and IPv6, limits per flow, N9 and local breakout; run in containers on one host |
| Charging and TM Forum BSS | Verified end to end in the lab |
| NWDAF and AI/ML pipelines | In progress Update 2026-12-24: the first closed loop, from charging records to a policy, runs end to end (ADR-0885) |
| Release 19 NFs (Tier 2/3) | In progress: 10 of 16 Tier 2 NFs built; Tier 3 not started. R19 completeness (V2X/A2X, UAS drones, VAE, Ambient IoT, edge and application enablers, IMS/HSS, ProSe, 5MBS, OAM, media): 262 of 472 REL-19 API files not used yet in v0.4.0 ([register](../R19_COMPLETENESS.md), ADR-0539) |
| Operator console | Started Update 2026-12-30 (in v0.5.0): the state, the settings and the databases of all nodes, with a second person for each change (ADR-1022) |
| Lab packaging (Compose, Helm) | Partial Update 2026-12-24: installation, upgrade and rollback of the Compose lab from a guide ([`docs/operations/lab-installation.md`](../operations/lab-installation.md)) Update 2026-12-30: one command installs the databases and 14 nodes in Kubernetes ([guide](../operations/kubernetes-installation.md), ADR-1030); run in a cluster of one machine. |

<h2 align="center">Source of truth</h2>

3GPP OpenAPI YAML (REL-19, vendored under [`specs/`](../../specs/)) is the only source for API shapes,
paths, schemas, and enums used anywhere in this repo. Nothing here hand-writes a DTO that the YAML
can generate, and nothing invents a TS number, reference point, or field name that isn't in the
spec text. Full conventions are in [`CLAUDE.md`](../../CLAUDE.md).
