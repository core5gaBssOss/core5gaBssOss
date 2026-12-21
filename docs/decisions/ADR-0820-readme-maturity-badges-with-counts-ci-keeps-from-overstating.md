## ADR-0820: README maturity badges, with counts CI keeps from overstating

**Date:** 2026-12-19. **Status:** Accepted (user-approved 2026-12-19, "1. yes go ahead").

**Context.** The README had six badges: CI, OpenSSF Scorecard, licence, 3GPP release, C++ and CMake.
The user asked for more of them, to show the project's maturity. A badge is read as a fact, so each
one needs proof behind it.

**Decision.** Twelve badges in three rows below the existing six. Each links to its proof.

| Row | Badges |
|---|---|
| Quality | latest release, fuzz nightly, docs lint (all three live), sanitizers in CI, test cases |
| Standards | REL-19 API files in use, SBI security, charging protocols, TM Forum APIs |
| Platform | decisions, Docker, Kubernetes |

`scripts/docs/gen_readme_badges.py` writes the three counts. CI `lint` runs it with `--check`, which
fails when a badge claims more than the repository holds. Test cases and ADRs are rounded down. An
old but true count only prints a note, so a PR that adds a test does not fail.

**Disclosed.**

- "Test cases" counts GoogleTest macros in `tests/`, not tests that ran or passed in a CI run.
- "API files in use" is the lower bound of `docs/R19_COMPLETENESS.md`, not a proof of conformance.
- TLS 1.3 is the default. `libs/sbi-core` also has an optional TLS 1.2 profile.
- The SBI security badge describes the network functions. Not every BSS service checks tokens.
- The badges of shields.io are loaded through GitHub's image proxy, so they depend on that site.

**Rejected alternatives.**

- *A badge for the nightly coverage workflow.* That workflow only starts `ci.yml`, so its badge is
  green even when the coverage run fails.
- *"Production ready", "carrier grade" or "3GPP compliant".* No independent evidence (guardrail 6).
- *VoNR and IMS.* Not before a call works.
- *Exact test and ADR counts.* Nearly every PR would have to change the README.

**Update 2026-12-21 (user request).**
- **Layout.** The badges are laid out in one centered table, a labelled row each for Project, Quality, Standards, Charging and BSS, and Engineering, so the rows line up. Before, four centered paragraphs of different lengths were each centered on their own.
- **Charging badge.** It now names N28 (PCF↔CHF spending limit control, ADR-0833) and Diameter Ro (the CHF's IMS side, ADR-0839), which were built but not shown.
- **Two new counted badges.** The first shows the reference points of `docs/reference-points.json` in state "built" and "one side", out of 84 (30 and 19 today). The second shows the network functions, the directories of `nfs/` but the hello-nf sample (34 today). `gen_readme_badges.py` computes both and `--check` fails if either is overstated, as for the other counts.
- **Counts refreshed.** Tests 2,000+, ADRs 710+, API files 185.
