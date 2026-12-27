## ADR-0924: Traffic leaves near the phone at an I-SMF, and the anchor SMF charges it, N88a

**Date:** 2026-12-27. **Status:** Accepted. Reference point N88a, step 8 of the N1 to N100 program.
Builds on [ADR-0922](ADR-0922-a-session-can-go-through-two-smfs-at-home-and-near-the.md) (sessions through two SMFs) and ADR-0913 (EASDF).

**Context.** A session with an I-SMF sent all its packets to the UPF of the data network, also those for a server next to the phone.

**The procedures.** TS 23.548 V19.5.0 6.10.2 (local offloading management by an I-SMF); TS 29.502 V19.8.0 `localOffloadMgtInfo`,
5.2.2.8.2.7 (`psaInfo`), 5.2.2.8.2.11 (usage reports), 5.2.2.8.3.6 (N4 rules for the I-SMF) and 5.2.2.9 (release with the last usage);
TS 29.244 V19.6.0 Annex D (PFCP over N16a); TS 29.556 5.2.2 and 5.2.3; TS 29.503 `localOffloadingMngtInd`.

**Decision.**

- The AMF reads in the subscription (`Nudm_SDM` `smf-select-data`) whether local offloading is allowed for the slice and the data network,
  and tells the I-SMF.
- The I-SMF makes the phone's DNS context at its EASDF before the phone has an address, and offers the EASDF to the anchor. The anchor gives
  it to the phone as its DNS server, and answers which servers may be used near the phone. Then the I-SMF completes the DNS context, and its
  UPF becomes an uplink classifier.
- When the EASDF finds a server of a site, the I-SMF tells the anchor. The anchor decides, asks the CHF for quota and sends its rules over
  N16a. The DNS answer reaches the phone when the rules are installed, or after 10 seconds without them.
- **Quota and charging stay with the anchor.** The I-SMF's UPF enforces the CHF's grant; without one the flow is closed. The I-SMF passes
  each usage report on, and the UPF has its answer only when the anchor has the report. The last usage comes with the release.
- The I-SMF refuses rules that would let traffic through uncounted: a PDR without a filter, or URRs and QERs in the classifier's message.
- For the anchor, the I-SMF's classifier is one more UPF of the session, at an address of its own that no UPF has. So the code for policy,
  quota and charging is the one of ADR-0878 and ADR-0913.
- Settings: `edge_discovery` of both SMFs, the UPF's `dnais`, and `local_offloading` of a network profile in `provisioning`.

**Verified** on 2026-12-27.

- `ISmfNearASite.*`: a real NRF and two real SMFs. The rules, the quota and the renewed quota reach the I-SMF's UPF, and what it counted is
  in the CHF's last request. Without quota the flow is closed.
- `Offloading.*`: the PFCP messages of both sides, and those that are refused.
- `scripts/test/local-offloading-in-containers.sh`: UERANSIM's phone gets the near server's address 23 ms after its DNS question. The server
  near it saw 13,198,800 octets and the UPF there counted the same. With the 13,234,805 octets of the central UPF, that is the 26,433,605
  octets in the charging record.
- `AmfSliceAdmission.LocalOffloadingIsAllowedByTheSubscription` and `UdrOamProvisioningContract.AProfileDecidesOnSmsAndTheSpeedLimitCounter`.

**Not done (disclosed).**

- IPv4 only, and one UPF is the classifier and the local anchor (TS 29.244 D.1 allows it). No other local anchors, and no `PSA_REMOVED`.
- With an operator's intercept warrant the anchor refuses local offloading. A warrant that starts later doesn't end offloading that is there.
- The I-SMF doesn't change for such a session (N38): it stays at the old one, because its DNS context and local anchor are there.
- Both SMFs know the sites from their settings. The anchor sends no FQDN sets by reference (`offloadIds`).
- The I-SMF's own rules at its UPF don't have the precedence values from 65536 on that TS 29.244 D.2.1 gives it.
- After a restart of the anchor, usage reports go on, but it takes the I-SMF's PFCP sessions as there without asking.
- Not tested with an SMF of another vendor.

**Rejected alternatives.** The I-SMF charges by itself: two charging sessions for one PDU session, and the quota is no longer one. The anchor
controls the I-SMF's UPF over N4: that is another operator's area or data centre, and TS 23.501 5.34 has N16a for it.
