## ADR-0944: NWDAF MOVEMENT_BEHAVIOUR: how many phones are in an area and how many move

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (user decision: the missing NWDAF parts on a branch of their own).

**Context.** MOVEMENT_BEHAVIOUR (TS 23.288 6.21) tells how many UEs are in an area, which share of them moves, how fast and where to. The AMF
reports the cell of each UE and when it entered it (ADR-0652). Speed and direction come from the location services' "Velocity estimate", and
no NF here has one.

**Decision.**

- The number of UEs in the area (tracking areas and NR cells) and the share that moved, in one time slot, which is the target period. For any UE or named
  ones. Those of the named ones that were there are listed; for any UE no identity is told.
- A UE moved if it changed its cell in the period, from or to a cell of the area. The specification does not define it. The first report of a UE is
  no move.
- Speed, speed thresholds and direction are refused by name, and so are areas and granularities finer than a cell.

**Verified** on 2026-12-27. `NwdafMovementBehaviour.*`; with the real NRF and NWDAF `NwdafUeMobility.MovementBehaviourCountsTheUesOfAnArea`, where the
test brings the AMF's reports.

**Not done (disclosed).**

- A UE at the border of two cells, handed back and forth without moving, counts as moving; one that moves within a large cell does not.
- A UE that switched off stays where it was last seen (as in ADR-0652). LTE cells and radio nodes as an area are refused. No predictions, one slot only.
- Not told to applications through the NEF.

**The types that stay unbuilt, for lack of data.** Nothing is made up for them:

| Type | What is missing |
|---|---|
| RED_TRANS_EXP | packet loss and delay on N3, for one path and two |
| WLAN_PERFORMANCE | measurements of Wi-Fi access points |
| QOS_POLICY_ASSIST | the experience that each set of QoS values gave |
| LOC_ACCURACY, RELATIVE_PROXIMITY | positions finer than a cell, with their accuracy |
| PFD_DETERMINATION | addresses, URLs and names the UPF sees in traffic beyond the rules it already has |
| E2E_DATA_VOL_TRANS_TIME | measured packet delay, or an application that reports its transfer times |
| SIGNALLING_STORM | counts of requests per UE and NF at the AMF and SMF; these can be added |

**Rejected alternatives.** Speed from the distance of two cells: the positions of the cells are not known here, and a cell can be kilometres wide.
