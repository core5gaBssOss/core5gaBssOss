## ADR-0981: Ambient IoT: the AIOTF takes inventories and sends commands

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** With the ADM (ADR-0979) and the way to the gNBs (ADR-0980) an application can be served. An example is a
warehouse that wants to know which goods are there.

**Decision:** A new NF, `nfs/aiotf`, serves `Naiotf_AIoT` (TS 29.569 V19.3.0) by the procedures of TS 23.369 V19.5.0:

1. Inventory (6.2.2): of an area, of named devices, of a filter, or of all.
2. Command (6.2.3): read, write or disable for good, each after an inventory.
3. Delivery to the gNBs (6.2.4) and release of the session, by either side or when it takes too long (6.2.5).

- A device counts only when its answer proves that it has the key. A counterfeit is left out and gets no command.
- Commands and answers are protected with a key of that session (`cipher_commands`). The gNB cannot read them.
- What an AF may do is asked of the ADM: operations, areas and devices. A device that the AF may not reach is not shown to
  it, even when it answers.
- Devices are told as they answer; the last report says so. A cause is given only when no device was found.
- The setting `ng_ran_nodes` names the gNBs, their readers and areas, and the AMF of each.
- An outside application asks the NEF (`Nnef_AIoT`, TS 29.522 4.4.49), which answered 501 before. The setting
  `ambient_iot` maps External Area Identifiers to AIoT areas and AIOTFs. Several AIOTFs are one operation for the AF.
- Requests and notifications at the NEF are charged like its other APIs (ADR-0897). The payer is the `afId` in the
  body, and `application_functions` is checked for it.
- `exposure_charging.rating_groups` gives an API its own rating group, so an inventory can have another price than, say,
  a location request. APIs without one keep `rating_group`.

**Verified.** `aiotf_tests` (7) with the real NRF, UDR, ADM, AMF, AIOTF and NEF: an inventory of an area, a
counterfeit device, read, write and disable, what an application may ask for, the end of the sessions, an application at the NEF.
The tags and the reader are simulated. `NefCharging.AnApiCanHaveItsOwnRatingGroup` runs against the real CHF. `NefAmbientIot` (3) and `ExposureCharging` in `conformance_tests` (941 in all). Not run: Compose,
Helm on a cluster, the operator screens in a browser, a load test.

**Limits.** Running operations are in memory; a restart ends them and the application is not told. The NEF takes the AIOTFs from
its settings, not from the NRF or from the last known AIOTF of a device. Geographic areas and civic addresses
answer 500. A named device needs a session of its own at each gNB (`max_named_devices`). The Release 19 YAMLs
have no Ambient IoT field for the NSSF, and for the CHF only the name AIOTF as a node; so the CDR is the one of an API call,
without the number of devices. Devices and readers were
simulated with our own codec.

**Rejected alternatives.** *All in the NEF:* the keys and the radio would be one step from the outside. *Trusting what
the gNB reports:* anybody can copy an identifier. *Failing an operation when one of several AIOTFs refuses:* the AF would
lose what the others found.

**Update 2026-12-30:** with ADR-0999, running operations go on after a restart.
