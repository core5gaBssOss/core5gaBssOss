## ADR-0572: Release plan for v0.2.0 and v0.3.0: ordered execution of the 2026-11-10 in-depth evaluation

**Date:** 2026-11-10. **Status:** Proposed (user, 2026-11-10: "recommend the order of execution
... I need to finish and release the next version fast. Please record as ADR"). Follows ADR-0009
(production-grade target), ADR-0467/ADR-0509 (how releases are cut, `docs/RELEASING.md`), v0.1.0
(2026-10-31) and REVIEW-5ae0ef1.

**Context.** On 2026-11-10 the project was evaluated in depth against its own target (ADR-0009):
`docs/COMPONENT_STATUS.md`, the REVIEW-5ae0ef1 ledger, the README status rows,
`docs/COMPLIANCE_P1_P15.md`, `docs/R19_COMPLETENESS.md` and `docs/TRACEABILITY.md` were read and
then checked against the code, tests, CI and deployment files at `main` 478ea5e5. Most of what
follows the repository already discloses; this ADR records it in one place and fixes the order in
which it is worked off. Wording per project rule: open items are *deferred for future
implementation*.

*A. Items that stand between the project and a real deployment.*

| # | Item (deferred for future implementation) | Evidence | Disclosed before |
|---|---|---|---|
| A1 | User plane is uplink-only: GTP-U decapsulation into a TUN device; no downlink (N6 to N3 encapsulation), no gNB-facing N3, IPv4 only, 4 of ~46 TS 28.552 GTP measurements | `nfs/upf/src/datapath.hpp`; README Phase 3; `docs/PERFORMANCE_MAPPING.md` | yes |
| A2 | No paging / network-triggered service request (TS 23.502 4.2.3.3): MT reachability is `UNREACHABLE` without a live NGAP association | TRACEABILITY "no paging"; one `paging` mention in `nfs/amf/src` | in part |
| A3 | PDU session type IPv4 only: no IPv6, IPv4v6, Ethernet or Unstructured (TS 23.501 5.6.10, 5.8.2.2), SSC mode 1 only, no ULCL/multi-homing; 5 of 29 NFs register `ipv6Addresses` | `nfs/smf/src/main.cpp` | no |
| A4 | Single replica by design, Kubernetes never run: every chart `replicas: 1`, AMF/NRF state in memory; 36 charts `helm lint`/`template` only; no chart for Postgres, Valkey, Doris, Kafka or ClickHouse (Keycloak's Postgres excepted); geo-redundancy (P11) deferred by the user 2026-09-05 | `deploy/helm/*/templates/deployment.yaml`; ADR-0513/0515/0516; `docs/COMPLIANCE_P1_P15.md` | yes |
| A5 | Lawful interception "still a deployment blocker": CC-POI in the UPF is never called from the datapath; SIRF in the NRF not built | README LI row; COMPONENT_STATUS rows 51-52 | yes |
| A6 | No EPC interworking (N26), non-3GPP access, emergency services, PWS, ATSSS, SNPN, satellite | COMPONENT_STATUS rows 87-104, ADR-0550 | yes |

*B. Items against the production-grade bar.*

| # | Item (deferred for future implementation) | Evidence |
|---|---|---|
| B7 | SBI error conformance half done: 546 of 986 error responses carry no TS 29.500 table 5.2.7.2-1 `cause` (SBI-03). NRF PATCH non-conformance and NRF DELETE 204 open. The ledger row SPEC-05 is stale: ADR-0521/0522/0523 closed it | `docs/reviews/REVIEW-5ae0ef1.md` |
| B8 | Secrets are file-mounted passwords; OpenBao (ADR-0560) pipeline only; per-container secret separation in compose open (SEC-04) | ledger SEC-04; ADR-0560 |
| B9 | Test evidence: no coverage measurement; libFuzzer targets never run in CI; end-to-end NAS/NGAP driven by the project's own `tests/integration/ue_nas_driver.cpp`, UERANSIM by hand only and `simulators/ransim/README.md` says its configs are not in the repo | `tests/fuzz/CMakeLists.txt`; `.github/workflows/ci.yml` |
| B10 | CI is one self-hosted runner on the developer's machine, ~2.5 h per run, serial | `/home/mastermind/actions-runner` |
| B11 | Operations: no backup/restore, DR, rolling-upgrade or schema-migration procedure; schemas are `CREATE TABLE IF NOT EXISTS` files; config changes need a restart | `deploy/db/*`; ADR-0569 |
| B12 | Performance evidence covers the NRF only; "700M CDR" is a design claim (DOC-07); UPF/AMF/SMF never measured; TS 28.552 SMF 16 of ~54 | `docs/BENCHMARK_RESULTS.md`; `docs/PERFORMANCE_MAPPING.md` |

*C. Breadth, honestly recorded as pipeline.* 72 of 112 COMPONENT_STATUS rows are "Already in
Pipeline", 5 partial, 35 built; six Tier 2 NFs unbuilt (EASDF, UCMF, NSSAAF, MB-SMF/MB-UPF,
MBSF/MBSTF); 305 REL-19 API files registered, none built. BSS: TMF620/622/630/632/651/654/678
built, TMF640 in progress (ADR-0569); TMF633/635/637/638/639/666/676/688/727 of CLAUDE.md absent;
`docs/CHARGING_MAPPING.md` still has TODO rows. Operator GUI: four-eyes editing live for
`product-catalog` only.

*D. Ledger drift.* Three records lag the code: ledger row SPEC-05 (above), the ransim README,
`scripts/pipeline-clean.sh` (NOAUTH since ADR-0514, found 2026-11-09, ADR-0571).

*What holds up.* Spec fidelity (no invented field found in two reviews), mTLS and ES256 OAuth2
with audience/scope/subject checks, the CHF (converged charging, Gy, CAP, TS 32.298 CDRs, TAP3,
bill run), N2 and Xn handover, SEPP N32 with PRINS, LI ADMF/MDF2/MDF3, the codegen spine, and the
habit of disclosing stubs in ADRs.

**Decision:** three releases, each with a fixed scope, cut per `docs/RELEASING.md`. v0.2.0 closes
what is already in flight and the small follow-ups, so it can ship in days, not months; the user
plane goes to v0.3.0; operability to v0.4.0. Nothing from A or B is silently dropped: every item
has a release or is marked pipeline.

*v0.2.0: control plane, charging and provisioning close-out.* Order of execution, one PR each,
sizes S (one session), M (two or three sessions):

1. S. Ledger hygiene: ledger row SPEC-05 marked closed by ADR-0521/0522/0523; `simulators/ransim/README.md`
   current, `config/gnb.yaml`/`ue.yaml` committed; `scripts/pipeline-clean.sh` authenticates as the
   CHF ACL user; `CHANGELOG.md` *Unreleased* carries ADR-0566..0571 (#13-#18); COMPONENT_STATUS
   date. Docs and scripts only.
2. S. NRF `PATCH /nf-instances/{id}` conformance and `DELETE` 204; the #15 class (decoded path
   values forwarded into another NF's URI, ADR-0570) audited in every NF that builds a URI from a
   request path, with a test that fails without the fix.
3. M. TMF640 `PATCH /service/{id}` (mapping row A4, `odbPacketServices`), then TMF640 DELETE and
   notifications, in the UDR-split shape of ADR-0569. This completes the provisioning story that
   v0.2.0 is named for. TMF664 (ADR-0558 decision 5) stays after it and may slip to v0.3.0.
4. M. SBI-03: the remaining 546 error responses get their table 5.2.7.2-1 `cause`, one NF per PR,
   generator-assisted where the handler is generated.
5. S. Test evidence that costs no runner time per PR: libFuzzer targets as a nightly workflow on
   the same runner (fixed time budget per target), and a recorded UERANSIM registration plus PDU
   session run in `simulators/ransim/README.md` with the exact commands.
6. S. Release PR: version 0.2.0 in `CMakeLists.txt` and `vcpkg.json` (last PR, because the
   `vcpkg.json` change invalidates the CI cache and that run rebuilds the dependencies),
   `CHANGELOG.md` section, tag, release notes per `docs/RELEASING.md`. The notes repeat the v0.1.0
   sentence: aims at production grade, not deployable in production yet.

*v0.3.0: two-way user plane and idle mode.* Order fixed by dependency; each item gets its own
procedure list for approval before code (CLAUDE.md guardrail 2):

1. UPF downlink: N6 to N3 GTP-U encapsulation from the FAR, a gNB-facing N3 toward the UERANSIM
   gNB, PDR/FAR/QER for the downlink direction, ping through the UE TUN as the end-to-end test
   (A1). TS 29.244 for PFCP, TS 29.281 for GTP-U.
2. SMF PDU session types IPv6 and IPv4v6 with IPv6 address management (TS 23.501 5.8.2.2) and
   `ipv6Addresses` in every NF profile (A3). Ethernet and Unstructured stay pipeline.
3. Paging and network-triggered service request (TS 23.502 4.2.3.3; NGAP Paging, TS 38.413) (A2).
4. LI CC-POI called from the UPF datapath for the intercepted UE's PDRs (A5, needs 1).
5. UPF and SMF TS 28.552 measurements from the datapath, and a first UPF throughput number
   measured, not claimed (B12).

*v0.4.0: operability.* AMF/NRF state externalised, a kind cluster run with datastore charts and at
least two replicas of one stateless NF first (A4); OpenBao (ADR-0560) and compose secret
separation (B8); a schema-migration tool, backup/restore and upgrade procedure (B11); coverage
measurement in the nightly workflow (B9). CI moves off the developer's machine when a second
runner exists (B10).

*Pipeline, no release assigned (ADR-0550 scope).* A6 in full, the six Tier 2 NFs, the 305 REL-19
API files, the absent TMF APIs, the engineering console. These stay "Already in Pipeline" in
COMPONENT_STATUS.

**Rejected alternatives.**

- **Holding v0.2.0 until the user plane carries traffic.** It would delay a release by the whole
  of v0.3.0 while eighteen merged PRs since v0.1.0 (TMF codegen, TMF640, UDM path encoding,
  Valkey ACL, NWDAF/CHF fixes) go unrecorded. The user asked for a fast release.
- **One large release that closes A and B together, called 1.0.** It contradicts the small,
  reviewable increments of CLAUDE.md, and a 1.0 would claim production grade without the evidence
  (guardrail 6).
- **Kubernetes and high availability before the user plane.** Without two-way traffic there is
  nothing for a second replica to carry, and the host has no kind, kubectl or helm.
- **Fuzzing on every PR.** One runner, ~2.5 h per run; nightly on a time budget costs nothing per
  PR.
- **Dropping A6 or the 305 API files from the plan as out of scope.** They stay pipeline per
  ADR-0550; the project's scope is unchanged, only its order.

**Disclosed.**

- The sizes S and M are estimates from this session's PR history (#13-#18), not measurements. v0.3.0
  item 1 is the one piece of new kernel-side work; it is not sized here.
- No test or code changes in this ADR's PR; it fixes the plan only. The v0.1.0 release notes'
  sentence "not deployable in production yet" stays true through v0.2.0 and v0.3.0.
- TMF664 is placed in v0.2.0 item 3 with permission to slip; everything else in v0.2.0 is fixed.

**Progress (2026-11-20, `main` cc995945; updated 2026-11-23, `main` 3837d995, and 2026-11-27, `main` 9022f3a6 then 4182d213).**

| v0.2.0 item | State |
|---|---|
| 1 Ledger hygiene | Merged, #20. |
| 2 NRF PATCH/DELETE; ADR-0570 audit | NRF merged, #21 (ADR-0574). Audit: NEF part merged, #22 (ADR-0575). The body-, record- and peer-derived URL sites listed in ADR-0575 *Disclosed* (NEF, AUSF, SMF, AMF, bss/provisioning, PCF) are deferred for future implementation. AUSF part merged, #54 (ADR-0603, d55cc7b0). SMF #57 (ADR-0604), AMF #56 (ADR-0605) and NEF part 2 #55 (ADR-0606) open, each test run in the main checkout with a revert check. bss/provisioning not yet audited; the PCF encodes (ADR-0549). Update 2026-11-23: NEF part 2 merged, #55 (ADR-0606, 9d50eead); SMF part merged, #57 (ADR-0604, 5d61375c); AMF #56 (ADR-0605) still open. bss/provisioning audited with no change needed: the SUPI is validated as `^imsi-[0-9]{5,15}$` before any URL is built (`bss/provisioning/src/tmf640_service.cpp:69`, `bss/provisioning/src/provisioning_store.cpp:111`), so it cannot carry `/`, `?`, `#` or `%`. Update 2026-11-27: AMF part merged, #56 (ADR-0605, 9119d75f). The PCF is the only site still deferred. |
| 3 TMF640 PATCH, DELETE, notifications | PATCH merged, #23 (ADR-0576); DELETE merged, #34 (ADR-0585); notifications merged, #35 (ADR-0586). TMF664 may slip to v0.3.0, as planned. |
| 4 SBI-03 causes | Merged: NRF #24 (ADR-0577), NEF AM policy #25 (ADR-0578), UDR #32, UDM #33, PCF #36, AMF #37, SMF #38, NWDAF/BSF #39, SMSF #41, NSSF #42, AUSF/MFAF/CHF #43, ADRF #44, DCCF #45, EIR #47, GMLC #49 (ADR-0583, 0584, 0587..0595, 0597, 0599). LMF #50 (ADR-0600) merged. NSACF needs no change. NEF part 2 merged, #52 (ADR-0601): 50 more NEF 404s carry their cause, the other 121 have none defined. UDM 502 for a UDR 503/429: #53 (ADR-0602) merged ea82f83f. Open: `invalidParams`; BSS services are an open question. Update 2026-11-23: `invalidParams` (TS 29.500 Table 5.2.7.2-1 NOTE 1) step 1 merged, #58 (ADR-0607, ba6519ad: sbi-core overload and builders); step 2 merged for the UDR, #60 (ADR-0609, b076fd2c, with the Subs To Notify route fix) and the SEPP, #62 (ADR-0610, 3837d995); step 2 open for UDSF #63 (ADR-0608), NRF #64 (ADR-0613), UDM #67 (ADR-0614) and SMF #72 (ADR-0621). The BSS question is answered (user, 2026-11-21, recorded in ADR-0612): TMF servers answer the TM Forum `Error`. BSS series: PR 0 merged, #59 (ADR-0611, 8469c313: TMF620/632/651/654 swaggers vendored); PR 1 merged, #61 (ADR-0612, fa0e5ac6: `libs/tmf-core`); PRs 2-6 open (#66 ADR-0615 provisioning, #65 ADR-0616 roaming-interconnect, #71 ADR-0618 balance-management, #69 ADR-0619 product-catalog, #70 ADR-0620 subscriber-management). The `parse_json_body` 422s without invalidParams stay deferred for future implementation (ADR-0607). Update 2026-11-27: step 2 merged for the UDSF #63 (ADR-0608, 899f4250), NRF #64 (ADR-0613, 4cb7a62e) and UDM #67 (ADR-0614, 20a898d0); BSS PR 3 merged, roaming-interconnect #65 (ADR-0616, 9022f3a6). Step 2 open: SMF #72 (ADR-0621), NEF #74 (ADR-0623), ADRF #75 (ADR-0624), NWDAF #76 (ADR-0625), PCF #78 (ADR-0626), AUSF #77 (ADR-0627), BSF #80 (ADR-0628), NSSF #79 (ADR-0629), CHF #81 (ADR-0630), SMSF #83 (ADR-0632), EIR #82 (ADR-0633), GMLC #84 (ADR-0634), AMF #85 (ADR-0635), LMF #86 (ADR-0636), MFAF #87 (ADR-0637), TSCTSF #88 (ADR-0638), AAnF #89 (ADR-0639). With these every NF that answers a NOTE 1 cause has step 2 merged or open; the DCCF, SCP and UPF need none (disclosed in ADR-0634, open PR #84). BSS PRs 2, 4, 5, 6 open (#66, #71, #69, #70); PR 7 waits for them. Later 2026-11-27 (`main` 4182d213): step 2 merged for the NEF #74 (ADR-0623), GMLC #84 (ADR-0634), AMF #85 (ADR-0635), LMF #86 (ADR-0636), MFAF #87 (ADR-0637), TSCTSF #88 (ADR-0638), AAnF #89 (ADR-0639); BSS PRs 2 and 5 merged (#66 ADR-0615, #69 ADR-0619). Step 2 still open: SMF #72 (ADR-0621), ADRF #75 (ADR-0624), NWDAF #76 (ADR-0625), PCF #78 (ADR-0626), AUSF #77 (ADR-0627), BSF #80 (ADR-0628), NSSF #79 (ADR-0629), CHF #81 (ADR-0630), SMSF #83 (ADR-0632), EIR #82 (ADR-0633). BSS PRs 4 and 6 open (#71, #70). |
| 5 Fuzz nightly; recorded UERANSIM run | Both merged: #26 (ADR-0579) and #27. |
| 6 Release PR | Open; it comes last. |

B10 has changed. There are now two self-hosted runners, the lab host and the laptop `mastermind-073-small`
(ADR-0580, ADR-0581, ADR-0582). Both still sit on the developer's own machines, so B10 itself stays open.
Update 2026-11-23 (user decisions 2026-11-22/23): `5gc-lab-host` (007, labels `5gc-lab` + `5gc-lab-small`) runs build, sanitize and lint; `mastermind-073-small` (073) carries only `5gc-lab-small` since 2026-11-23 and runs lint only, because ASan jobs there (6.9 GB RAM, Doris beside the tests) kept failing while spawned NFs took ~30 s to start (PRs #56, #58, #61, #60); the master's runner `5gc-lab-mastermindAI` carries only `5gc-master` and is fallback only (CI labels added 2026-11-21, removed 2026-11-22 after port contention with local tests). ADR-0617 (#68, db66244e) made the integration tests' readiness waits deadline-based, 3x under ASan and 5x under TSan. Build and sanitize jobs are therefore serial on one machine again; B10 stays open.
Update 2026-11-27: `mastermind-073-small` carries `5gc-lab` + `5gc-lab-small` again (`5gc-lab` re-added at the user's request; seen on the runner list 2026-11-27), so build and sanitize jobs run on 007 and 073 side by side again; the master is unchanged (`5gc-master` only, fallback). B10 stays open: both runners are still the developer's own machines.
B9 has changed in part: the libFuzzer targets now have a nightly workflow, but coverage is still not measured.

Update 2026-11-27, v0.3.0 item 1 (UPF downlink): started after the v0.2.0 batch. Tracing it found the
gap is upstream of the UPF: at PDU Session Establishment the SMF sent no N2 SM information and the
AMF sent no NGAP PDU Session Resource Setup Request (TS 23.502 4.3.2.2.1 steps 11-15), so the gNB
never received the N3 tunnel. The user approved three PRs in this order: SMF (ADR-0642, open: N2 SM
information, downlink PDR with UE IP and QFI), AMF (steps 12-15), UPF (userspace downlink
datapath first, user decision 2026-11-27). Item 1 is therefore larger than "kernel-side work" alone.

Update 2026-11-28, v0.3.0 item 1, AMF part: ADR-0643 (open PR, stacked on ADR-0642's). The AMF sends
NGAP PDU Session Resource Setup Request when the SMF supplies N2 SM information and forwards each
Response item to the SMF (TS 23.502 4.3.2.2.1 steps 12-15). An end-to-end test now shows the gNB's
downlink tunnel reaching the UPF's PFCP Session Modification. Remaining for item 1: the UPF
userspace downlink datapath (the third PR). The pfcp-core QFI IE was split out of ADR-0642's PR
into its own PR (#94) on the user's decision, because a PR may touch one area only.

Update 2026-11-29, v0.3.0 item 1, UPF part: ADR-0645 (open PR, stacked on the pfcp-core UE IP
Address decoder PR #97, itself on #94). The UPF reads downlink packets from its TUN device and
sends them to the gNB's tunnel as G-PDUs with the PDU Session Container. Item 1 is not closed by
it: the XDP uplink is still attached to the lab veth, so the end-to-end ping through a UERANSIM
UE needs an uplink receive path on the advertised N3 address first (a follow-up decision), and
whether the URR counts downlink octets is open for the user.

Update 2026-11-29, v0.3.0 item 1, UPF usage: the user decided the downlink is counted for
charging and approved the uplink receive path on the advertised N3 address. ADR-0646 (open PR,
stacked on the pfcp-core Volume Measurement PR #99, itself on #98) counts downlink octets in the
URR and reports Total, Uplink and Downlink Volume. The uplink receive path is the next PR.

Update 2026-11-29, v0.3.0 item 1, UPF uplink: ADR-0647 (open PR, stacked on #100) receives the
gNB's G-PDUs on the advertised N3 address, UDP 2152, and answers Echo Requests. Item 1 is still
not closed: the lab sets up no N6 route of the UE pool to `upf-tun0` and no NAT, which is a
`deploy/` change (next PR), and the end-to-end ping has not been run.

Update 2026-11-30 (`main` 344dea81). v0.2.0 items 2 and 4 are complete:

- SBI-03 step 2 merged for the SMF, ADRF, NWDAF, PCF, AUSF, BSF, NSSF, CHF, SMSF and EIR (#72,
  #75-#83).
- BSS PRs 4 and 6 merged (#71, #70).
- The PCF part of the ADR-0570 class merged (ADR-0641, #92), so no site is deferred any more.

Only item 6, the release PR, remains for v0.2.0.

Runners: all four self-hosted runners take CI (ADR-0644, #96). B10 stays open, because they are
still the developer's own machines.

v0.3.0 item 1:

- Merged: the SMF part (ADR-0642, #93) and the AMF part (ADR-0643, #95).
- Merged the same day: the UPF userspace downlink (ADR-0645, #98), the Volume Measurement IE (#99),
  downlink usage counting (ADR-0646, #100) and the userspace N3 uplink (ADR-0647, #101).
- Not done: the lab N6 route, IP forwarding and NAT for the end-to-end ping, and the ping itself.
- The architecture diagram and status docs were brought up to date in ADR-0648.

Update 2026-11-30 (user decision): v0.2.0 was cut from `main` with the UPF PRs #98-#101
and published for the media the same day (tag v0.2.0, #103). NWDAF analytics coverage becomes the v0.3.0 headline, ahead of the
items above. The NWDAF serves 3 of the 23 R19 analytics IDs. The first one added is
SLICE_LOAD_LEVEL (ADR-0649), because its NSACF input is already delivered. The next NWDAF-enabling
PR makes the AMF deliver its Namf_EventExposure notifications, which UE_MOBILITY and
UE_COMMUNICATION need.

Update 2026-11-30, v0.3.0 item 1, lab part: the UPF container's N6 route, IP forwarding and NAT
(ADR-0650, #105, merged). With the UPF PRs #98-#101 (merged, in v0.2.0) this is everything the end-to-end ping needs; the
ping is not run yet.

Update 2026-12-01, v0.3.0 NWDAF headline: the AMF now delivers its Namf_EventExposure notifications
(ADR-0651, open PR): registration state and NR location, the AMF input UE_MOBILITY needs (TS 23.288
Table 6.7.2.2-1). The NWDAF UE_MOBILITY analytic itself is the next PR, with its own procedure list.

Update 2026-12-02, v0.3.0 NWDAF headline: the AMF event delivery merged (ADR-0651, #107). The NWDAF
UE_MOBILITY analytic (ADR-0652, open PR) collects those location reports through the DCCF and
serves statistics for one SUPI, so the NWDAF serves 5 of the 23 R19 analytics IDs once it merges.

Update 2026-12-02, v0.3.0 NWDAF headline: NETWORK_PERFORMANCE (number of UEs per TA, ADR-0653,
open PR, stacked on ADR-0652's) is computed from the same AMF location reports. With both, the NWDAF
serves 6 of the 23 R19 analytics IDs. The same day the user approved three v0.3.0 tracks to run in
parallel: item 2 (SMF IPv6/IPv4v6), item 3 (paging and network-triggered service request) and item 5
(TS 28.552 UPF/SMF measurements).
Update 2026-12-02, v0.3.0 item 3: the AMF part of paging and the network triggered service request
(ADR-0656, open PR). An N1N2MessageTransfer for a CM-IDLE UE now gets 202 ATTEMPTING_TO_REACH_UE
and an NGAP Paging; the stored N1/N2 information goes out on the UE's Service Request, or the
consumer is notified UE_NOT_RESPONDING when T3513 expires. A2 stays open for the trigger: the UPF's
downlink buffering and the SMF's Data Notification handling (4.2.3.3 steps 1-2c) are not built,
and no end-to-end paging run has been done yet.
Update 2026-12-02, v0.3.0 item 2: the PFCP UE IP Address IE now carries IPv6 and IPv4v6 addresses
(ADR-0657, open PR, `libs/pfcp-core` only). The SMF sending it and the UPF's IPv6 datapath are the
next PRs; IPv6 user plane is still not usable.
Update 2026-12-02, v0.3.0 item 5: the UPF exports its TS 28.552 V19.9.0 N3 (5.4.1.1-5.4.1.4), N6
(5.4.2.1-5.4.2.2) and N4 (5.4.3.1.1) measurements from the datapath (ADR-0654, open PR); the SMF
already had 5.3.1.3-5.3.1.5 (ADR-0262). The first UPF throughput number is still to be measured.
Update 2026-12-02, v0.3.0 item 2, first slice: the SMF selects PDU session type IPv4, IPv6 or
IPv4v6 from the UE's request and the DNN's pools, allocates a /64 and sends the NAS PDU address
(ADR-0655, open PR). Router Advertisement, the PFCP IPv6 UE IP Address IE, the UPF IPv6 path and
`ipv6Addresses` in NF profiles are the next slices.

Update 2026-12-03, v0.3.0 fix: a UERANSIM run against v0.2.0 failed the PDU session because the N2 SM
transfers were not standard Aligned PER. The NGAP codec is now generated by the mouse07410 asn1c fork
(ADR-0659, open PR #116), checked against pycrate reference bytes.
Update 2026-12-03 (user decisions): all 23 R19 NWDAF analytics IDs ship in v0.3.0; the
radio/OAM-fed ones (QoS sustainability, user data congestion, E2E data volume transfer time,
signalling storm, QoS and policy assistance) from a simulated measurement source, disclosed as
simulated; WLAN_PERFORMANCE and RED_TRANS_EXP are deferred to v0.4.0 (they need non-3GPP access
and redundant transmission, neither built). Item 4 (LI CC-POI from the datapath) and TMF664 stay
in v0.3.0. The analytics run as parallel tracks across sessions. First UE_COMMUNICATION input:
the UPF's USER_DATA_USAGE_MEASURES (ADR-0661, open PR); the SMF and NWDAF parts follow.
Update 2026-12-03, v0.3.0 item 3: the SMF part of the downlink-data trigger (4.2.3.3 steps 2a-3c,
4.2.6 step 6a, the SMF answer in 4.2.3.2) is built (ADR-0660, open PR). A2 stays open: UPF buffering with the
Downlink Data Report, and the AMF's DEACTIVATED/ACTIVATING calls, are the remaining pieces, and no end-to-end paging run has been done.
Update 2026-12-03, NWDAF UE_COMMUNICATION, SMF part: Nsmf_EventExposure PDU_SES_EST/PDU_SES_REL
and the UPF_EVENT relay to the UPF (ADR-0662, open PR). The NWDAF analytic itself is the next PR.
Update 2026-12-04, v0.3.0 build: the onnxruntime source repository on GitHub answers 404, which
blocked cold-cache builds, including the Docker lab build for the UERANSIM load run. ADR-0663 serves
mastermindAI's vcpkg binary cache read-only over the tailnet to CI and the Docker lab builds.
Update 2026-12-04, v0.3.0 CI: the recurring asn1c cache race between the two mastermindAI runners
is fixed in the setup scripts (ADR-0664).
Update 2026-12-04: the E2E provisioning run found the SBI HTTP/2 server dropping connections under
concurrent streams (overlapping TLS reads). ADR-0667 fixes it for every NF and BSS service.

Update 2026-12-04, E2E CDR run: the 500-UE run found the UPF's XDP maps sized for 64 sessions, so
most sessions were never charged, and a double usage report per quota crossing. ADR-0669 fixes both.
Update 2026-12-04, E2E CDR run: the 1-UE traffic run on mastermind-007 logged CDR sequence gaps
that were not real losses (unflushed rows; out-of-order Updates from the SMF). ADR-0668 fixes both,
so the 10M-CDR run's gap check can be trusted.
Update 2026-12-04, v0.3.0 NWDAF headline, group C input: a SIMULATED OAM performance-data source
(`simulators/oam-pm`, ADR-0740, open PR) serves TS 28.550 measurement jobs and TS 28.532 file data
reporting with TS 28.552 NG-RAN throughput/air-interface delay and GTP delay values generated from
config, so the NWDAF can collect OAM data per TS 23.288 6.2.3.2. Its PM file is project-defined JSON,
not the TS 28.550 format. The NWDAF collector and the group C analytics (6.9, 6.8, 6.18, 6.22, 6.23)
are the next PRs; none of them is served yet.
Update 2026-12-04, v0.3.0 NWDAF headline, group C input: the NWDAF collects that simulated OAM data
per TS 23.288 6.2.3.2 into its `oam_pm` collection timeline (ADR-0741, open PR, stacked on ADR-0740).
The group C analytics that read it are next.
Update 2026-12-04 (later): the first group C analytic, QOS_SUSTAINABILITY statistics with RAN UE
throughput thresholds, reads that timeline (ADR-0742, open PR, stacked on ADR-0741).
Update 2026-12-04 (later still): USER_DATA_CONGESTION statistics, user plane, from the same
timeline (ADR-0743, open PR, stacked on ADR-0742).
Update 2026-12-04, E2E CDR run: Doris INSERT latency held the CHF's CDR writer lock and capped the
L2 run. ADR-0672 runs the batch INSERT outside that lock.
Update 2026-12-04, E2E CDR run: the CHF's SBI handler pool (one thread per core) capped the L2 run
at about 82 Updates/s with CPU to spare. ADR-0670 makes the pool size an operator setting.

Update 2026-12-05, release qualification: ADR-0744 adds a 10M-CDR UERANSIM end-to-end run with
100,000 provisioned subscribers to every release, from v0.3.0. The pre-v0.3.0 baseline reached
10,008,711 CDRs with 0 sequence gaps.
Update 2026-12-04, E2E CDR run: the run's catalog provisioning found the product catalog requiring a
`prodSpecCharValueUse.id` that TMF620 does not. ADR-0671 makes it optional.
Update 2026-12-04, v0.3.0 E2E: the first UERANSIM pilot (mastermind-007) found that the AMF never sent
Initial Context Setup, so no gNB UE context and no user plane. ADR-0665 sends the Registration
Accept in it, with KgNB.

Update 2026-12-05, CI throughput: ADR-0746 lets one machine run several CI jobs (the Test step
runs in a container on the job's own network), done before the v0.3.0 voice work at the user's
direction, so the voice PRs and the release train stop queueing behind each other.
Update 2026-12-05, voice (ADR-0745, maintainer-approved for v0.3.0): voice over an IMS PDU
session in two phases. Part 1 of phase 1, the PFCP SDF Filter IE and its IPFilterRule matcher, is
in libs/pfcp-core. The v0.3.0 tag waits for voice.
Voice part 2 (ADR-0745): the PCF returns the IMS voice PCC rule, from configuration.
Voice part 3 (ADR-0745): the SMF installs that rule -- second QoS flow, SDF PDRs, QER, URR and
charging per rating group. Left for phase 1: the UPF's SDF classification (its own PR).

Voice UPF part (ADR-0745): the UPF installs the SDF PDRs, counts and reports each SDF URR under its
own URR ID, puts the voice QFI on matched downlink G-PDUs and enforces the voice QER's gates (IPv4;
the voice QER's MBR is not enforced). Branch feat/upf-sdf-classification, on top of the SMF part.
Voice phase 2 (ADR-0745, 2026-12-06, open PR): per-call voice by network-requested PDU session modification, N5 AF session to PCF UpdateNotify to SMF/AMF/NGAP to N4. The UERANSIM patch it needs end to end is planned, not applied (maintainer decision pending).
Update 2026-12-06, voice phase 2 simulator (ADR-0747, open PR): UERANSIM patched in a public AGPL-3.0
fork so its gNB and UE take part in the network-requested PDU session modification; built, not yet
run against the core. Needed for phase 2 in the v0.3.0 qualification run.
Update 2026-12-06, voice end to end on mastermindAI: ADR-0749 (AMF: further PDU sessions while
registered; uplink NAS COUNT estimated from the received sequence number) found and fixed by the first
run with the patched UERANSIM (ADR-0747). Still open before the v0.3.0 qualification run: the SMF answers
the PDU Session Resource Modify Response with 500, so the voice QoS flow is not installed on the UPF.
Update 2026-12-06, ADR-0750: the SMF's 500 on PDU_RES_MOD_RSP is fixed by installing only the downlink
voice SDF PDR in the modification (user decision); uplink voice of such a call is charged on the session's
rating group until Traffic Endpoints (after v0.3.0).
Update 2026-12-06, v0.3.0 cut (user-approved): the voice release train passed CI (run 47619567437);
#139, #143, #142, #141, #144, #148, #149 and #146 merged, with `main` equal to the tested train
tree. Version 0.3.0 set in CMakeLists.txt and vcpkg.json, CHANGELOG section dated 2026-12-06. Not in
v0.3.0: the remaining R19 NWDAF analytics IDs, LI CC-POI and TMF664. The ADR-0744 qualification run
on mastermind-007 builds from the v0.3.0 tag.

Update 2026-12-06, CI throughput: ADR-0748 raises the self-hosted `build` and `lint` jobs to 8
compile jobs on runners with 28 GiB or more (mastermindAI), user-directed, to shorten the v0.3.0
voice train's CI turnaround. Not yet measured.

Update 2026-12-06, v0.3.1 cut (user-approved: "OK merge and tag"): the qualification run found that
v0.3.0's AMF registers one UE per gNB association. The fix (ADR-0666) merged as #152 after full CI
(run 47663692348); v0.3.1 = v0.3.0 + that fix + CI/docs changes (#147, #151). Its `nfs/` and `libs/`
equal the tree the running qualification run was built from. ADR-0752 and ADR-0753 wait for the
release after v0.3.1.

Update 2026-12-06, after the v0.3.0 tag: the qualification run found that the CHF consulted only an
offering's first price, so the voice kit's RG 2 price never rated. ADR-0752 (user-approved) makes
every price a candidate; it targets the release after v0.3.1, which stays equal to the tree the
qualification run measures.

Update 2026-12-06, after the v0.3.0 tag: the qualification run found that the SMF sent no
`pDUSessionChargingInformation` on N40, so DNN- and slice-scoped prices never matched. ADR-0753
(user-approved) sends pduSessionID, dnnId and S-NSSAI; it targets the release after v0.3.1.

Update 2026-12-07, after the v0.3.1 tag: the dead UEs of the qualification run were not a missing
Service Request (the v0.3.1 notes say so; corrected in a docs follow-up). The AMF ignored the
mobility registration update a UE sends after a radio link failure. ADR-0754 (user-approved)
handles it and adds the TAI list; it targets the release after v0.3.1, with ADR-0752 and ADR-0753.
User-plane re-activation on reconnect (TS 23.502 4.2.2.2.2 step 17, 4.2.3.2) is the next AMF item.
That item is ADR-0755 (user-approved 2026-12-07), stacked on ADR-0754 and for the same release. The
run's log showed UERANSIM recovering through a SERVICE REQUEST, so recovered UEs produce CDRs only
with both.

Update 2026-12-07: the v0.3.1 notes in `CHANGELOG.md` are corrected. They had said the AMF does not
implement Service Request; it does (ADR-0656). The dead UEs' causes, ADR-0754 (#159) and ADR-0755
(#161), are both merged on main after v0.3.1.

Update 2026-12-11 (user: "v0.3.2 after NWDAF"): the next release is v0.3.2, cut after NWDAF
UE_COMMUNICATION (ADR-0756, the third PR of the 2026-12-03 order) merges. It carries ADR-0752..0755
too. The first UE_COMMUNICATION implementation (2026-12-07) was lost uncommitted in a reboot and was
redone.

Update 2026-12-12 (user: "move to next phase build", v0.4.0 tracks B9, B11, A4 and small fixes
approved): B9 is ADR-0761 -- a nightly gcov/gcovr coverage leg of ci.yml, and PFCP and GTP-U
harnesses in the fuzz nightly. B11 (schema migrations, backup/restore) and A4 (a kind cluster with
two NSSF replicas) follow as their own PRs and ADRs.

Update 2026-12-12: B11 is ADR-0762, partly closed. Versioned migrations with a runner
(`scripts/db/migrate.py`) for the udr, adrf and charging stores, and a backup/restore procedure run
once and measured. Still open in B11: the other PostgreSQL stores, migrations at deployment start-up,
point-in-time recovery, scheduled backups, DR with a measured RPO/RTO, and rolling upgrades.

Update 2026-12-12: A4 step 1 is ADR-0763. The first Kubernetes run (kind, one node) had NRF ×1 and
NSSF ×2: both NSSF instances registered and were discovered, and the service held through a pod
kill (45/45 requests 200). The deleted instance stayed discoverable for 33.5 s, because the NSSF
sends no NFDeregister on SIGTERM. Still open in A4: datastore charts, NRF/AMF state externalised,
readiness probes, and a multi-node run.

Update 2026-12-13: ADR-0795 records network slice management (NSMF/NSSMF roles, TS 28.531/28.541/28.532) as its own pipeline track with a README status row; not in v0.3.x scope.
Update 2026-12-13: ADR-0793 (Proposed) records that the UPF reports cumulative usage where TS 29.244 5.2.2.3.1 and TS 32.255 5.2.1.2.1 want counts since the last report, with two options for the maintainer. It decides the SMF queue-full recovery design (ADR-0791, held).
Update 2026-12-13: the ADR-0757 follow-up continues with the SMF, ADR-0788 (NRF lifecycle only). The SMF's Downlink Data Report thread moves to a joined queue separately (ADR-0789); the CHF's threads are ADR-0786.
Update 2026-12-13: ADR-0787 -- the NRF's heartbeat-expiry sweeper is stopped and joined at exit (ADR-0757 follow-up); its interval becomes the `heartbeat_sweep_interval_seconds` key.
Update 2026-12-13: the ADR-0757 follow-up continues with the AMF, ADR-0785. This is the last NF of the fifth agreed batch (SCP, UPF, AMF); the CHF and SMF follow with their other threads.
Update 2026-12-13: the ADR-0757 follow-up continues with the UPF, ADR-0784. The fifth agreed batch is SCP, UPF and AMF; the CHF and SMF follow with their other threads.
Update 2026-12-13: the ADR-0757 follow-up continues with the SCP, ADR-0783. The fifth agreed batch is SCP, UPF and AMF; the CHF and SMF follow with their other threads.
Update 2026-12-13: the ADR-0757 follow-up continues with the AAnF, ADR-0780. The fourth agreed batch is AAnF, MFAF and NWDAF; the SCP, UPF and AMF follow as the fifth.
Update 2026-12-13: test infrastructure, ADR-0779 -- `SpawnedProcess` teardown bounded (SIGTERM, 10 s
scaled, SIGKILL, test failure), so an ADR-0757-series shutdown regression fails CI instead of
hanging it.
Update 2026-12-13: ADR-0792 -- the LI MDF2/MDF3 keepalive wait ends on shutdown; found by ADR-0779's bounded teardown in CI run 49101580397, which #193 needs before it can merge.
Update 2026-12-13: the ADR-0757 follow-up continues with the ADRF, ADR-0774. Next in this batch: DCCF, GMLC, LMF, TSCTSF.
Update 2026-12-13: the ADR-0757 follow-up continues with the TSCTSF, ADR-0778. This is the last NF of the third agreed batch (ADRF, DCCF, GMLC, LMF, TSCTSF).
Update 2026-12-13: the ADR-0757 follow-up continues with the LMF, ADR-0777. Next in this batch: TSCTSF.
Update 2026-12-13: the ADR-0757 follow-up continues with the GMLC, ADR-0776. Next in this batch: LMF, TSCTSF.
Update 2026-12-13: the ADR-0757 follow-up continues with the DCCF, ADR-0775. Next in this batch: GMLC, LMF, TSCTSF (the ADRF is ADR-0774).
Update 2026-12-13: the ADR-0757 follow-up continues with the UDSF, ADR-0773. This is the last NF of the second agreed batch (UDM, NSACF, SMSF, NEF, UDSF).
Update 2026-12-13: the ADR-0757 follow-up continues with the NEF, ADR-0772. Next in the agreed order: UDSF.
Update 2026-12-13: the ADR-0757 follow-up continues with the SMSF, ADR-0771. Next in the agreed order: NEF, UDSF, one PR each.
Update 2026-12-13: the ADR-0757 follow-up continues with the NSACF, ADR-0770. Next in the agreed order: SMSF, NEF, UDSF, one PR each.
Update 2026-12-13: the ADR-0757 follow-up continues with the UDM, ADR-0769. Next in the agreed order: NSACF, SMSF, NEF, UDSF, one PR each.
Update 2026-12-13: the ADR-0757 follow-up continues with the PCF, ADR-0768. This is the last NF of the agreed order (NSSF, BSF, EIR, AUSF, PCF); 19 NFs remain.
Update 2026-12-13: the ADR-0757 follow-up continues with the AUSF, ADR-0767. Next in the agreed order: PCF.
Update 2026-12-13: the ADR-0757 follow-up continues with the 5G-EIR, ADR-0766. Next in the agreed order: AUSF, PCF, one PR each.
Update 2026-12-13: the ADR-0757 follow-up continues with the BSF, ADR-0765. Next in the agreed order: EIR, AUSF, PCF, one PR each.
Update 2026-12-13: the ADR-0757 follow-up (each NF's NRF lifecycle thread joined at exit, one NF
per PR) starts with the NSSF, ADR-0764. Next in the agreed order: BSF, EIR, AUSF, PCF.

Update 2026-12-14: ADR-0799 moves 57 integration-test readiness waits onto the ADR-0617 scaled deadline (start-up flake "never became reachable").
Update 2026-12-13: ADR-0797, first Ambient IoT step: the NRF discovers AIOTFs by `aiot-area-ids` (JSON array per TS 29.501 5.3.13; an AIOTF must serve all listed areas). `aiot-device-id` (ADM) is the next NRF step.
Update 2026-12-14: ADR-0794 (Proposed) is CAPIF PR 1 of 3 (ADR-0544 track): the CAPIF core function with API Provider Management and API Invoker Management.
Update 2026-12-14: ADR-0800, the UDR's stores share one bounded PostgreSQL pool (start-up-flake fix 2; fix 1 is ADR-0799).
Update 2026-12-14: ADR-0793 option B stage 1 (UPF and SMF report and forward usage since the last report, behind `usage_reporting_mode`, default cumulative), ADR-0803, open PR. Stage 2 (CHF settles on the sum of intervals) is next; the switch is flipped only with it.
Update 2026-12-14: ADR-0793 option B stage 2 is ADR-0804 (CHF `usage_settlement_mode`, default
`release_figure`; `sum_of_intervals` pairs with the SMF/UPF `since_last_report` of ADR-0803, PR #223).
Both switches stay on their defaults until a TESTMASTER run with both flipped shows CDR octets = UPF
octets and the settled sum matching. Gy CCR-T and CAP settlement were checked and left unchanged.
Update 2026-12-14: ADR-0798, first UAS step: the NEF relays UUAA to the USS over `Naf_Authentication` (TS29255 now generated) and the USS's notifications back to the consumer; a USS test double serves `Naf_Authentication` in tests. Next: the UAE server (TS29257), then AMF and UDM UAV fields.
Update 2026-12-13: the ADR-0757 follow-up continues with the MFAF, ADR-0781. The fourth agreed batch is AANF, MFAF and NWDAF; the SCP, UPF and AMF follow as the fifth.
Update 2026-12-13: the ADR-0757 follow-up continues with the NWDAF, ADR-0782 (the last of the fourth batch: AAnF, MFAF, NWDAF). The SCP, UPF and AMF follow in ADR-0783..0785; the CHF and SMF with their other threads (ADR-0786, ADR-0788).
Update 2026-12-13: ADR-0786 -- the CHF's NRF lifecycle, catalog snapshot refresh and CDR retention threads are stopped and joined at exit (ADR-0757 follow-up), keeping the ADR-0353 flush order.
Update 2026-12-13: ADR-0789 -- the SMF's Downlink Data Report thread (its other detached thread, found in the ADR-0757 follow-up) becomes a bounded queue joined at exit.
Update 2026-12-18: ADR-0808 -- balance management serves its SBI on the sbi-core worker pool instead of one thread; the v0.3.3 qualification calibration (90.6 CDR/s at 250 UEs, 72.7 at 350) pointed at it. Ships after v0.3.3; the v0.3.3 run keeps 8c6da321.
Update 2026-12-19: ADR-0816 -- CI lint checks that the R19 completeness register matches the code (it had drifted 8 files: 305 listed unused, 297 actually).
Update 2026-12-19: ADR-0815 -- product catalog, subscriber management and roaming interconnect also serve their SBI on the sbi-core worker pool (the three ADR-0808 left on one thread); no gain measured. Ships after v0.3.3; the v0.3.3 main run (250 UEs) keeps 8c6da321.
Update 2026-12-19: ADR-0821 -- CI hardening from the OpenSSF Scorecard findings: read-only workflow tokens, pinned actions and service images, CodeQL as a workflow.
Update 2026-12-19: IMS and VoNR are the user's top priority, with SMS, Diameter Ro and 2G/3G calls in the same scope. ADR-0818 is the first step: the AMF's IMS voice over PS indication and the SMF's P-CSCF address delivery, both off by default until a P-CSCF exists. The project's own SIP CSCFs are now in scope (ADR-0545).
Update 2026-12-14: outside the A/B items, the IMS track (ADR-0545) starts with ADR-0796: HSS
increment 1, a new NF `nfs/hss` serving the five TS 29.563 UDM-HSS interworking services and
registering `hssInfo` with the NRF. Disclosed: subscriber data seeded from config into memory (one
replica, not persisted), no S6a/Diameter, EE monitoring refused 501, the UDM does not call the HSS
yet. TS 29.562 (Nhss_ims*) and the other IMS functions stay in pipeline.
Update 2026-12-19: IMS continues with ADR-0819: the HSS serves the CSCFs over TS 29.562 (Nhss_imsUECM,
Nhss_imsUEAU, Nhss_imsSDM). Disclosed: registration state in memory, IMS AKA only, no wildcarded or
service identities, and no CSCF calls it yet. The CSCFs are next.
Update 2026-12-19: ADR-0820 -- the README carries twelve maturity badges, each linked to its proof; CI checks their counts.
Update 2026-12-19: ADR-0822 -- NFs no longer wait up to 2 s for their metrics endpoint at exit, which was most of the time of every test that starts NFs.
Update 2026-12-20: ADR-0829 -- CDRs written while Doris is away are kept and stored later; before, they were lost until the CHF was restarted.
Update 2026-12-20: ADR-0827 -- the AMF survives losing its Valkey connection; found on the v0.3.3 main run.
Update 2026-12-20: ADR-0828 -- NFs open their PostgreSQL connections again after a database restart; found on the v0.3.3 main run.
Update 2026-12-20: ADR-0826 -- a session the CHF grants nothing to keeps being reported; found on the v0.3.3 main run, where it left 193 sessions without charging records after a database outage.
Update 2026-12-20: ADR-0830 -- the operator can block a subscriber without balance (`no_quota_action`); allowing stays the default.
Update 2026-12-20: ADR-0823 -- the SIP layer for the IMS track (outside the A/B items): `libs/ims-sip` on reSIProcate, the base of the P-, I- and S-CSCF. No CSCF yet.
Update 2026-12-20: ADR-0833 -- policy counters follow each subscriber's spending, so the CHF notifies the PCF over N28 by itself. First of the N1 to N100 steps the user approved today.
Update 2026-12-20: ADR-0834 -- a register of every reference point from N0 to N100, checked in CI: 30 of 84 built on both sides, 19 on one side, 35 in the pipeline.

Update 2026-12-20: ADR-0824 -- S-CSCF increment 1, a new NF `nfs/scscf`: IMS AKA registration,
re-registration and deregistration against the HSS. Calls, the reg event package, the I-CSCF and the
P-CSCF follow.

Update 2026-12-20: ADR-0825 -- I-CSCF, a new NF `nfs/icscf`: routes registrations and incoming calls
to the S-CSCF the HSS names or the I-CSCF selects. The P-CSCF is next.
Update 2026-12-20: ADR-0836 -- qualification runs test IMS, 4G, 3G and 2G calls and SMS from the first release that contains them. Requirement only.
Update 2026-12-20: ADR-0837 -- the UPF removes a single service data flow and reports its final usage, first of three parts that end a voice QoS flow with its call.

Update 2026-12-20: ADR-0837, second part -- the SMF ends the flow of a removed PCC rule at the UPF, the UE and the radio and charges its last usage.

Update 2026-12-20: ADR-0837, third part -- the PCF changes and removes a call's PCC rules with its AF session. The P-CSCF's N5 client is next.

Update 2026-12-20: ADR-0831 -- P-CSCF, a new NF `nfs/pcscf`: registration and deregistration of phones
with IMS AKA and IPsec. With it a phone registers through all three CSCFs against the HSS. Calls and
the registration-state subscription follow.

Update 2026-12-20: ADR-0832 -- the S-CSCF reports registration state to the phone and its P-CSCF (reg
event package). The P-CSCF's own subscription follows.
Update 2026-12-20: ADR-0835 -- phones call each other through the P-CSCF and S-CSCF: ringing, answer, hang-up, cancel and release by the network, tested with test phones. Voice QoS (N5) and call charging are next.
Update 2026-12-20: ADR-0837 -- the UPF removes a single service data flow and reports its final usage, first of three parts that end a voice QoS flow with its call.

Update 2026-12-20: ADR-0837, second part -- the SMF ends the flow of a removed PCC rule at the UPF, the UE and the radio and charges its last usage.

Update 2026-12-20: ADR-0837, third part -- the PCF changes and removes a call's PCC rules with its AF session. The P-CSCF's N5 client is next.
Update 2026-12-21: ADR-0838 -- the P-CSCF asks the PCF for the QoS of each call over N5 and releases a call that loses it: step 2 of voice (QoS for calls). Next: voice charging (step 3).

Update 2026-12-21: ADR-0840 (voice step 4b, first part): the S-CSCF runs initial filter criteria and routes over ISC to application servers, with the default handling of TS 24.229. The IMS-GWF that sends Diameter Ro is the second part; the user decided it reports Node-Functionality AS (6), since TS 32.299 7.2.113 has no IMS-GWF value. Not in the v0.3.3 TESTMASTER run.

Update 2026-12-21: ADR-0841 (voice step 4b, second part): the IMS-GWF, a new NF, charges IMS calls online over Diameter Ro towards the CHF as a SIP AS on ISC (SCUR: CCR-I at the INVITE, CCR-U before the grant runs out, CCR-T at the end; 403 when there are no units; BYE with Reason 403 when they are used up), with Node-Functionality AS (6) as the user decided. Its RoClient is tested against the real CHF. It is not yet in the lab call path: the SMF already charges voice on rating group 2 over Nchf (ADR-0806), so an IMS-GWF on the same rating group would charge each call twice; the user is asked which way to go. v0.3.0 still waits for voice (steps 5 to 8 remain).

Update 2026-12-21: the user chose option (a): the IMS-GWF charges on rating group 12 of its own; the lab's shared iFC set 1 sends originating calls through it (SESSION_TERMINATED), and the voice seed prices RG 12 per minute scoped to Ro. A call carries two charges, RG 2 (bearer) and RG 12 (minutes), priced separately. The user approved merging #280, #281, #282 and #283; #280 and #281 are merged.
Update 2026-12-21: ADR-0839 (voice step 4a, Diameter Ro at the CHF): CC-Time units, IMS-Information into the CDR, settlement on all reported usage (also fixes Gy), MSCC 4012 on no balance, and a fix for a CHF abort on every time grant (affects per-minute voice on Nchf too). The IMS node that sends Ro (IMS-GWF, step 4b) is next. Not in the v0.3.3 TESTMASTER run.
Update 2026-12-21: ADR-0839 (voice step 4a, Diameter Ro at the CHF): CC-Time units, IMS-Information into the CDR, settlement on all reported usage (also fixes Gy), MSCC 4012 on no balance, and a fix for a CHF abort on every time grant (affects per-minute voice on Nchf too). The IMS node that sends Ro (IMS-GWF, step 4b) is next. Not in the v0.3.3 TESTMASTER run.
Update 2026-12-18: per-minute voice bundles (user-approved 2026-12-14, option b): UPF duration measurement and SMF usedUnitContainer.time, ADR-0806, open PR stacked on #223 (ADR-0803). Not in the v0.3.3 TESTMASTER run (8c6da321); targets the next release run.

Update 2026-12-21: ADR-0806 (voice step 3, per-minute charging) rebuilt on main as feat/voice-duration, replacing #232: duration measurement in the UPF and usedUnitContainer.time from the SMF, now also for a call whose flow ends before its session (ADR-0837) and with the no-grant re-arm of ADR-0826. Not in the v0.3.3 TESTMASTER run; targets the next release run.

Update 2026-12-22: ADR-0842 (SMS, step 5, first of three PRs: UDM, SMSF, SMSC; user-chosen order, SMSC queue in PostgreSQL): the UDM resolves a GPSI in SendRoutingInfoForSM and notifies UE_REACHABILITY_FOR_SMS / UE_MEMORY_AVAILABLE_FOR_SMS to the SMS-GMSC. Not in the v0.3.3 TESTMASTER run; SMS joins the first run of a release that contains it (ADR-0836).

Update 2026-12-22: ADR-0842 merged (#285). ADR-0843 (SMS, step 5a-2): the SMSF sends MO SMS to the SMS-IWMSC over Niwmsc_SMService_MoForwardSm and returns the SC's report (or the TS 23.540 table 5.3.2-2 RP-ERROR) to the phone; with no SMS-IWMSC, the RP-ERROR of before. The SMSC NF (step 5a-1) follows. Not in the v0.3.3 TESTMASTER run.

Update 2026-12-22: ADR-0843 merged (#286). ADR-0844 (SMS, step 5a-1): the SMSC, a new NF, stores each SMS in PostgreSQL and delivers it through the UDM and the SMSF, with the UDM's alert for an absent phone. Next for SMS: the SMSF registers at the UDM (N21; until then a recipient counts as absent), then SMS charging (N46), SMS over IMS, and SMS traffic for the qualification run (ADR-0836). Not in the v0.3.3 TESTMASTER run.

Update 2026-12-22: ADR-0845 (SMS, step 5, N21): the SMSF registers at the UDM when the AMF activates SMS for a phone and checks the SMS subscription, so the SMSC finds a recipient by itself. Follow-ups: onboarding writes the SMS subscription data, the AMF calls Deactivate, the UDM notifies subscription changes. Next for SMS: charging (N46), SMS over IMS, SMS traffic for the qualification run (ADR-0836). Not in the v0.3.3 TESTMASTER run.

Update 2026-12-22: ADR-0846: the UPF enforces the uplink and downlink Session-AMBR in its userspace paths. Needed for the throttling test (1, 10 and 100 Mbps) of the next TESTMASTER run (user, 2026-12-22). Not in the v0.3.3 run.

Update 2026-12-22: ADR-0847: every reference point is configured on the operator screens at each of its nodes (user, 2026-12-22, mandatory for each further point); 29 of 31 built points are ready.

Update 2026-12-22: ADR-0848 (SMS, step 5, N46): the SMSF charges each SMS at the CHF, reserved first and paid when delivered; the CHF handles one-time events. Next for SMS: SMS over IMS, onboarding of the SMS subscription, SMS traffic for the qualification run (ADR-0836). Not in the v0.3.3 TESTMASTER run.

Update 2026-12-23: ADR-0849: the final CDR and the postpaid bill carry what a session cost, not what was reserved for it. The records of the v0.3.3 TESTMASTER run predate this. The user asked on 2026-12-23 for the next release as soon as possible.

Update 2026-12-23: the user decided to release v0.4.0 now, with ADR-0849, and to publish it before its qualification run (100,000 subscribers, 30 million CDRs, ADR-0836) finishes. v0.4.0 therefore also carries the voice and SMS work; the operability items not done yet move to a later release.

Update 2026-12-23: ADR-0850: the CHF rates each customer from the products they bought and bills postpaid customers without a balance. The user decided on 2026-12-23 that v0.4.0 waits for this and for as many other fixes as possible, and is then the release that the 100,000-subscriber, 30M-CDR run tests.

Update 2026-12-23: ADR-0851: the SMF tells the CHF the serving and home network, the radio type and the UPF of a session.

Update 2026-12-23: ADR-0852 to ADR-0855: onboarding stores the SMS subscription, the final CDR carries its details, N6 and the HSS are on the operator screens, and throttled bundles have three speeds.

Update 2026-12-23: ADR-0858: ending a charging session no longer waits for Doris; goes into v0.4.0.

Update 2026-12-23: ADR-0859 (SMF N4 settings) and ADR-0860 (priority order of 26 gaps); after v0.4.0.

Update 2026-12-23 (user decision): v0.4.0 waits until all gaps of ADR-0860 are closed. ADR-0861 (CDR journal) goes into it. ADR-0862 (SMS charging without stranded money) too. ADR-0863 (UPF buffering for idle phones) too. ADR-0864 (SNOW 3G, gap SEC-01) too, on the user's later request. ADR-0865 (paging for downlink data, closes NET-03) and ADR-0866 (N3 receive buffer) too. ADR-0867 (one amount per session, closes BSS-02 and BSS-01) too. ADR-0868 (NRF notifications follow the subscription, closes SBI-01) too. ADR-0869 (SMF discovery by slice, first step of SLI-01) too. ADR-0870 (the AMF chooses the SMF, second step of SLI-01) too. ADR-0871 (slices at registration, third step of SLI-01) too. ADR-0872 (choice of the UPF, closes SLI-02) too. ADR-0873 (state over a restart, closes OPS-02) too.

Update 2026-12-24: ADR-0874 (installation, upgrade and rollback of the lab, gap OPS-01) goes into v0.4.0; a second person still has to repeat it.

Update 2026-12-24: ADR-0875 (certificates and token keys change without a restart, gap SEC-02) goes into v0.4.0.

Update 2026-12-24: ADR-0876 (orders change, suspend and end a customer, gap BSS-05) goes into v0.4.0.

Update 2026-12-24: ADR-0877 (the AMF handles UEs at the same time) goes into v0.4.0.

Update 2026-12-24: ADR-0878 (N9 and local breakout, gap SLI-03) goes into v0.4.0.

Update 2026-12-24: ADR-0879 (bit rates per flow, gap QOS-01) goes into v0.4.0.

Update 2026-12-24: ADR-0880 (repeated charging requests) goes into v0.4.0.

Update 2026-12-24: ADR-0881 (IPv6 and IPv4v6 sessions, gap IPV-01) goes into v0.4.0.

Update 2026-12-24: ADR-0882 (handover with traffic, gap MOB-01) goes into v0.4.0.

Update 2026-12-24: ADR-0883 (traffic influence and the SCP, gap SBI-02) goes into v0.4.0.

Update 2026-12-24: ADR-0884 (phones on Wi-Fi through an N3IWF, gap NWA-01) goes into v0.4.0.

Update 2026-12-24: ADR-0885 (charging records become a model and a policy, gap ADV-01) goes into v0.4.0.

Update 2026-12-24: ADR-0886 (the AMF serves a TNGF) and ADR-0887 (our own N3IWF and TNGF, decided by the user) go into v0.4.0.

Update 2026-12-24: ADR-0888 (a second CHF takes over, gap OPS-03) goes into v0.4.0.

Update 2026-12-25: ADR-0889 (charging answers do not wait for Doris; first part of the comparison with free5GC, gap PERF-01) goes into v0.4.0.
Update 2026-12-25: ADR-0890 (paid voice and SMS with other vendors' phones, each service at its own price, gap ADV-02) goes into v0.4.0.
Update 2026-12-25: ADR-0891 (no data beyond the granted amount, a rule of the user) goes into v0.4.0.
Update 2026-12-25: gap NWA-02 is closed: a phone on simulated trusted Wi-Fi works through our own TNGF (ADR-0886, ADR-0887).
Update 2026-12-25: ADR-0892 (one charging record for each service, bulk loading, decided by the user) goes into v0.4.0.
Update 2026-12-25: ADR-0856 and ADR-0857 (traffic, customers, checks and plan of the v0.4.0 run) and `scripts/lab/carry_settings.py` go into v0.4.0.
Update 2026-12-25: ADR-0893 (the SMF works with Open5GS's UPF, core and UPF on two machines) goes into v0.4.0; the run on two hosts is open.
Update 2026-12-25: ADR-0894 (the AMF asks the 5G-EIR about a phone, N17) goes into v0.4.0.
Update 2026-12-25: ADR-0895 (the AMF tells the CHF about registrations, N41 and N42) goes into v0.4.0.
Update 2026-12-25: ADR-0896 (the AMF registers at the UDM, network-initiated deregistration, N8) goes into v0.4.0.
Update 2026-12-25: ADR-0897 (API calls through the NEF are charged at the CHF, N44) goes into v0.4.0.
Update 2026-12-25: ADR-0898 (the NEF asks the NSACF how full a slice is, N82) goes into v0.4.0.
Update 2026-12-25: ADR-0899 (the NEF asks the AMFs how many UEs are in an area, N51) goes into v0.4.0.
Update 2026-12-25: ADR-0900 (the NSSF avoids a full slice, N34) goes into v0.4.0.
Update 2026-12-25: ADR-0901 (PDU session status for applications, N29) goes into v0.4.0.
Update 2026-12-25: ADR-0902 (the TSCTSF finds its UDM and BSF at the NRF, N96) goes into v0.4.0.
Update 2026-12-26: ADR-0903 (a phone that comes from another AMF keeps its registration and its sessions, N14) goes into v0.4.0.
Update 2026-12-26: ADR-0904 (IMS calls can be charged over Nchf, N45) goes into v0.4.0.
Update 2026-12-26: ADR-0905 (a phone survives the loss of its AMF if it comes back with a registration update, N18) goes into v0.4.0.
Update 2026-12-26: ADR-0906 (a phone signs in to the operator's own application with its AKMA key, N62) goes into v0.4.0.
Update 2026-12-26: ADR-0907 (slices with an authentication by their owner, N58 and N59) goes into v0.4.0.
Update 2026-12-26: ADR-0908 (a phone logs in at the AAA server of its company, N83; EAP-AKA' over the air; a packet that nobody paid for) goes into v0.4.0.
Update 2026-12-26: ADR-0909 (the UCMF, N55, N56, N57) goes into v0.4.0.
Update 2026-12-26: ADR-0910 (public warnings, N50) goes into v0.4.0.
Update 2026-12-26: ADR-0911 (GBA bootstrapping function, N65 to N68) goes into v0.4.0.
Update 2026-12-26: ADR-0912 (Wi-Fi with the SIM: NSWOF, N60) goes into v0.4.0.
Update 2026-12-26: ADR-0913 (a phone gets the server near it, N88) goes into v0.4.0.
Update 2026-12-26: ADR-0914 (one slice limit for several NSACFs and for roamers, N99 and N97) goes into v0.4.0.
Update 2026-12-26: ADR-0915 (the NRFs of two networks work together, N27) goes into v0.4.0.
Update 2026-12-26: ADR-0916 (the NSSFs of two networks work together, N31) goes into v0.4.0.
Update 2026-12-26: ADR-0917 (N43, the PCF of a session and the PCF of its UE) goes into v0.4.0.
Update 2026-12-26: ADR-0918 (N24, the PCFs of two networks) goes into v0.4.0.
Update 2026-12-26: ADR-0919 (visitors are charged by their home network, N47) goes into v0.4.0.
Update 2026-12-26: ADR-0920 (data channel events, N71, N91 and N92) goes into v0.4.0.
Update 2026-12-26: ADR-0921 (network time over the radio, N89) goes into v0.4.0.
Update 2026-12-27: ADR-0922 (sessions between two SMFs, N16 and N16a) goes into v0.4.0.
Update 2026-12-27: ADR-0923 (the I-SMF changes with the phone's area, N38) goes into v0.4.0.
Update 2026-12-27: ADR-0924 (local offloading by an I-SMF, N88a) goes into v0.4.0.
Update 2026-12-27: ADR-0925 (the DCSF and the users' data channel rights at the HSS, N72) goes into v0.4.0.
Update 2026-12-27: ADR-0926 (the MMSC and MMS charging, N100) goes into v0.4.0.
Update 2026-12-27: ADR-0927 (the EES and its charging, N49) goes into v0.4.0.
Update 2026-12-27: ADR-0928 (the 5G DDNMF and its charging, N48) goes into v0.4.0.
Update 2026-12-27: ADR-0929 (5G VN groups with N19) goes into v0.4.0.
Update 2026-12-27: ADR-0930 (N26 between the AMF and an MME) goes into v0.4.0.
Update 2026-12-27: the run on two hosts (ADR-0893) passed with Open5GS's UPF and with ours; NET-01 and NET-02 are closed. PERF-01 is the last open gap.
Update 2026-12-27: ADR-0931 (the NSSF names the target AMF set and reads TAI ranges, after an outside review) goes into v0.4.0.
Update 2026-12-27: ADR-0932 (the AMF tells the NSSF its slices per tracking area) goes into v0.4.0.
Update 2026-12-27: ADR-0933 (registration with AMF re-allocation) goes into v0.4.0.
Update 2026-12-27: ADR-0934 (slices for visitors, restricted slices, NSSRG and NSAG at the NSSF) goes into v0.4.0.
Update 2026-12-27: ADR-0935 (slice subnets of the core over a management interface) goes into v0.4.0.
Update 2026-12-27: ADR-0936 (network slices ordered as a TMF640 service) goes into v0.4.0.
Update 2026-12-27 (user): the 30 million CDR run comes first, on the commit of main that becomes v0.4.0; the tag and the release after it.
Update 2026-12-27 (user): the run of v0.4.0 includes the analytics pipeline of ADR-0885 (`scripts/e2e-voice/RUN.md`).
Update 2026-12-27 (user): v0.5.0: the missing NWDAF analytics, and an end-to-end run with 1,000,000 customers, 50,000,000 CDRs and the NWDAF
pipeline. The machine and the rate for it are not decided: at 97 to 167 CDRs a second it takes 3.5 to 6 days.
Update 2026-12-27, the v0.3.3 run looked at again before its data goes: 193 of 545 sessions lack their last CDR (28,984,817,060 of
2,930,575,140,780 octets, 0.99 %), from an outage of the datastores on 2026-12-20, and 5,225 of 32,736,507 reservations are more than the CDRs with
a cost. The counter for missing CDRs said 0, because it cannot see a missing last one. v0.3.3 kept CDRs in memory only while Doris was away (now on
disk, ADR-0861) and did a repeated request again after a short wait (now never, ADR-0880). The v0.4.0 run provokes both faults in the pilot and
compares every session (`scripts/e2e-voice/RUN.md`).
Update 2026-12-28: ADR-0947 (the default speed limit of a session is a setting of the PCF) goes into v0.4.0. The comparison with free5GC v4.3.0 is complete
(ADR-0889), so PERF-01, the last open gap of ADR-0860, is closed. What is left before the tag is the run on TESTMASTER.
Update 2026-12-27: `carry_settings.py` names each new setting with a port (found by the set-up of the v0.4.0 run, whose machine uses other ports).
Update 2026-12-28: ADR-0948 (the NWDAF stops in seconds although a peer or a query does not answer; found by the set-up of the run on TESTMASTER, whose build does not have it) goes into v0.4.0.
Update 2026-12-28: ADR-0949 (each service of a session has its own final charging record) goes into v0.4.0.
Update 2026-12-28: ADR-0950 (what is left of a grant is not counted as spent) goes into v0.4.0.
Update 2026-12-28: ADR-0951 (the UPF sends its reports to the address of the CP F-SEID) goes into v0.4.0.
Update 2026-12-28: ADR-0952 (the UDR's test subscribers are a setting) goes into v0.4.0.
Update 2026-12-28: ADR-0953 (a policy update during the set-up of a session waits and is applied) goes into v0.4.0.
Update 2026-12-28: ADR-0954 (background work goes on after a store restarted) goes into v0.4.0.
Update 2026-12-28: ADR-0955 (a charging session that nobody ends is closed and its money given back) goes into v0.4.0.
Update 2026-12-28: ADR-0956 (a store connection that was idle is opened again before its next use) goes into v0.4.0.
Update 2026-12-28: ADR-0957 (Valkey forgets an ended charging session after an hour) goes into v0.4.0.
Update 2026-12-28: ADR-0958 (a reservation that no session counts is given back) goes into v0.4.0.
Update 2026-12-28: ADR-0959 (a PDU session gives its place in the slice back when it ends) goes into v0.4.0.
Update 2026-12-28: ADR-0960 (phones that leave without a connection are deregistered; one that comes back with its 5G-GUTI is asked for its SUCI) goes into v0.4.0.
Update 2026-12-28: ADR-0961 (the CDR journal is on disk every second whatever the Doris interval is) goes into v0.4.0.
Update 2026-12-28: ADR-0962 (a PDU session release is repeated until the SMF answers; a session set up anew replaces the old one) goes into v0.4.0.
Update 2026-12-28: ADR-0963 (the SMF repeats the opening and closing of charging sessions until the CHF answers) goes into v0.4.0.
Update 2026-12-29: ADR-0964 (the UPF starts a new flow, its counter and its gate together) goes into v0.4.0.
Update 2026-12-29: ADR-0966 (every diagram shows v0.4.0 and has the release in its file name) goes into v0.4.0.
Update 2026-12-29: ADR-0967 (every product of the README is tested in every run; the v0.4.0 run has 2 million CDRs) goes into v0.4.0.
Update 2026-12-29: ADR-0968 (slice prices, enterprise shared bundles, the test of each release) goes into v0.4.0.
Update 2026-12-29: ADR-0969 (plan of the v0.5.0 test, documents only) goes into v0.4.0.
Update 2026-12-29: ADR-0970 (a data grant is at most 512 MB) goes into v0.4.0.
Update 2026-12-29: ADR-0982 (ctest finds every test) goes into v0.4.0.
Update 2026-12-30: ADR-0992 (short README with an index) goes into v0.5.0.
Update 2026-12-29: ADR-0971 (drones are authenticated by their USS) goes into v0.5.0.
Update 2026-12-29: ADR-0972 (the UAE server for drones, 2 of 8 APIs) goes into v0.5.0.
Update 2026-12-29: ADR-0973 (drones register at the UAE server) goes into v0.5.0.
Update 2026-12-29: ADR-0975 (the UAE server plans flight routes for drones) goes into v0.5.0.
Update 2026-12-29: ADR-0976 (V2X over PC5 in the AMF) goes into v0.5.0.
Update 2026-12-29: ADR-0977 (PCF discovery by V2X support) goes into v0.5.0.
Update 2026-12-29: ADR-0978 (the VAE server, two of its 12 APIs) goes into v0.5.0.
Update 2026-12-29: ADR-0979 (Ambient IoT: the ADM) goes into v0.5.0.
Update 2026-12-29: ADR-0980 (Ambient IoT: NGAP in the AMF) goes into v0.5.0.
Update 2026-12-29: ADR-0981 (Ambient IoT: the AIOTF and the NEF) goes into v0.5.0.
Update 2026-12-29: ADR-0983 (RedCap devices are recognised) goes into v0.5.0.
Update 2026-12-29: ADR-0984 (sensing, ISAC: an analysis only, 3GPP has no architecture for it in Release 19) goes into v0.5.0.
Update 2026-12-29: ADR-0974 (the CHF serves the sessions of one Diameter connection side by side) goes into v0.5.0.
Update 2026-12-29: ADR-0985 (the CHF speaks CAP the way an MSC does) goes into v0.5.0.
Update 2026-12-30: ADR-0986 (a day pass with one price) goes into v0.5.0.
Update 2026-12-30: ADR-0987 (limits of a company's departments and employees) goes into v0.5.0.
Update 2026-12-30: ADR-0988 (an offering names its network profile) goes into v0.5.0.
Update 2026-12-30: ADR-0989 (several minutes of a call granted at once) goes into v0.5.0.
Update 2026-12-29: ADR-0965 (the search for missing CDRs keeps to the interval of the loads) is for the version after v0.4.0 (branch `fix/cdr-check-loads`).
Update 2026-12-27: ADR-0937 (analytics for applications through the NEF) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-27: ADR-0938 (NWDAF DN_PERFORMANCE, the traffic rate) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-27: ADR-0939 (session management congestion control at the SMF) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-27: ADR-0940 (NWDAF SM_CONGESTION) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-27: ADR-0941 (NWDAF DISPERSION (data volume)) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-27: ADR-0942 (NWDAF PDU_SESSION_TRAFFIC, UPF usage reports per flow) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-27: ADR-0943 (NWDAF NSI_LOAD_LEVEL) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-27: ADR-0944 (NWDAF MOVEMENT_BEHAVIOUR) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-27: ADR-0945 (AMF signalling measurement per UE) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-27: ADR-0946 (NWDAF SIGNALLING_STORM) is for the version after v0.4.0 (branch `feat/nwdaf-analytics-2`).
Update 2026-12-30: ADR-0990 (the usage model learns only from subscribers with enough history) goes into v0.5.0.
Update 2026-12-30: ADR-0991 (the charging database writes its checkpoints by time) goes into v0.5.0.
Update 2026-12-19: ADR-0817 -- the balance audit trail is partitioned by day and the charging PostgreSQL gets autovacuum and memory settings for append-heavy tables, after the v0.3.3 run slowed 9% and its CHF timeout alert coincided with autovacuum of a 6.2M-row audit table. Proposed; an A/B load run on the dev laptop decides. Ships after v0.3.3; the live run is not touched.
Update 2026-12-30: ADR-0993, ADR-0994 and ADR-0995 (the whole of CAPIF: the core function, the servers that offer APIs, two core functions together and the resource owner) go into v0.5.0.

Update 2026-12-30: ADR-0996 (all APIs of the UAE server, messages to drones, the product drone traffic management) goes into v0.5.0.

Update 2026-12-30: ADR-0997 (ten APIs of the VAE server, messages to vehicles, QoS by reference, the product connected vehicle services) goes into v0.5.0.

Update 2026-12-30: ADR-0998 (V2X at a new AMF, paging for a UE policy) and ADR-0999 (Ambient IoT operations outlast a restart) go into v0.5.0. With them the list of 2026-12-30 (CAPIF, drones, vehicles, gaps) is built.

Update 2026-12-30: ADR-1000 goes into v0.5.0: a settlement debits in one step (a rush on a shared balance served more than it pays for), 250 product cases and nine patterns of use.

Update 2026-12-30: the user decided that all 53 ideas of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md) go into v0.5.0. ADR-1001 (a share for the person asked about) and ADR-1002 (purses) are the first two of their charging rules, and ADR-1003 (prices that depend on facts) the others. The load run of v0.5.0 waits until the network functions tell these facts and the products have their cases.

Update 2026-12-30: the user wants at least 50 packages of several services in v0.5.0, for consumers and for enterprises with shared models, with test cases for all and without MMS. ADR-1006 (a product includes amounts that run out) and the 55 packages of [`PRODUCT_PACKAGES.md`](../PRODUCT_PACKAGES.md) are built. They are part of the load run of v0.5.0.

Update 2026-12-30: the user put 12 points into v0.6.0 (ADR-1024). The operations dashboard and the settings of all nodes (ADR-1022) and the separate, highly available databases (ADR-1023) are v0.5.0.
