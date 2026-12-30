[← README](../../README.md)

<h2 align="center">Contributing / working style</h2>

This project is built in small, reviewable increments — one NF or subsystem at a time, with the
TS 23.502 procedure list for each NF shown and approved before implementation. Every stub,
simplification, or non-conformant shortcut is called out explicitly rather than left for review to
discover. See [`CLAUDE.md`](../../CLAUDE.md) for the full engineering rules and mandated tech stack.

**Outside contributions** are being prepared, not yet open. The rules are in
[`.github/CONTRIBUTING.md`](../../.github/CONTRIBUTING.md) (ADR-0467): one area per PR (Core,
Provisioning, Charging/BSS, Products and Catalog, Security/LI, NWDAF/Analytics, Automation/Deploy,
GUI; platform libraries are maintainer-only), the maintainer keeps the final merge and releases, and
contributions will need a signed CLA. `CODEOWNERS`, area and size labels with a one-area-per-PR
check, and the "Protect main" ruleset (no deletion, no force-push, linear history) are in place
(ADR-0509; since 2026-12-03 the label check runs on `pull_request` for same-repository PRs only,
because GitHub now restricts `pull_request_target` on public repositories, ADR-0658), and the repository moved to the `core5gaBssOss` organization (ADR-0510). The CLA text
and bot and `bootstrap.sh` are **not done yet**; fork-PR approval is already required for every
outside contributor. Releases follow SemVer, recorded in [`CHANGELOG.md`](../../CHANGELOG.md). This README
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

<h2 align="center">Documentation</h2>

| Document | What it covers |
|---|---|
| [`docs/ARCHITECTURE.md`](../ARCHITECTURE.md) | Architecture |
| [`docs/DECISIONS.md`](../DECISIONS.md) | Every architectural decision (ADRs), including rejected alternatives |
| [`docs/TRACEABILITY.md`](../TRACEABILITY.md) | Procedure → TS clause → code → test |
| [`docs/CHARGING_MAPPING.md`](../CHARGING_MAPPING.md) | 3GPP charging fields → TM Forum SID → TMF API |
| [`docs/SECURITY_COMPLIANCE.md`](../SECURITY_COMPLIANCE.md) | 3GPP 33-series assessment |
| [`docs/REFERENCE_POINTS.md`](../REFERENCE_POINTS.md) | Every reference point from N0 to N100: its ends, protocol, specification and state (generated, checked against the code, ADR-0834) |
| [`docs/R19_COMPLETENESS.md`](../R19_COMPLETENESS.md) | Every REL-19 OpenAPI file not used by code yet, with its owning ADR (generated, ADR-0539) |
| [`specs/README.md`](../../specs/README.md) | Vendored spec inputs, and how to fetch the documents the code cites |
| [`CHANGELOG.md`](../../CHANGELOG.md) | Releases and notable changes |
