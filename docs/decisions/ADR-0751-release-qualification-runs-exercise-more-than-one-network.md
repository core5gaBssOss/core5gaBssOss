## ADR-0751: Release qualification runs exercise more than one network slice

**Date:** 2026-12-06. **Status:** Proposed. User-directed (2026-12-06, during the v0.3.0
qualification run on mastermind-007): "record a new adr in the next release to include multiple
slices for testing".

**Context.** The v0.3.0 qualification run (ADR-0744) was asked to use every CHF/product-catalogue
product shape the README lists. Slice-scoped bundles (README "Slice- / UPF- / DNN-scoped bundle",
ADR-0303) could not be exercised, because the build has one slice and it is not configuration:

- The AMF sends a single Allowed S-NSSAI, built from code constants
  (`nfs/amf/src/ngap_task.cpp`: `kSst = 1`, `kSd = 1`, used for the Allowed NSSAI in Initial Context
  Setup and in the handover slice list).
- The NSSF seeds a fixed slice catalogue in code (`nfs/nssf/src/main.cpp` `seed_catalog()`: SST 1
  and SST 2, no SD), disclosed there as its "simplification 1".
- The provisioning network profiles (`config/provisioning.json`, `default` and `rfs-5g-data`) and
  the UERANSIM UE template (`simulators/ransim/config/ue.yaml`) carry only SST 1 / SD 000001.

So a second slice would have needed a code change, and the run would no longer have qualified the
released tree. The run scoped products by DNN (`internet`, `ims`) instead, and disclosed slice
scoping as not exercised.

**Decision:** From the next release on, the ADR-0744 qualification run puts UEs on at least two
S-NSSAIs and rates at least one product through a `chargingScope` on `sNSSAI`. Before that run, the
following becomes configuration, not code:

1. The AMF's Allowed NSSAI comes from the subscriber's subscribed S-NSSAIs (UDM) intersected with a
   configured supported list, replacing the `kSst`/`kSd` constants.
2. The NSSF's slice catalogue is read from its config file instead of `seed_catalog()`.
3. `config/provisioning.json` gains a network profile with a second S-NSSAI, and the provisioning
   saga can order it.
4. The UERANSIM gNB and UE configs used by the run list both slices, and a share of the UEs requests
   the second one.

The stage-3 shapes come from the R19 YAML already vendored (`Snssai`, `AllowedNssai`, NSSF
NSSelection); nothing is invented. Exact TS 23.502 procedure changes (registration with requested
NSSAI, NSSF selection) are listed for approval before implementation, per CLAUDE.md.

**Rejected alternatives.**

- *Patch a second slice into the v0.3.0 qualification build.* Rejected by the user on 2026-12-06:
  the run would no longer qualify the tagged tree.
- *Keep DNN as the only scoping attribute in qualification runs.* It proves the `chargingScope`
  mechanism, but not slice scoping, which is the product shape the README leads with.
- *Scope by UPF id instead.* The lab runs one UPF, so the same constraint applies.

**Limits.** This ADR records the requirement only; nothing is implemented yet. Until it is, every
qualification run discloses slice-scoped bundles as not exercised.
