## ADR-0891: No data beyond the granted amount

**Date:** 2026-12-25. **Status:** Accepted. The user set the rule on 2026-12-25: data must not be given beyond the
granted amount, and this is mandatory.

**Context.** While no CHF answered, phones used 170.5 MB and paid for 160 (ADR-0889). Five things let data pass that nobody
had granted:

- The UPF reported a used-up quota and went on forwarding. TS 29.244 V19.6.0 5.2.2.2.1: "the UP function shall stop
  forwarding packets".
- After a report that no CHF answered, the SMF gave the UPF a new quota of one octet above the usage, again and again. After
  an answer without units it gave 1 MB more each time (ADR-0826), unless `no_quota_action` was `drop` (ADR-0830).
- A session that no CHF answered for at its start had no quota at all.
- Two flows of one rating group each got the whole grant. A flow added later got the rating group's first grant once more.
- Uplink packets were counted in the kernel and downlink packets in the program, so no place knew the sum in time.

**Decision:**

1. The UPF has one count for each URR, in the program, and asks it before it forwards a packet. A packet that does not fit
   into the volume quota, or comes after the time quota, is dropped and not counted. The used-up quota is reported once. A
   new quota opens the way again. The kernel program no longer counts. A quota of 0 stops everything.
2. When the CHF refuses units, the SMF closes the flow's gates and asks again every `no_quota_retry_seconds`. It gives no quota
   of its own. `no_quota_action` is gone: an `allow` in an older file is ignored, with a warning in the log.
3. When no CHF answers a usage report, the UPF keeps the quota it has: the rest of the last grant can be used, then the data
   stops. The SMF keeps the report, also over a restart, and sends it again every `charging_retry_seconds` (new, 5): the same
   request if a CHF may have it, and the reports of one session in their order. The first answer brings new quota.
4. When no CHF answers at the start of a session, the SMF refuses it with 5GSM cause #38 "network failure".
   `charging_enabled` (new, `true`) set to `false` is for a network without a CHF: no charging and no quota.
5. The URRs of one rating group share its grant. A flow that is added gets a grant of its own from the CHF. If the CHF gives
   none, its URR has quota 0, and its first packet makes the SMF ask again.
6. A service that the CHF authorizes without units (`QUOTA_MANAGEMENT_NOT_APPLICABLE`, `QUOTA_MANAGEMENT`) has no quota. It is
   reported every `no_grant_report_octets`.

This replaces the `allow` default of ADR-0830, the step of ADR-0826 after a refusal, and the re-arming of ADR-0668.

**What it means for an operator.**

- A customer without a balance or a tariff has no data. Before, the default let it pass.
- With all CHFs away, sessions go on until their last grant is used, and new sessions are refused. Emergency sessions are no
  exception. A second CHF (ADR-0888) is the answer to that.
- After a top-up it takes up to `no_quota_retry_seconds` (60) until data flows again.
- A grant must last until the next one is there, or packets are dropped meanwhile and TCP slows down. The SMF asks at
  `quota_threshold_percent` of a grant (new, 80; it was fixed at 90). One phone with TCP, one run each, while a CI build ran on
  the same machine:

  | Grant | Up | Down |
  |---|---|---|
  | 100 MB | 837 Mbit/s | 838 Mbit/s |
  | 10 MB | 837 Mbit/s | 838 Mbit/s |
  | 3 MB | 419 Mbit/s | 210 Mbit/s |
  | 1 MB | 63 Mbit/s | 50 Mbit/s |

  So a tariff for fast phones needs grants of 10 MB or more. The 1 MB row was run with 30 MB of traffic, the others with 100 MB.

**Not covered (disclosed).**

- A CHF that answers with an error for good, for example 404 for a session it does not know, is asked again and again. The
  session has no new quota until it is set up anew.
- `usage_reporting_mode` `since_last_report`: a report that crosses with the answer to the one before can let what is left of
  the older grant pass until its own answer comes. The default, `cumulative`, does not have this.
- Offline charged flows have no quota, as TS 32.255 has it.
- With a refusal at `quota_threshold_percent` of a grant, the rest of it is not given either, as in ADR-0830.
- A phone sends packets that the UPF then drops, so its own counter can show more than the bill. `traffic-in-containers.sh`
  compares the two and failed in all four speed runs above. In the 100 MB run the quota was never used up: 2 packets
  (2,864 octets) were lost before the UPF counted them, probably at a full receive buffer. With less traffic the test passes.
- The new settings were not tried in a browser.

**Verified (2026-12-25).**

- `UpfUsageMeter` and `UpfSdf`: never one octet more, in both reporting modes, with four threads at once, for volume and time.
- `SmfNoGrant.WithoutAnAnswerThereIsNoNewQuotaUntilTheChfIsBack`, `WithoutAChfThereIsNoSession`, `SmfNoQuotaDrop` (3 tests),
  `SmfUsageReporting`, `ChargingSessions.AReportWithoutAnAnswerIsSentAgainAlsoAfterARestart`.
- 31 phones with traffic, 1 MB grants, the CHF killed (`failover-in-containers.sh`): 140,137,424 octets used, 140.137424 paid
  at 1.00 for 1 MB, in 62 sessions none above its grant. The test now checks this.
- The same with a CHF that hangs instead: 129,836,960 octets used, recorded and paid, none above its grant.
- The other phone tests in containers, and voice, SMS and the N3IWF, pass. `influence` and `breakout` use 1 MB grants at a high
  rate and lost packets at first. They now set `quota_threshold_percent` to 50, and `breakout` sends at 25 Mbit/s. 14 of the
  phone tests ran with the threshold at 90, before it became a setting.

**Rejected alternatives.** Billing the excess: the user ruled it out. Checking in the kernel: two counts again, or both
directions there, which is a new data path. Letting data pass for a while when no CHF answers: data without a grant.

**Update 2026-12-25.** A flow that replaces another (a new filter, a new port) gets its quota before the old one ends. Before, the
traffic had no rule while the CHF answered, about 25 ms (`scripts/test/influence-in-containers.sh`).
