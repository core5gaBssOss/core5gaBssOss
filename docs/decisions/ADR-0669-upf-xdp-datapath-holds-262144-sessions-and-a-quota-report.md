## ADR-0669: UPF XDP datapath holds 262144 sessions, and a quota report also covers the threshold it crossed

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** The 500-UE load run on mastermind-007 (2026-12-04, 20:02 IST) showed two UPF faults.

1. **Only a few sessions were charged.** 206 UEs were sending uplink traffic, but the CHF charged
   only about 40 sessions. The XDP program `nfs/upf/bpf/gtpu_decap.bpf.c` sized its per-session
   hash maps (`teid_map`, `urr_map`, `qer_map`) at 64 entries each. `Datapath::register_urr`
   fails beyond that ("failed to register URR for TEID ..."), so the session is not measured and
   produces no usage reports. These sizes date from the single-UE lab scope. Two ring buffers were
   also sized for it: `tpdu_ringbuf` at 256 KiB (about 170 records of 1.5 KB; a full buffer drops
   the packet) and `usage_report_ringbuf` at 4 KiB (about 200 events).
2. **Two Updates per crossing.** The SMF sets the Volume Threshold at 90% and the Volume Quota at
   100% of the grant. With the lab's 10,000-octet grant they are 1,000 octets apart, smaller than
   one 1,428-octet ping packet. One packet then crosses both. The XDP program and the userspace
   `usage::Meter` report the quota and latch only the quota, so the next packet reports the
   threshold again: a second Sx Session Report and a second, near-empty CHF Update (seen as pairs
   such as 4,149,830 then 4,149,882 octets).

**Decision.**

1. `teid_map`, `urr_map` and `qer_map` hold 262,144 entries each, the same bound as the AMF's UE
   states per association (ADR-0666). `tpdu_ringbuf` is 64 MiB and `usage_report_ringbuf` 1 MiB.
2. When a quota crossing is reported, the threshold latch is also set if the same total crossed
   it, in both `gtpu_decap.bpf.c` and `usage::Meter::check`. A threshold crossed by an earlier
   packet is still reported on its own, before the quota.

Disclosed limits:

- **Kernel memory.** BPF hash maps are preallocated: three maps of 262,144 entries plus 65 MiB of
  ring buffers. The memory use has not been measured. The sizes are compile-time constants in the
  BPF object, not configuration; making them configuration means setting them from userspace
  before load (`bpf_map__set_max_entries`), which is a follow-up.
- **The quota is still not enforced.** As the BPF comment already discloses, the UPF keeps
  forwarding after the quota is reached (no TS 29.244 Annex C.2.1.1 stop). Unchanged here.
- **Threshold and quota 1,000 octets apart** is a consequence of the lab's tiny grant
  ("E2E data 0.01MB grant"). With realistic grants one packet rarely crosses both.

**Rejected alternatives.**

- *Report both crossings as two reports, as before.* It doubles the CDRs with near-empty Updates
  and makes the per-MB CDR rate depend on packet size.
- *A smaller bound such as 4,096.* It would pass this run but not the 100K-subscriber target.

**Verified** (2026-12-04, this branch):

- `tests/integration/test_upf_usage_meter.cpp` (8 tests) passes. `TheQuotaIsCheckedBeforeTheThreshold`
  now expects no second report; it fails against the old `usage_meter.cpp` and passes with this
  change. The new `AThresholdCrossedOnItsOwnIsStillReportedBeforeTheQuota` checks that a
  separate threshold crossing is still reported.
- `gtpu_decap.bpf.c` compiles with clang-18 `-target bpf` (its two existing alignment warnings
  are unchanged). The program has not been loaded into a kernel here; the verifier's acceptance of
  the larger maps is checked by CI's UPF tests and by the mastermind-007 run.
- Not yet verified: that all 500 sessions are charged on mastermind-007.
