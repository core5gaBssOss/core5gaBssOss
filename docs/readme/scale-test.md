[← README](../../README.md)

<a id="e2e-scale-test"></a>
<h2 align="center">End-to-end scale test — every release</h2>

Every release, starting with v0.3.0, is qualified by one end-to-end run on a single machine:
**100,000 provisioned subscribers and 10 million CDRs**. The CDRs come from simulated phones
through the real 5G core and charging path, not from a synthetic CDR generator. Each release's
notes carry that run's measured results; nothing in this section is extrapolated.

IMS calls, 4G, 3G and 2G voice and SMS join this run with the first release that contains them
([ADR-0836](../decisions/ADR-0836-release-qualification-runs-include-ims-4g-3g-and-2g-calls.md)).
v0.4.0 is the first release with IMS calls and SMS. It was tested on 29 December 2026, before it was published, with IMS calls, 3G and 2G calls and SMS; its results are below, after those of the first run
(see also [New for v0.4.0](new-in-v0.4.0.md#new-for-v040)). It had 2 million CDRs, by the [test plan](../RELEASE_TEST_PLAN.md) of today.

**The path under test:** UERANSIM UEs and gNBs → AMF and SMF (N1/N2/N4) → UPF (XDP datapath,
usage reporting) → SMF → CHF (`Nchf_ConvergedCharging` over HTTP/2 with mTLS) → CDRs in Apache
Doris. Subscribers are provisioned through the BSS provisioning API, a resumable order saga
(ADR-0382), into the UDR and the BSS. Later orders change the product, suspend, resume or end the
service (ADR-0876); open sessions follow at once.

**First run: the baseline, 2026-12-04 20:02 to 2026-12-05 17:14 IST, on a pre-v0.3.0 build** (ADR-0744)

| | Measured |
|---|---|
| Subscribers provisioned | 100,000: 80,000 consumer (prepaid) and 20,000 enterprise (postpaid). Each has UDR authentication, subscription and policy data, plus a BSS party, account, product subscription and balance bucket. Provisioned at 126.6 orders/s, p50 50 ms, p99 199 ms. |
| Attached at once | 500 UEs, 500 PDU sessions, 10 gNBs (UERANSIM v3.3.0); 432–482 of them carrying traffic |
| Traffic | Uplink ICMP from every UE, 1,400-byte packets every 50 ms |
| CDRs | 10,008,711 (4,136 Create, 10,004,575 Update) from 2,132 charging sessions; 252.9 MB in Doris |
| Integrity | 0 sequence gaps, 0 lost rows |
| Sustained rate | about 285 CDR/s on the final build (10-minute windows: 272–308) |
| Machine | One laptop: Intel Core i7-4800MQ (4 cores / 8 threads), 30 GB RAM, 2 TB SATA SSD. The whole core, the BSS, UERANSIM and Doris all ran on it. |
| Software | UERANSIM v3.3.0, Apache Doris 4.1.3 |
| NF errors | 0 in the UPF, CHF, PCF, UDM, AUSF, UDR and NRF. The AMF and SMF log a known line on every registration and session, because no NSACF is deployed. The SMF also logged one OAuth2 token error at startup, before its NRF registration. |

What this run does **not** show:

- **The 10M is cumulative.** It built up over four rounds while bugs found by the run were fixed
  (ADR-0668 to ADR-0672). Only the last round's rate is a capacity figure; the wall-clock time
  to 10M is not.
- **Simulator stability:** UERANSIM v3.3.0's gNB crashed twice under load, so 50 UEs were idle
  for the last ~4.5 hours.
- **Downlink:** echo replies do not reach the UE yet, so the load is uplink volume only. This is
  under investigation.
- **Lab settings:** CDRs are batched, so up to 1 s of them is lost if the CHF is killed; all
  subscribers share one test K/OPc; the tariff is zero-rated.
- **Not a production capacity claim:** this is one laptop, with no redundancy.

**v0.4.0, 29 December 2026, 07:18 to 15:50 Dubai time**: 100,000 customers, 250 phones, calls and SMS at 20 a second, on one laptop

| | Measured |
|---|---|
| Customers | 100,000: 80,000 consumer and 20,000 enterprise, on nine products; 99,955 were drawn by the traffic and each of them has CDRs |
| CDR rows | 2,007,731, of them 787,434 final; 65 a second |
| Calls and SMS | 612,398 started and completed, 0 failed: VoNR 175,069, VoLTE 175,451, 3G 43,804, 2G 43,538, SMS 174,536 (all delivered) |
| Charges | 787,209 checked against a price worked out apart from the CHF, 0 wrong; 100 enterprise bills, 0 wrong |
| Data | 121,160,974,000 octets, equal in the UPF, the CHF and the CDRs |
| Integrity | 0 stored twice, 0 sequence gaps, 0 sessions left open, 0 restarts |
| Product cases | 107 cases for 100 consumers and 100 enterprise customers each: 21,400 customers, 0 wrong; 201 bills of families, departments and their company, 0 wrong |
| Roaming | 5,000 sessions in another network, 0 failed, all at the roaming price |
| Speed steps, up / down | 203.4 / 201.7 Mbit/s without a limit; 98.3 / 96.3 in the 100 step; 9.6 / 9.6 in the 10 step; 1.0 / 1.0 in the 1 step, also over 60 seconds |
| Usage by analytics | equal to the CDRs to the octet |
| Retest with grants of at most 512 MB (ADR-0970) | the 107 cases again for 21,614 new customers, 201 shared and 100 enterprise bills: 0 wrong; 186.8 Mbit/s on the 10 GB bundle with the limit and without it |
| Slowdown during a session of the 10 GB bundle | 194.2 to 4.7 Mbit/s by a 5 Mbps rule, 62.6 seconds and 1.53 GB after the burst began; back to 204.5 afterwards |

What this run does **not** show:

- **Radio.** Data and voice media come from 250 simulated phones. Calls, SMS and the product cases are the requests that the network functions send the CHF.
- **Slow faults.** It ran 8.5 hours, not days.
- **Late starts.** 12.7 % of the calls and SMS started more than a second late. All were completed and charged; the cause is not found.
- **The model for abnormal use.** It had 151 of the 500 usage windows it needs, so the analytics worked by the average of the day. A burst of 300 MB after 30 sessions of 1 MB brought one session from 212 to 4.7 Mbit/s by the 5 Mbps rule of the PCF, and back after its 600 seconds. With the 10 GB bundle it did **not** act within the session: the whole bundle is one quota, so the analytics saw the use only at the end. Since then the CHF grants at most 512 MB at once ([ADR-0970](../decisions/ADR-0970-a-data-grant-is-at-most-512-mb-so-a-session-comes-back-for.md)); the retest above shows a session of that bundle slowed while it runs. The main run was not repeated with this change.
- **Calls while the disk is slow.** In the longer run after the main test, 62 of about 590,000 calls and SMS, all VoNR or VoLTE, got the CHF's answer too late while the disk was slow. No finished charge was wrong. v0.5.0 serves the calls of a connection side by side.
- **A real 2G or 3G exchange (MSC).** 2G and 3G calls were charged for this project's test client only. A real exchange packs two CAP parameters in another way and cannot be charged with v0.4.0; the correction comes with v0.5.0.
- **The mix of the later rule.** From v0.5.0 half of the customers are enterprise and all cases are equal ([test plan](../RELEASE_TEST_PLAN.md)).

**Since the first release: 1,642,998 customers set up and 93,345,763 CDRs** ([register](../RELEASE_TEST_PLAN.md#total-since-the-first-release)).
