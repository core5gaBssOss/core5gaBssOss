## ADR-1091: SEAL network resources: quality and night data for a whole group

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024, step D of SEAL).

**Context.** An application that wants clear video for thirty buses would order it thirty times at the NEF, and again for each bus that joins the line. TS 29.549 V19.9.0 7.4.1 (`SS_NetworkResourceAdaptation`) lets it order once for a group.

**Decision.** `nfs/seal` serves two parts of this API, and `SS_NetworkResourceMonitoring` (7.4.2).

- **Quality** (`/unicast-subscriptions`): for one user, several users or a group. `uniQosReq` is a text without a meaning in the standard, so here it is the name of a quality from the setting `qualities`. The setting leads to a QoS reference of the PCF, and the server orders it for each phone at the NEF (`AsSessionWithQoS`).
- **Background data** (`/bdt-policy-configs`): the server asks the NEF for times for all phones together, chooses one, and applies it to each phone. Without guidance and with `LOWEST_COST` it takes the cheapest, with `HIGH_THROUGHPUT_WITH_COST` the fastest up to this cost. What a rating group costs is the setting `background_costs` (TS 23.434 14.3.13, NOTE 2).

- **Monitoring** (`/ss-nrm/v1/subscriptions`): the average and the highest data rate, and the average volumes, of users or of a group: in a rhythm, when a value crosses a limit, or once. They are UE communication and DN performance analytics of the NWDAF, through the NEF, each `measure_every_seconds`.

One part of the program (`standing.cpp`) does all three. It keeps what was ordered for which phone, follows the members of a group, and tries again what the core did not do. An order is for all phones or for none. A change that the core refuses leaves the former state.

**Corrected on the way.** The NWDAF sent its notifications as one object, and the NEF, the MFAF and the ADRF expected that. TS29520_Nnwdaf_EventsSubscription.yaml has an array. The NWDAF now sends the array. The receivers take both forms, so that they can be updated one after the other, the receivers first.

**Rejected alternatives.**

- *Let an application send the 5QI and the bit rates.* `uniQosReq` has no such form, and the operator decides what is sold.
- *Order at the PCF and not at the NEF.* The NEF has the checks of who may ask, and the charging.
- *Negotiate background data again at each new member.* The time of the night would move for all others. The number of phones is the one at the start, until the application changes the request.

**Limits.**

- **Streams between machines (`/tsc-streams`) are not there.** They need Ethernet sessions, and the SMF and the UPF of this core have none of the bridge information of TS 23.501 5.28. This is a step of its own in the core.
- Multicast and broadcast (`/multicast-subscriptions`, `/mbs-resources`) wait for 5MBS (point 3 of ADR-1024).
- `bdtId` in an order of quality (`SEALDD_BDT`), and the unified traffic pattern (`/unif-traff-subscriptions`) and `/request-rel-trans`, are not there yet.
- Background data needs the setting `background_data_at_pcf` of the NEF. Without it the NEF offers no time, and the answer is 403.
- The NEF does not tell when a time of the night is taken back, so `BdtNotification` is never sent. `desiredGeoArea` is kept, but the NEF does not use an area. `expTime` is kept: the server never waits for other requests.
- Monitoring has no delays and no packet loss: this core does not measure them for a phone. Who asks for them too gets them named in `failureRep`; who asks only for them gets 403. Streams, `measPeriod` and `measAggrGranWnd` are refused, and monitoring profiles (`SEAL_Ext`) are not offered. A report says what was measured in the last 5 minutes. The value of a group is the average of its phones, and the highest of their highest rates.
- A monitoring without an end stays until the application deletes it.
- Losses of a quality that the NEF reports are only logged: `NrmEvent` has the delivery mode of multicast only.
- The text of the standard has `policyGuidances` (a list), the YAML has `policyGuidance` (one). The YAML counts.
- A change of `qualities` or `background_costs` needs a restart.

**Verified.** 2027-01-02: all 33 tests of `seal_tests` pass: `SealQuality.*` (4), `SealBackground.*` (2), and `Seal.AGroupGetsItsQualityAndItsNight` with the real `nrf`, `nef` and `seal`, where the TSCTSF, the PCF, the UDR and the UDM are scripted. Not run with real phones: this is in `docs/RELEASE_TEST_PLAN.md` for the test machine.
