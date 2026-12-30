## ADR-1004: Network functions tell the CHF what prices depend on

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** Prices can depend on facts (ADR-1003), but only a test told the CHF any.

**Decision:**

- **A sender for every NF.** `sbi_core::ChargingFacts` tells the CHF a fact with `PUT /chf-admin/v1/facts/{subject}/{fact}`, our own interface. It never holds up the NF. One worker sends in order and repeats until the CHF takes it, and each fact says `since` when it is true,
  so a late one is charged as if it had come in time. It is off until the setting `charging_facts` enables it.
- **Who tells what:**

| From | Fact | About | Products |
|---|---|---|---|
| VAE server (V2X) | `quality-missed`, when the network cannot keep the QoS (TS 23.286 9.20) | the vehicle | 8 |
| VAE server | `vehicles`, the size of a dynamic group (TS 24.486 6.8) | the group | 39 |
| UAE server (drones) | `c2-mode`, the link that steers the drone (TS 24.257) | the drone | 47 |
| VAE server | `friend-near`, somebody is in the range of its subscription (TS 23.286 9.16) | the vehicle or phone | 41 |
| UAE server | `drones`, how many are together, itself among them (TS 23.255 7.8) | the drone | 42 |
| TSCTSF | `clock-exact`, the network gives it the time (TS 29.565 ASTI) | the UE | 13 |
| CHF | `counter.<policyCounterId>`, the status of a spending counter (ADR-0833) until its month ends | the subscriber | 15 |
| NWDAF | `slice-load` in percent and `slice-ues`, from the reports of the NSACF (TS 23.288 6.3) | the slice | 32, 35, 40 |

- **One subscriber, two names.** Those servers know a UE by its GPSI and the CHF by its SUPI. So the AMF now names the GPSI for each PDU session (TS 23.502 4.3.2.2.1), and the SMF sends it as `servedGPSI` (TS 32.291 `UserInformation`). The AMF asks the UDM for it once in ten minutes for each UE.

**Limits.**

- The other facts of `PRODUCT_IDEAS.md` have no sender yet; the last column there names them.
- With two subscriptions for the same UE and another range the last one that changes counts.
- What waits in memory is lost when the NF stops. After a restart a fact is told again only when it changes.
- `clock-exact` says that the time is given, not that somebody measured how exact it is.
- The size of a V2X group counts those who joined by the application, not who drives together.
- The load of a slice is that of the last three reports, and needs `data_collection.slice_quotas`.
- Together in one run only the NWDAF and the CHF are tested. For the others each end has its own test.

**Verified.** `vae_tests` (12) and `uae_tests` (26): the servers send their facts once for each change, in order. `TsctsfTime.*`, `SmfPduSessionChargingInfo.*` and `PolicyCounter.*`. `scripts/test/ideas-in-containers.sh` with two plays for each segment: 53 products, 328 charges, 0 wrong; "Slow is free" there with the counter of the CHF itself. `NwdafChargingFacts.ThePriceFollowsTheLoadOfTheSlice`: from the counts of the NSACF through a real NWDAF and CHF to the grant at the other price.

**Rejected alternatives.**

- **The CHF subscribes to the VAE server, the UAE server and the NWDAF:** it would need the API of each, and their events do not carry these values as such.
- **The CHF asks the UDM for the GPSI:** it already comes with the request by the standard.
