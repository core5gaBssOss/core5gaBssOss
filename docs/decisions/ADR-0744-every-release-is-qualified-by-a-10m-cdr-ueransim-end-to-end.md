## ADR-0744: Every release is qualified by a 10M-CDR UERANSIM end-to-end run with 100,000 provisioned subscribers

**Date:** 2026-12-05. **Status:** Proposed.

**Context.** Earlier charging load figures (ADR-0337, ADR-0340) came from `cdr-traffic-gen`, which
posts charging requests straight to the CHF and bypasses the RAN, AMF, SMF and UPF. The maintainer
asked for evidence at scale through the whole path. The first such run reached 10M CDRs on
2026-12-05 and found five defects on its way, fixed in ADR-0668 to ADR-0672.

**Decision (maintainer, 2026-12-05).**

1. **Every release gets a run.** Starting with v0.3.0, each release is qualified by one UERANSIM
   end-to-end run:
   - 100,000 subscribers provisioned through the BSS provisioning API (ADR-0382);
   - traffic until 10,000,000 CDRs are in Doris.
   The run builds from the release tag.
2. **It runs on the permanent test machine, mastermind-007,** which is not a CI runner. A second,
   current-generation machine may run it as well when it is free; both results are then
   published.
3. **What is published.** The release notes and the README section "End-to-end scale test — every
   release" give the measured results:
   - CDR totals;
   - sequence gaps;
   - lost rows;
   - sustained rate in 10-minute windows;
   - the machine;
   - disclosures.
   Nothing is extrapolated. The run directory keeps the scripts, the NF configuration and the
   commits used, so runs compare across releases.
4. **The data is cleaned between runs.** After a run is frozen and reported, its CDR data is
   deleted if storage allows, so the next release starts from zero. The subscribers stay.

**Rejected alternatives.**

- *`cdr-traffic-gen` only.* It is faster and cheaper, but proves nothing about the AMF, SMF and UPF
  or the N4 usage reporting that produces the CDRs.
- *Run it in CI.* A 10M run takes hours of a whole machine, and CI already runs on developer
  machines (ADR-0572 B10).

**Limits, disclosed in every run's results.**

- **The concurrent load is small.** At most 500 UEs are attached at once, on 10 simulated gNBs.
  100,000 is the provisioned subscriber count, not concurrent load.
- **The traffic is uplink ICMP.** On the first run, echo replies did not reach the UE.
- **Lab settings are used:** CDR batching, one shared test K/OPc, a zero-rated tariff.
- **It is not a production capacity claim.**

**First run, the baseline** (2026-12-04 20:02 to 2026-12-05 17:14 IST, pre-v0.3.0 build on
mastermind-007):

- **CDRs:** 10,008,711 (4,136 Create, 10,004,575 Update), from 2,132 charging sessions.
- **Integrity:** 0 sequence gaps, 0 lost rows.
- **Rate:** about 285 CDR/s sustained on the final build (10-minute windows 272–308).
- **Disclosures:**
  - The total built up over four rounds while ADR-0668 to ADR-0672 were fixed.
  - UERANSIM v3.3.0's gNB crashed twice under load, leaving 50 UEs idle for the last ~4.5 h.
