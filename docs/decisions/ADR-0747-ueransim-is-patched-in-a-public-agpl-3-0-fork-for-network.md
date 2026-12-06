## ADR-0747: UERANSIM is patched in a public AGPL-3.0 fork for network-requested PDU session modification, amending ADR-0016

**Date:** 2026-12-06. **Status:** Accepted (maintainer decision, 2026-12-06: "Public AGPL fork",
scope "Signalling first").

**Context.** Voice phase 2 (ADR-0745) adds a call's voice QoS flow by a network-requested PDU
session modification (TS 23.502 4.3.3.2). Stock UERANSIM v3.3.0 cannot take part:
- its gNB has no PDUSessionResourceModifyRequest case and logs "Unhandled NGAP initiating-message";
- its UE answers a PDU SESSION MODIFICATION COMMAND with 5GSM STATUS #97.

The gap analysis is in `docs/project-context/ueransim-pdu-session-modification-patch-plan.md`.

ADR-0016 found that UERANSIM's AGPL-3.0 network clause (section 13) is not triggered, because
UERANSIM runs **unmodified**. It also keeps AGPL source out of this Apache-2.0 repository. Patching
UERANSIM ends the first condition: a modified copy that our NFs interact with over the network must
have its corresponding source available.

Correction: ADR-0745's procedure list calls UERANSIM "GPL-3.0" and refers to "the project's UERANSIM
fork". UERANSIM is AGPL-3.0 (ADR-0016 had already corrected this once), and no fork existed before
this ADR. ADR-0745 is corrected in the same PR.

**Decision:**
- **Where the patch lives.** It lives in a public fork, https://github.com/core5gaBssOss/UERANSIM
  (AGPL-3.0, forked from aligungr/UERANSIM), on branch `voice-phase2-pdu-session-modification`,
  based on upstream tag v3.3.0 (`6bf5a1a96aaef6ae8778b9d8b477ac6e2bbf8156`). The patch is commit
  `b7ece23e08f7755053d10e665dd1340acfcc1202`, plus `34f8db078ecae8777641176dd2a512eb99ab7279`
  (a comment-only correction of a clause number); the fetch script pins `34f8db07`.
  - The source of the modified program is public, which meets AGPL section 13.
  - No UERANSIM code enters this repository. ADR-0016's other rules stand: it is fetched, not
    vendored; it is a separate process; it is never linked.
- **What the fetch script does.** `simulators/ransim/fetch-and-build.sh` clones the fork and pins
  that commit.
  - An existing `vendor/UERANSIM` checkout at another commit is reported and the script exits.
  - It is never deleted automatically. Machines that built upstream v3.3.0, TESTMASTER-007
    included, must delete it and re-fetch.
- **gNB part of the patch** (`src/gnb/ngap/`): PDU SESSION RESOURCE MODIFY REQUEST, TS 38.413 V19.4.0
  8.2.3.
  - Every QoS flow in the QoS Flow Add or Modify Request List is accepted, because the simulated
    radio has no admission control, and is returned in the QoS Flow Add or Modify Response List.
  - The item's NAS-PDU is passed to the UE (8.2.3.2).
  - A PDU session the gNB does not hold is listed in the Failed to Modify List with cause
    unknown-PDU-session-ID.
- **UE part of the patch** (`src/ue/nas/sm/modification.cpp`): PDU SESSION MODIFICATION COMMAND,
  TS 24.501 V19.8.0 6.3.2.3 and 6.3.2.4.
  - It applies all six QoS rule operations (9.11.4.13), the three QoS flow description operations
    (with the E bit) and the session-AMBR, then answers PDU SESSION MODIFICATION COMPLETE.
  - It answers PDU SESSION MODIFICATION COMMAND REJECT #83 or #84 when the command cannot be applied:
    a modify operation on a rule or flow description that does not exist (6.3.2.4 cases 8 and 13),
    a reserved operation code, or bad coding.
  - On a reject, every IE of the command is discarded (6.3.2.4 NOTE 4).
  - A PSI that is not in PDU SESSION ACTIVE gets 5GSM STATUS #43 (TS 24.501 6.3.2.6, "Abnormal cases in the
    UE"). This corrects the patch plan, which had proposed a Command Reject. The first patch commit's
    message cites 7.3.2 by mistake; the code comment was corrected in `34f8db07`.

**Not done, disclosed (not conformant, or simplified):**
- **Downlink QFI.** The gNB does not pass the accepted QFIs to its GTP task, so downlink G-PDUs keep
  the QFI the session was set up with. Voice is still charged on its own rating group, because the
  UPF classifies it by SDF filter (ADR-0745 part 3).
- **Uplink QFI marking.** The UE sends every uplink packet on the default QoS flow. Deferred by the
  maintainer ("Signalling first").
- **Follow-up modification requests.** For 6.3.2.4 cases 5, 9, 10, 15 and 16, the spec has the UE
  send a further PDU SESSION MODIFICATION REQUEST after COMPLETE. The patch only logs and continues:
  - case 5: identical precedence values;
  - cases 9 and 10: deleting a QoS rule that does not exist;
  - cases 15 and 16: deleting a QoS flow description that does not exist.
- **Existing identifiers.** A "create new" for an identifier that already exists replaces the old
  rule or description, without the default-rule checks of case 7.
- **Not run against the core yet.** Verified by building `nr-gnb` and `nr-ue` at the pinned commit
  (CMake Release, no warnings in the patched files). The patch has not run against this core: no
  end-to-end voice call over this path has been made or measured. That run needs the ADR-0745 phase
  2 code (PR #144 / the v0.3.0 voice train) and `nr-ue` as root.

**Rejected alternatives.**
- *A .patch file in this repository, applied by `fetch-and-build.sh`.* It puts AGPL-derived code in
  the Apache-2.0 tree, against ADR-0016. Rejected by the maintainer.
- *Upstream pull request only (aligungr/UERANSIM).* Phase 2 would stay untested end to end until it
  lands, so it would miss the v0.3.0 qualification run. Offering the patch upstream later is still
  possible and not decided.
- *Testing phase 2 without UERANSIM (core-side tests only).* No air-interface peer would ever take
  part. That is the tautology ADR-0016 rejected.
- *Including uplink QFI marking now.* Its size was unknown until the UE's TUN/GTP path is read.
  Deferred by the maintainer.
